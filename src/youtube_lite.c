#include "tilefinch/youtube_lite.h"
#include "tilefinch/utf8_encode.h"

#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

#include "tilefinch/fetch.h"
#include "tilefinch/json_scan.h"
#include "tilefinch/platform.h"
#include "tilefinch/request_context.h"
#include "tilefinch/url.h"
#include "tilefinch/youtube_resolver.h"
#include "tilefinch/ui_language.h"
#include "youtube_internal.h"
#include "tilefinch_compiler.h"
#include "tilefinch_test_faults.h"

#define YOUTUBE_LITE_TITLE_LIMIT 256
#define YOUTUBE_LITE_CHANNEL_LIMIT 128
#define YOUTUBE_LITE_METADATA_LIMIT 80
/*
 * A search result's description snippet is retained only as much of it as a
 * 480x272 row can ever show. One 11px line inside the 290px text column of a
 * result card holds roughly 46 characters, so a 96 byte visible budget is
 * already generous; the extra bytes in the buffer only hold the marker the
 * clamp appends. Descriptions themselves are unbounded, so nothing longer is
 * ever copied.
 */
#define YOUTUBE_LITE_SNIPPET_LIMIT 128
#define YOUTUBE_LITE_SNIPPET_BUDGET 96
#define YOUTUBE_LITE_QUERY_LIMIT 256
#define YOUTUBE_LITE_DESCRIPTION_LIMIT 8192
#define YOUTUBE_LITE_DESCRIPTION_SUMMARY_LIMIT 512
#define YOUTUBE_LITE_COMMENT_TEXT_LIMIT 384
/* Channel tab tokens run to about 1.7 KB; the page URL that carries one
   must still fit a 2 KiB navigation URL. */
#define YOUTUBE_LITE_CONTINUATION_LIMIT 1792
/* A history page is a whole browse response, as large as the home feed's. */
#define YOUTUBE_LITE_HISTORY_BYTES (512u * 1024u)
#define LITE_CHANNEL_RESPONSE_BYTES (128u * 1024u)
#define LITE_SUPPLEMENTAL_LIMIT(route) ((route) == YOUTUBE_LITE_ROUTE_HISTORY \
    ? YOUTUBE_LITE_HISTORY_BYTES : (route) == YOUTUBE_LITE_ROUTE_ACCOUNT_CHANNELS \
    ? LITE_CHANNEL_RESPONSE_BYTES : YOUTUBE_LITE_MAXIMUM_COMMENTS_BYTES)
#define YOUTUBE_LITE_FETCH_URL_CAPACITY 1024
#define YOUTUBE_LITE_IDENTITY_CACHE_KEY "youtube-mweb-identity-v1"
#define YOUTUBE_LITE_IDENTITY_CACHE_VERSION 4u
#define YOUTUBE_LITE_IDENTITY_CACHE_MAX_AGE_NS \
    (UINT64_C(30) * 60u * UINT64_C(1000000000))
#define YOUTUBE_LITE_DOCUMENT_CACHE_ADAPTER "youtube-lite"
#define YOUTUBE_LITE_PLAYLIST_CACHE_ADAPTER "youtube-playlist-facts"
#define YOUTUBE_LITE_DOCUMENT_CACHE_MAX_AGE_NS \
    (UINT64_C(2) * 60u * UINT64_C(1000000000))

#define YOUTUBE_LITE_MOBILE_UA \
    "Mozilla/5.0 (Linux; Android 10; K) " \
    "AppleWebKit/537.36 (KHTML, like Gecko) " \
    "Chrome/136.0.0.0 Mobile Safari/537.36"

typedef struct {
    char id[YOUTUBE_VIDEO_ID_CAPACITY];
    char title[YOUTUBE_LITE_TITLE_LIMIT];
    char channel[YOUTUBE_LITE_CHANNEL_LIMIT];
    char duration[YOUTUBE_LITE_METADATA_LIMIT];
    char views[YOUTUBE_LITE_METADATA_LIMIT];
    char published[YOUTUBE_LITE_METADATA_LIMIT];
    /* Playlist cards never have video snippets; reuse their bounded storage. */
    union {
        char snippet[YOUTUBE_LITE_SNIPPET_LIMIT];
        char playlist_id[YOUTUBE_ACCOUNT_ID_CAPACITY];
    };
    unsigned resume_seconds;
    bool has_resume;
    unsigned progress_percent;
    bool has_progress;
    /* YOUTUBE_LITE_BROADCAST_*: a live or scheduled broadcast, whose
       duration slot holds the provider's own status label. */
    uint8_t broadcast;
    /* A watch-next playlist suggestion: playlist_id names it and id, when
       set, is its thumbnail video. */
    bool playlist;
    /* A private or deleted playlist entry ("isPlayable": false). */
    bool unplayable;
} YoutubeLiteVideo;

#define YOUTUBE_LITE_BROADCAST_NONE 0u
#define YOUTUBE_LITE_BROADCAST_LIVE 1u
#define YOUTUBE_LITE_BROADCAST_UPCOMING 2u

#define YOUTUBE_LITE_MAXIMUM_TOPICS 8u
typedef struct {
    char title[64];
    char url[256];
} YoutubeLiteTopic;

#define YOUTUBE_LITE_MAXIMUM_CHAPTERS MEDIA_CHAPTER_LIMIT
typedef MediaChapter YoutubeLiteChapter;

/* The owner card's channel link: its handle path ("/@name") when the card
   names the same channel as the player response, and a small avatar. */
#define YOUTUBE_LITE_HANDLE_LIMIT 64
#define YOUTUBE_LITE_AVATAR_LIMIT 192
typedef struct {
    YoutubeLiteVideo video;
    char channel_id[YOUTUBE_CHANNEL_ID_CAPACITY];
    char owner_id[YOUTUBE_CHANNEL_ID_CAPACITY];
    char owner_handle[YOUTUBE_LITE_HANDLE_LIMIT];
    char owner_avatar[YOUTUBE_LITE_AVATAR_LIMIT];
    char description[YOUTUBE_LITE_DESCRIPTION_LIMIT];
    char published[YOUTUBE_LITE_METADATA_LIMIT];
    char category[YOUTUBE_LITE_METADATA_LIMIT];
    bool localized_views;
    unsigned duration_seconds, chapter_count;
    YoutubeLiteChapter chapters[YOUTUBE_LITE_MAXIMUM_CHAPTERS];
} YoutubeLiteWatch;

#define YOUTUBE_LITE_CHANNEL_LINKS 8u
#define YOUTUBE_LITE_CHANNEL_LINK_BYTES 1024u
#define YOUTUBE_LITE_ABOUT_TOKEN_LIMIT 512u
/* A channel page's header facts and its shelf walk. It shares storage with
   the watch facts, which a channel route never uses. */
typedef struct {
    char name[YOUTUBE_LITE_CHANNEL_LIMIT];
    char stats[YOUTUBE_LITE_METADATA_LIMIT + 16u];
    /* The full description; the header shows a clamped line of it. */
    char description[YOUTUBE_LITE_DESCRIPTION_LIMIT];
    /* The About panel: its continuation (from the page header), and what
       the panel response states beyond the header (views, joined, links). */
    char about_token[YOUTUBE_LITE_ABOUT_TOKEN_LIMIT];
    char facts[2u * YOUTUBE_LITE_METADATA_LIMIT];
    /* Up to eight links, packed as "url\0title\0label\0" each. */
    char links[YOUTUBE_LITE_CHANNEL_LINK_BYTES];
    unsigned link_count, link_bytes;
    char avatar[256];
    char banner[256];
    char shelf_title[YOUTUBE_LITE_CHANNEL_LIMIT];
    char shelf_url[160];
    unsigned shelves, shelf_items;
    signed char subscribed;
    unsigned char tab;
    bool in_shelf, shelf_open, about_scanned;
} YoutubeLiteChannel;

/* These PSP locales need no translated interface catalog. */
enum {
    LITE_ITALIAN = TILEFINCH_UI_LANGUAGE_COUNT,
    LITE_DUTCH, LITE_CHINESE_TRADITIONAL, LITE_LANGUAGE_COUNT
};

static TILEFINCH_OUT_OF_LINE const char *lite_language_code(unsigned language)
{
    static const char *const extra[] = {"it", "nl", "zh-TW"};
    if (language >= TILEFINCH_UI_LANGUAGE_COUNT)
        return extra[language - TILEFINCH_UI_LANGUAGE_COUNT];
    return language == TILEFINCH_UI_LANGUAGE_CHINESE_SIMPLIFIED
        ? "zh-CN" : tilefinch_ui_language_spec(language)->code;
}

static unsigned lite_metadata_language(const BrowserSession *session)
{
    if (!session->provider_system_language) return tilefinch_ui_translation_bound_language();
    /* Only known language tags may be interpolated into a request. */
    const char *system = tilefinch_platform_preferred_language();
    for (unsigned i = 0; i < LITE_LANGUAGE_COUNT; i++)
        if (!strcmp(lite_language_code(i), system)) return i;
    return TILEFINCH_UI_LANGUAGE_ENGLISH;
}

typedef struct {
    char author[YOUTUBE_LITE_CHANNEL_LIMIT];
    char text[YOUTUBE_LITE_COMMENT_TEXT_LIMIT];
    char published[YOUTUBE_LITE_METADATA_LIMIT];
    char likes[YOUTUBE_LITE_METADATA_LIMIT];
} YoutubeLiteComment;

typedef struct {
    const char *start;
    const char *end;
} YoutubeLiteSpan;

typedef struct {
    Budget *budget;
    char *data;
    size_t length;
    size_t capacity;
    bool failed;
    bool channel_switching;
} YoutubeLiteHtml;

static bool lite_youtube_host(const TilefinchUrl *url)
{
    return youtube_host_is(url, "youtube.com")
        || youtube_host_is(url, "www.youtube.com")
        || youtube_host_is(url, "m.youtube.com");
}

/* The path without one trailing slash: YouTube serves "/results/" and
   "/@name/videos/" as it does the bare paths. */
static size_t lite_path_length(const TilefinchUrl *url)
{
    size_t length = url->path_length;
    if (length > 1u && url->value[url->path_offset + length - 1u] == '/')
        length--;
    return length;
}

static bool lite_path_is(const TilefinchUrl *url, const char *path)
{
    size_t length = strlen(path);
    return lite_path_length(url) == length
        && memcmp(url->value + url->path_offset, path, length) == 0;
}

/*
 * The form of a YouTube link this provider works from. A link in any shape
 * YouTube serves becomes the https link the watch parser and the routes
 * below accept: http becomes https, one trailing path slash is dropped, and
 * /live/ID and /embed/ID become watch?v=ID with the link's own query and
 * fragment kept.
 * Any other link, or one whose canonical form does not fit, is returned
 * unchanged.
 */
static const char *lite_canonical_url(const char *url, char *output,
                                      size_t capacity)
{
    TilefinchUrl parsed;
    if (url == NULL || !tilefinch_url_parse(url, &parsed)
        || (parsed.scheme != TILEFINCH_URL_SCHEME_HTTPS
            && parsed.scheme != TILEFINCH_URL_SCHEME_HTTP)) return url;
    bool short_host = youtube_host_is(&parsed, "youtu.be");
    if (!short_host && !lite_youtube_host(&parsed)) return url;
    const char *path = parsed.value + parsed.path_offset;
    size_t path_length = lite_path_length(&parsed);
    size_t prefix = short_host ? 0u
        : path_length > 6u && memcmp(path, "/live/", 6u) == 0 ? 6u
        : path_length > 7u && memcmp(path, "/embed/", 7u) == 0 ? 7u : 0u;
    if (prefix == 0u && parsed.scheme == TILEFINCH_URL_SCHEME_HTTPS
        && path_length == parsed.path_length) return url;
    const char *host = parsed.value + parsed.host_offset;
    /* The query and fragment follow the path in the serialized link. */
    const char *rest = path + parsed.path_length;
    int written = prefix == 0u
        ? snprintf(output, capacity, "https://%.*s%.*s%s",
                   (int) parsed.host_length, host, (int) path_length, path,
                   rest)
        : snprintf(output, capacity, "https://%.*s/watch?v=%.*s%s%.*s%s",
                   (int) parsed.host_length, host,
                   (int) (path_length - prefix), path + prefix,
                   parsed.has_query ? "&" : "",
                   (int) parsed.query_length,
                   parsed.value + parsed.query_offset,
                   parsed.has_fragment
                       ? parsed.value + parsed.fragment_offset - 1u : "");
    return written > 0 && (size_t) written < capacity ? output : url;
}

bool youtube_lite_signin_handoff_url(const char *url)
{
    TilefinchUrl parsed;
    return url != NULL && tilefinch_url_parse(url, &parsed)
        && parsed.scheme == TILEFINCH_URL_SCHEME_HTTPS
        && lite_youtube_host(&parsed) && lite_path_is(&parsed, "/signin");
}

bool youtube_lite_watch_video_id(const char *url,
                                 char output[YOUTUBE_VIDEO_ID_CAPACITY])
{
    char canonical[TILEFINCH_URL_SERIALIZED_LIMIT];
    return youtube_watch_url_video_id(
        lite_canonical_url(url, canonical, sizeof(canonical)), output);
}

bool youtube_lite_watch_playback_url(const char *entry_url, char *output,
                                     size_t capacity)
{
    if (output == NULL || capacity == 0) return false;
    char canonical[TILEFINCH_URL_SERIALIZED_LIMIT];
    const char *watch = lite_canonical_url(entry_url, canonical, sizeof(canonical));
    char id[YOUTUBE_VIDEO_ID_CAPACITY];
    if (!youtube_watch_url_video_id(watch, id)) return false;
    unsigned seconds = (unsigned) (youtube_watch_url_start_time_us(watch) / UINT64_C(1000000));
    char target[sizeof("https://www.youtube.com/watch?v=&t=4294967295")
        + YOUTUBE_VIDEO_ID_CAPACITY - 1u];
    int length = seconds == 0u
        ? snprintf(target, sizeof(target), "https://www.youtube.com/watch?v=%s", id)
        : snprintf(target, sizeof(target), "https://www.youtube.com/watch?v=%s&t=%u", id, seconds);
    if (length <= 0 || (size_t) length >= sizeof(target)
        || (size_t) length >= capacity) return false;
    memcpy(output, target, (size_t) length + 1u);
    return true;
}

static bool lite_query_value(const char *, const char *, char *, size_t);

YoutubeLiteRoute youtube_lite_route(const char *url)
{
    if (url == NULL) return YOUTUBE_LITE_ROUTE_NONE;
    char canonical[TILEFINCH_URL_SERIALIZED_LIMIT];
    url = lite_canonical_url(url, canonical, sizeof(canonical));
    char video_id[YOUTUBE_VIDEO_ID_CAPACITY];
    if (youtube_watch_url_video_id(url, video_id))
        return YOUTUBE_LITE_ROUTE_WATCH;
    TilefinchUrl parsed;
    if (!tilefinch_url_parse(url, &parsed)
        || (parsed.scheme != TILEFINCH_URL_SCHEME_HTTPS
            && parsed.scheme != TILEFINCH_URL_SCHEME_HTTP)
        || !lite_youtube_host(&parsed)) return YOUTUBE_LITE_ROUTE_NONE;
    if (parsed.has_query && (parsed.path_length == 0 || lite_path_is(&parsed, "/"))) {
        char chooser[2];
        if (lite_query_value(url, "tilefinch_channels", chooser, sizeof(chooser))
            && strcmp(chooser, "1") == 0)
            return YOUTUBE_LITE_ROUTE_ACCOUNT_CHANNELS;
    }
    if (parsed.path_length == 0 || lite_path_is(&parsed, "/")
        || lite_path_is(&parsed, "/feed/subscriptions")
        || lite_path_is(&parsed, "/feed/recommended"))
        return YOUTUBE_LITE_ROUTE_HOME;
    if (lite_path_is(&parsed, "/results"))
        return YOUTUBE_LITE_ROUTE_SEARCH;
    if (lite_path_is(&parsed, "/feed/playlists"))
        return YOUTUBE_LITE_ROUTE_PLAYLISTS;
    if (lite_path_is(&parsed, "/playlist"))
        return YOUTUBE_LITE_ROUTE_PLAYLIST;
    if (lite_path_is(&parsed, "/feed/history"))
        return YOUTUBE_LITE_ROUTE_HISTORY;
    const char *path = parsed.value + parsed.path_offset;
    if ((parsed.path_length > 2u && path[0] == '/' && path[1] == '@')
        || (parsed.path_length > 9u
            && memcmp(path, "/channel/", 9) == 0)
        || (parsed.path_length > 3u && memcmp(path, "/c/", 3) == 0)
        || (parsed.path_length > 6u && memcmp(path, "/user/", 6) == 0))
        return YOUTUBE_LITE_ROUTE_CHANNEL;
    /* Unsupported service paths still belong to our native provider. Never
       fall through to executing the full YouTube application. */
    return YOUTUBE_LITE_ROUTE_HOME;
}

static const char *lite_find_bytes(const char *start, const char *end,
                                   const char *needle)
{
    size_t length = strlen(needle);
    if (length == 0) return start;
    if ((size_t) (end - start) < length) return NULL;
    /* Camel-case keys normally have a much rarer interior capital than
       their first letter. Search for that byte, then verify the full key. */
    size_t anchor = 0;
    for (size_t i = 1; i < length; i++) {
        if (needle[i] >= 'A' && needle[i] <= 'Z') {
            anchor = i;
            break;
        }
    }
    const char *stop = end - (length - anchor - 1u);
    const char *scan = start + anchor;
    while (scan < stop) {
        const char *hit = memchr(scan, needle[anchor], (size_t)(stop - scan));
        if (hit == NULL) break;
        const char *at = hit - anchor;
        if (*at == *needle && memcmp(at, needle, length) == 0) return at;
        scan = hit + 1;
    }
    return NULL;
}

static bool lite_hex(char byte, unsigned *value)
{
    if (byte >= '0' && byte <= '9') *value = (unsigned) (byte - '0');
    else if (byte >= 'a' && byte <= 'f')
        *value = (unsigned) (byte - 'a' + 10);
    else if (byte >= 'A' && byte <= 'F')
        *value = (unsigned) (byte - 'A' + 10);
    else return false;
    return true;
}

static bool lite_append_utf8(char *output, size_t capacity,
                             size_t *length, unsigned codepoint)
{
    unsigned char bytes[4];
    size_t count = tilefinch_utf8_encode(codepoint, bytes);
    if (count == 0 || *length >= capacity
        || count > capacity - 1u - *length) return false;
    memcpy(output + *length, bytes, count);
    *length += count;
    return true;
}

static bool lite_decode_hex_escape(const char **at, const char *end,
                                   size_t digits, unsigned *value)
{
    if ((size_t) (end - *at) < digits) return false;
    unsigned decoded = 0;
    for (size_t i = 0; i < digits; i++) {
        unsigned nibble = 0;
        if (!lite_hex((*at)[i], &nibble)) return false;
        decoded = (decoded << 4) | nibble;
    }
    *at += digits;
    *value = decoded;
    return true;
}

/* The code point of a \xHH or \uHHHH escape whose introducer has been
   consumed, joining a \u surrogate pair. A lone low surrogate has no UTF-8
   form and becomes U+FFFD, as a browser shows it; a high surrogate without
   its low half is malformed. */
static bool lite_decode_escape_codepoint(const char **at, const char *end,
                                         char escape, unsigned *codepoint)
{
    if (!lite_decode_hex_escape(at, end, escape == 'x' ? 2u : 4u, codepoint))
        return false;
    if (escape != 'u') return true;
    if (*codepoint >= 0xdc00u && *codepoint <= 0xdfffu) {
        *codepoint = 0xfffdu;
        return true;
    }
    if (*codepoint < 0xd800u || *codepoint > 0xdbffu) return true;
    if ((size_t) (end - *at) < 6u || (*at)[0] != '\\' || (*at)[1] != 'u')
        return false;
    *at += 2;
    unsigned low = 0;
    if (!lite_decode_hex_escape(at, end, 4u, &low)
        || low < 0xdc00u || low > 0xdfffu) return false;
    *codepoint = 0x10000u + ((*codepoint - 0xd800u) << 10) + (low - 0xdc00u);
    return true;
}

#include "youtube_page_data.inc"

/*
 * The page's ytInitialData as JSON text, in whichever carrier the page uses
 * (youtube_page_data.inc). Only that bounded value is decoded; no script is
 * evaluated.
 */
static char *lite_initial_data(Budget *budget, const char *source,
                               size_t source_length, size_t *decoded_length)
{
    size_t from = 0;
    YoutubePageDataSite site;
    if (!youtube_page_data_find(source, source_length, &from, source_length,
                                YOUTUBE_PAGE_DATA_INITIAL, &site))
        return NULL;
    size_t capacity = youtube_page_data_capacity(&site, source_length);
    char *decoded = budget_malloc_category(
        budget, BUDGET_CATEGORY_RESOURCE, capacity);
    if (decoded == NULL) return NULL;
    YoutubePageDataDecoder decoder;
    youtube_page_data_decoder_init(&decoder, &site);
    size_t used = 0;
    if (youtube_page_data_decode(&decoder, source, source_length,
            source_length, decoded, capacity, &used)
        != YOUTUBE_PAGE_DATA_DONE) {
        budget_free(budget, decoded);
        return NULL;
    }
    *decoded_length = used;
    return decoded;
}

/*
 * Trims an already bounded snippet to its visible byte budget on a UTF-8
 * boundary and marks the cut. The caller's buffer must leave room for the
 * marker, which is what separates the budget from the buffer size.
 */
static void lite_clamp_snippet(char *text, size_t capacity, size_t budget)
{
    static const char marker[] = "\xe2\x80\xa6";
    size_t marker_length = sizeof(marker) - 1u;
    if (text == NULL || capacity <= budget + marker_length) return;
    size_t length = strlen(text);
    if (length <= budget) return;
    length = tilefinch_utf8_complete_prefix(text, budget);
    /* "Friday.…" reads as two stops: the marker replaces trailing
       punctuation as well as space. */
    while (length > 0 && ((unsigned char) text[length - 1u] <= ' '
           || strchr(".,;:", text[length - 1u]) != NULL)) length--;
    memcpy(text + length, marker, marker_length + 1u);
}

/* Provider JSON is read with the shared bounded scanner
   (tilefinch/json_scan.h): its string decoding, and its validated value
   spans nested at most this deep. */
#define LITE_JSON_DEPTH 48u

static bool lite_json_string_bounded(const char *at, const char *end,
                                     char *output, size_t output_size,
                                     bool truncate)
{
    JsonCursor json = {at, end};
    return at < end && *at == '"'
        && json_scan_string_copy(&json, output, output_size,
                                 truncate ? JSON_SCAN_TRUNCATE : 0u, NULL);
}

static bool lite_json_string(const char *at, const char *end,
                             char *output, size_t output_size)
{
    return lite_json_string_bounded(
        at, end, output, output_size, false);
}

static bool lite_json_span(const char *at, const char *end,
                           YoutubeLiteSpan *span)
{
    JsonCursor json = {at, end}, value;
    if (!json_scan_value_span(&json, LITE_JSON_DEPTH, &value)) return false;
    *span = (YoutubeLiteSpan) {value.at, value.end};
    return true;
}

static const char *lite_json_space(const char *at, const char *end)
{
    JsonCursor json = {at, end};
    json_scan_space(&json);
    return json.at;
}

static bool lite_json_key(const YoutubeLiteSpan *scope, const char *key,
                          const char *after, YoutubeLiteSpan *value)
{
    size_t key_length = strlen(key);
    const char *at = after == NULL || after < scope->start
        ? scope->start : after;
    while (at < scope->end) {
        const char *found = lite_find_bytes(at, scope->end, key);
        if (found == NULL) return false;
        if (found > scope->start && found[-1] == '"'
            && found + key_length < scope->end
            && found[key_length] == '"') {
            size_t slashes = 0;
            const char *back = found - 1;
            while (back > scope->start && back[-1] == '\\') {
                slashes++;
                back--;
            }
            if ((slashes & 1u) == 0) {
                const char *colon = lite_json_space(
                    found + key_length + 1, scope->end);
                if (colon < scope->end && *colon == ':'
                    && lite_json_span(colon + 1, scope->end, value)) {
                    return true;
                }
            }
        }
        at = found + key_length;
    }
    return false;
}

static bool lite_json_key_string(const YoutubeLiteSpan *scope,
                                 const char *key, char *output,
                                 size_t output_size)
{
    YoutubeLiteSpan value;
    return lite_json_key(scope, key, NULL, &value)
        && lite_json_string(value.start, value.end, output, output_size);
}

static bool lite_json_key_string_truncated(
    const YoutubeLiteSpan *scope, const char *key,
    char *output, size_t output_size)
{
    YoutubeLiteSpan value;
    return lite_json_key(scope, key, NULL, &value)
        && lite_json_string_bounded(
            value.start, value.end, output, output_size, true);
}

typedef enum {
    YOUTUBE_LITE_SCAN_PENDING = 0,
    YOUTUBE_LITE_SCAN_FOUND,
    YOUTUBE_LITE_SCAN_EXHAUSTED
} YoutubeLiteScanStatus;

static bool lite_json_key_string_at(
    const char *source, size_t source_length, size_t at,
    const char *key, char *output, size_t output_size)
{
    size_t key_length = strlen(key);
    if (at >= source_length || source[at] != key[0]
        || key_length > source_length - at
        || memcmp(source + at, key, key_length) != 0
        || at == 0 || source[at - 1u] != '"'
        || at + key_length >= source_length
        || source[at + key_length] != '"') return false;
    size_t slashes = 0;
    for (size_t back = at - 1u;
         back != 0 && source[back - 1u] == '\\'; back--) slashes++;
    if ((slashes & 1u) != 0) return false;
    const char *colon = source + at + key_length + 1u;
    const char *end = source + source_length;
    colon = lite_json_space(colon, end);
    if (colon >= end || *colon != ':') return false;
    colon = lite_json_space(colon + 1, end);
    return colon < end && *colon == '"'
        && lite_json_string(colon, end, output, output_size);
}

/* Large provider responses are retained only after the bounded transport has
   finished, but walking them is still device work. Keep every subsequent
   lexical search resumable too: one search step examines at most 16 KiB of
   candidate positions.
   The helper deliberately matches lite_json_key's quoted-key contract while
   accepting only bounded string values, so a hostile megabyte string cannot
   turn a successful key match into another unbounded unit. */
static YoutubeLiteScanStatus lite_json_key_string_scan_pump(
    const char *source, size_t source_length, size_t scan_limit,
    const char *key, size_t *offset, char *output, size_t output_size)
{
    enum { SCAN_BYTES_PER_PUMP = 16u * 1024u };
    if (source == NULL || key == NULL || offset == NULL || output == NULL
        || output_size == 0) return YOUTUBE_LITE_SCAN_EXHAUSTED;
    if (scan_limit > source_length) scan_limit = source_length;
    if (*offset > scan_limit) *offset = scan_limit;
    size_t key_length = strlen(key);
    size_t stop = *offset + SCAN_BYTES_PER_PUMP;
    if (stop < *offset || stop > scan_limit) stop = scan_limit;
    for (size_t at = *offset; at < stop; at++) {
        if (!lite_json_key_string_at(
                source, source_length, at, key, output, output_size)) {
            continue;
        }
        *offset = at + key_length;
        return YOUTUBE_LITE_SCAN_FOUND;
    }
    *offset = stop;
    return stop == scan_limit
        ? YOUTUBE_LITE_SCAN_EXHAUSTED : YOUTUBE_LITE_SCAN_PENDING;
}

static YoutubeLiteScanStatus lite_bytes_scan_pump(
    const char *source, size_t source_length, size_t scan_limit,
    const char *needle, size_t *offset, size_t *found_offset)
{
    enum { SCAN_BYTES_PER_PUMP = 16u * 1024u };
    if (source == NULL || needle == NULL || offset == NULL)
        return YOUTUBE_LITE_SCAN_EXHAUSTED;
    if (scan_limit > source_length) scan_limit = source_length;
    if (*offset > scan_limit) *offset = scan_limit;
    size_t needle_length = strlen(needle);
    size_t stop = *offset + SCAN_BYTES_PER_PUMP;
    if (stop < *offset || stop > scan_limit) stop = scan_limit;
    size_t at = *offset;
    while (at < stop) {
        const char *candidate = memchr(source + at, needle[0], stop - at);
        if (candidate == NULL) break;
        at = (size_t) (candidate - source);
        if (needle_length <= source_length - at
            && memcmp(source + at, needle, needle_length) == 0) {
            if (found_offset != NULL) *found_offset = at;
            *offset = at + needle_length;
            return YOUTUBE_LITE_SCAN_FOUND;
        }
        at++;
    }
    *offset = stop;
    return stop == scan_limit
        ? YOUTUBE_LITE_SCAN_EXHAUSTED : YOUTUBE_LITE_SCAN_PENDING;
}

static bool lite_text_runs(const YoutubeLiteSpan *scope, const char *key,
                           char *output, size_t output_size)
{
    YoutubeLiteSpan text;
    if (!lite_json_key(scope, key, NULL, &text) || output_size == 0)
        return false;
    if (lite_json_key_string_truncated(
            &text, "simpleText", output, output_size)) return true;
    YoutubeLiteSpan runs;
    if (!lite_json_key(&text, "runs", NULL, &runs)) return false;
    size_t used = 0;
    const char *after = runs.start;
    bool found = false;
    while (after < runs.end && used < output_size - 1u) {
        YoutubeLiteSpan value;
        if (!lite_json_key(&runs, "text", after, &value)) break;
        char part[YOUTUBE_LITE_COMMENT_TEXT_LIMIT] = {0};
        if (!lite_json_string_bounded(
                value.start, value.end, part, sizeof(part), true)) break;
        size_t length = strlen(part);
        if (length > output_size - 1u - used)
            length = output_size - 1u - used;
        length = tilefinch_utf8_complete_prefix(part, length);
        memcpy(output + used, part, length);
        used += length;
        found = true;
        after = value.end;
    }
    output[used] = '\0';
    return found;
}

/* A display string: one longer than its buffer keeps a prefix cut on a
   UTF-8 boundary rather than being lost. */
static bool lite_text_object(const YoutubeLiteSpan *scope, const char *key,
                             char *output, size_t output_size)
{
    YoutubeLiteSpan text;
    if (!lite_json_key(scope, key, NULL, &text)) return false;
    return lite_json_key_string_truncated(&text, "text", output, output_size)
        || lite_json_key_string_truncated(
               &text, "simpleText", output, output_size);
}

static bool lite_valid_video_id(const char *id)
{
    size_t length = strnlen(id, YOUTUBE_VIDEO_ID_CAPACITY);
    if (length == 0 || length >= YOUTUBE_VIDEO_ID_CAPACITY) return false;
    for (size_t i = 0; i < length; i++) {
        unsigned char byte = (unsigned char) id[i];
        if (!isalnum(byte) && byte != '-' && byte != '_') return false;
    }
    return true;
}

static bool lite_valid_account_id(const char *id, bool channel)
{
    if (id == NULL) return false;
    size_t length = strnlen(id, YOUTUBE_ACCOUNT_ID_CAPACITY);
    if (length == 0u || length >= YOUTUBE_ACCOUNT_ID_CAPACITY
        || (channel && (length != 24u || id[0] != 'U' || id[1] != 'C')))
        return false;
    for (size_t i = 0; i < length; i++)
        if (!((id[i] >= 'a' && id[i] <= 'z') || (id[i] >= 'A' && id[i] <= 'Z')
            || (id[i] >= '0' && id[i] <= '9') || id[i] == '-' || id[i] == '_'))
            return false;
    return true;
}

static bool lite_video_duplicate(const YoutubeLiteVideo *videos,
                                 size_t count, const char *id)
{
    for (size_t i = 0; i < count; i++) {
        if (strcmp(videos[i].id, id) == 0) return true;
    }
    return false;
}

static bool lite_json_member(const YoutubeLiteSpan *object, const char *name,
                             YoutubeLiteSpan *value);

static bool lite_parse_video(const YoutubeLiteSpan *renderer,
                             bool modern, YoutubeLiteVideo *video)
{
    YoutubeLiteVideo parsed = {0};
    if (!lite_json_key_string(
            renderer, "videoId", parsed.id, sizeof(parsed.id))
        || !lite_valid_video_id(parsed.id)) return false;
    /* A private or deleted playlist entry still names its video but says
       it cannot be played. Only a playlist page keeps it, as a row its
       owner can remove (lite_parse_video_renderer). */
    YoutubeLiteSpan playable;
    parsed.unplayable = lite_json_member(renderer, "isPlayable", &playable)
        && playable.end - playable.start == 5
        && memcmp(playable.start, "false", 5u) == 0;
    if (!lite_text_object(
            renderer, modern ? "headline" : "title",
            parsed.title, sizeof(parsed.title))) {
        snprintf(parsed.title, sizeof(parsed.title), "YouTube video");
    }
    (void) lite_text_object(
        renderer, "shortBylineText",
        parsed.channel, sizeof(parsed.channel));
    /* A live or upcoming entry has no length; its thumbnail status ("LIVE",
       "Upcoming", in the page's language) takes the duration's place, and
       an upcoming entry's scheduled time takes the published line's. View
       counts are runs ("98" " watching"), so they are joined. */
    if (!lite_text_object(
            renderer, "lengthText",
            parsed.duration, sizeof(parsed.duration))
        /* A channel's featured live stream states a length of 0:00. */
        || strcmp(parsed.duration, "0:00") == 0) {
        parsed.duration[0] = '\0';
        (void) lite_text_runs(
            renderer, "thumbnailOverlayTimeStatusRenderer",
            parsed.duration, sizeof(parsed.duration));
    }
    (void) lite_text_runs(
        renderer, "shortViewCountText",
        parsed.views, sizeof(parsed.views));
    if (!lite_text_object(
            renderer, "publishedTimeText",
            parsed.published, sizeof(parsed.published)))
        (void) lite_text_runs(
            renderer, "upcomingEventText",
            parsed.published, sizeof(parsed.published));
    /*
     * Search results carry a description snippet. The mobile page spells it
     * descriptionSnippet on its renderers; the desktop shape wraps the same
     * text in detailedMetadataSnippets. Either way it arrives as runs whose
     * query-match segments are split apart, so the runs are joined and then
     * clamped to what a result row can show.
     */
    YoutubeLiteSpan snippets;
    if (!lite_text_runs(
            renderer, "descriptionSnippet",
            parsed.snippet, sizeof(parsed.snippet))
        && lite_json_key(
               renderer, "detailedMetadataSnippets", NULL, &snippets)) {
        (void) lite_text_runs(
            &snippets, "snippetText",
            parsed.snippet, sizeof(parsed.snippet));
    }
    lite_clamp_snippet(
        parsed.snippet, sizeof(parsed.snippet),
        YOUTUBE_LITE_SNIPPET_BUDGET);
    *video = parsed;
    return true;
}

/* Read an immediate member, not a similarly named field in an endpoint or
   another nested card. Values are skipped with the existing depth-bounded
   scanner; no DOM or general-purpose JSON allocation is needed. */
static bool lite_json_member(const YoutubeLiteSpan *object, const char *name,
                             YoutubeLiteSpan *value)
{
    if (object == NULL || object->start == object->end
        || *object->start != '{') return false;
    JsonCursor at;
    return json_scan_member((JsonCursor) {object->start, object->end},
                            name, LITE_JSON_DEPTH, 256u, &at)
        && lite_json_span(at.at, at.end, value);
}

static bool lite_member_string(const YoutubeLiteSpan *object, const char *name,
                               char *output, size_t capacity, bool truncate)
{
    YoutubeLiteSpan value;
    return lite_json_member(object, name, &value)
        && lite_json_string_bounded(
               value.start, value.end, output, capacity, truncate);
}

static bool lite_array_next(const YoutubeLiteSpan *array, const char **cursor,
                            YoutubeLiteSpan *value)
{
    if (array->start == array->end || *array->start != '[') return false;
    const char *at = lite_json_space(
        *cursor == NULL ? array->start + 1 : *cursor, array->end);
    if (at < array->end && *at == ',') at++;
    at = lite_json_space(at, array->end);
    if (at == array->end || *at == ']'
        || !lite_json_span(at, array->end, value)) return false;
    *cursor = value->end;
    return true;
}

static bool lite_parse_lockup(const YoutubeLiteSpan *renderer,
                              YoutubeLiteVideo *video)
{
    YoutubeLiteVideo parsed = {0};
    char type[48];
    if (!lite_member_string(renderer, "contentType", type, sizeof(type), false)
        || strcmp(type, "LOCKUP_CONTENT_TYPE_VIDEO") != 0
        || !lite_member_string(renderer, "contentId", parsed.id,
                               sizeof(parsed.id), false)
        || !lite_valid_video_id(parsed.id)) return false;

    YoutubeLiteSpan metadata, model, title, content, rows;
    if (lite_json_member(renderer, "metadata", &metadata)
        && lite_json_member(&metadata, "lockupMetadataViewModel", &model)) {
        if (lite_json_member(&model, "title", &title))
            (void) lite_member_string(&title, "content", parsed.title,
                                      sizeof(parsed.title), true);
        if (lite_json_member(&model, "metadata", &metadata)
            && lite_json_member(&metadata, "contentMetadataViewModel", &content)
            && lite_json_member(&content, "metadataRows", &rows)) {
            const char *row_cursor = NULL;
            YoutubeLiteSpan row, parts, part, text;
            /* Rows are channel, then views and age, then a snippet. A
               channel's own tab omits the channel row: its one row holds
               views and age, two parts where a channel row has one. */
            unsigned row_count = 0, single_parts = 0;
            while (row_count < 2u
                   && lite_array_next(&rows, &row_cursor, &row)) row_count++;
            if (row_count == 1u && lite_json_member(&row, "metadataParts", &parts)) {
                const char *part_cursor = NULL;
                while (single_parts < 2u
                       && lite_array_next(&parts, &part_cursor, &part)) single_parts++;
            }
            row_cursor = NULL;
            for (unsigned row_at = 0; row_at < 8u
                 && lite_array_next(&rows, &row_cursor, &row); row_at++) {
                if (!lite_json_member(&row, "metadataParts", &parts)) continue;
                unsigned slot = single_parts == 2u ? 1u : row_at;
                const char *part_cursor = NULL;
                for (unsigned part_at = 0; part_at < 8u
                     && lite_array_next(&parts, &part_cursor, &part); part_at++) {
                    if (!lite_json_member(&part, "text", &text)) continue;
                    char *output = slot == 0 ? parsed.channel
                        : slot == 1 && part_at == 0 ? parsed.views
                        : slot == 1 && part_at == 1 ? parsed.published
                        : slot == 2 && part_at == 0 ? parsed.snippet : NULL;
                    size_t capacity = slot == 0 ? sizeof(parsed.channel)
                        : slot == 2 ? sizeof(parsed.snippet)
                        : sizeof(parsed.views);
                    if (output != NULL && output[0] == '\0')
                        (void) lite_member_string(
                            &text, "content", output, capacity, true);
                }
            }
        }
    }
    if (parsed.title[0] == '\0')
        snprintf(parsed.title, sizeof(parsed.title), "YouTube video");
    YoutubeLiteSpan image, badge;
    if (lite_json_member(renderer, "contentImage", &image)) {
        const char *after = image.start;
        for (unsigned badges = 0; badges < 16u
             && lite_json_key(&image, "thumbnailBadgeViewModel", after, &badge);
             badges++) {
            char duration[YOUTUBE_LITE_METADATA_LIMIT] = {0};
            char style[48];
            if (lite_member_string(&badge, "badgeStyle", style,
                                   sizeof(style), false)
                && strstr(style, "BADGE_STYLE_LIVE") != NULL) {
                parsed.broadcast = YOUTUBE_LITE_BROADCAST_LIVE;
                (void) lite_member_string(&badge, "text", parsed.duration,
                                          sizeof(parsed.duration), true);
                break;
            }
            if (lite_member_string(&badge, "text", duration,
                                    sizeof(duration), false)) {
                unsigned colons = 0, digits = 0;
                bool valid = true;
                for (const char *at = duration; *at != '\0'; at++) {
                    if (*at >= '0' && *at <= '9') digits++;
                    else if (*at == ':' && digits != 0 && colons < 2u) {
                        colons++;
                        digits = 0;
                    } else { valid = false; break; }
                }
                if (valid && colons != 0 && digits == 2u) {
                    memcpy(parsed.duration, duration, sizeof(duration));
                    break;
                }
            }
            after = badge.end;
        }
    }
    lite_clamp_snippet(parsed.snippet, sizeof(parsed.snippet),
                       YOUTUBE_LITE_SNIPPET_BUDGET);
    *video = parsed;
    return true;
}

enum {
    YOUTUBE_LITE_RENDERER_VIDEO_WITH_CONTEXT = 0,
    YOUTUBE_LITE_RENDERER_VIDEO,
    YOUTUBE_LITE_RENDERER_GRID_VIDEO,
    YOUTUBE_LITE_RENDERER_COMPACT_VIDEO,
    YOUTUBE_LITE_RENDERER_LOCKUP,
    YOUTUBE_LITE_RENDERER_PLAYLIST_VIDEO,
    YOUTUBE_LITE_RENDERER_DESCRIPTION_HEADER,
    /* Watch-next and history extras, LITE_RENDERER_KEYS_RELATED only: a
       playlist card, the watch page's owner card, and containers whose
       contents are never shown (ads, Shorts shelves, mixes). */
    YOUTUBE_LITE_RENDERER_COMPACT_PLAYLIST,
    YOUTUBE_LITE_RENDERER_OWNER,
    YOUTUBE_LITE_RENDERER_DESKTOP_OWNER,
    YOUTUBE_LITE_RENDERER_SKIPPED
};
#define LITE_RENDERER_KEYS_DESCRIPTION 1u
#define LITE_RENDERER_KEYS_RELATED 2u

/* A calendar date in the device's preferred order. */
static bool lite_format_date(unsigned year, unsigned month, unsigned day,
                             char *output, size_t output_size)
{
    TilefinchDateFormat format = tilefinch_platform_preferred_date_format();
    bool month_first = format == TILEFINCH_DATE_FORMAT_MONTH_DAY_YEAR;
    int written = format == TILEFINCH_DATE_FORMAT_YEAR_MONTH_DAY
        ? snprintf(output, output_size, "%04u/%02u/%02u", year, month, day)
        : snprintf(output, output_size, "%02u/%02u/%04u",
                   month_first ? month : day, month_first ? day : month, year);
    return written > 0 && (size_t) written < output_size;
}

/* The UTC calendar date of a Unix time (days to civil date, proleptic
   Gregorian), up to the year 9999. */
static bool lite_format_unix_date(uint64_t seconds, char *output,
                                  size_t output_size)
{
    if (seconds > UINT64_C(253402300799)) return false;
    uint32_t days = (uint32_t) (seconds / 86400u) + 719468u;
    uint32_t era = days / 146097u;
    uint32_t day_of_era = days - era * 146097u;
    uint32_t year_of_era = (day_of_era - day_of_era / 1460u
        + day_of_era / 36524u - day_of_era / 146096u) / 365u;
    uint32_t day_of_year = day_of_era
        - (365u * year_of_era + year_of_era / 4u - year_of_era / 100u);
    uint32_t month_index = (5u * day_of_year + 2u) / 153u;
    unsigned day = day_of_year - (153u * month_index + 2u) / 5u + 1u;
    unsigned month = month_index < 10u ? month_index + 3u : month_index - 9u;
    unsigned year = year_of_era + era * 400u + (month <= 2u ? 1u : 0u);
    return lite_format_date(year, month, day, output, output_size);
}

/*
 * An upcoming card's scheduled line arrives as "Scheduled for
 * DATE_PLACEHOLDER": YouTube's page script puts the time from
 * upcomingEventData.startTime (Unix seconds) in place of the token. Its
 * date goes there instead, in UTC since the device keeps no time zone.
 * Without a usable start time the line is dropped, never shown with the
 * token.
 */
static void lite_upcoming_date(const YoutubeLiteSpan *upcoming, char *text)
{
    static const char token[] = "DATE_PLACEHOLDER";
    char *at = strstr(text, token);
    if (at == NULL) return;
    char seconds[24] = {0}, date[16];
    char *end = NULL;
    unsigned long long start = 0;
    if (upcoming != NULL
        && lite_member_string(upcoming, "startTime", seconds, sizeof(seconds),
                              false)
        && seconds[0] >= '0' && seconds[0] <= '9')
        start = strtoull(seconds, &end, 10);
    size_t date_length = 0;
    if (end == NULL || *end != '\0'
        || !lite_format_unix_date(start, date, sizeof(date))
        || (date_length = strlen(date)) > sizeof(token) - 1u) {
        text[0] = '\0';
        return;
    }
    /* The date is never longer than the token, so the line only shrinks. */
    char *tail = at + sizeof(token) - 1u;
    memcpy(at, date, date_length);
    memmove(at + date_length, tail, strlen(tail) + 1u);
}

/*
 * The one place a card is classified as a live or scheduled broadcast: the
 * older renderers' time-status overlay styled LIVE or UPCOMING, the desktop
 * LIVE NOW badge, upcomingEventData, or (read with the lockup's other
 * badges in lite_parse_lockup) its live badge. The provider's localized
 * label replaces the duration; lite_html_video renders every card's label.
 * The "watching"/"waiting" counts and "Scheduled for" text are read with
 * the card's other text in lite_parse_video.
 */
static void lite_parse_broadcast(const YoutubeLiteSpan *renderer,
                                 YoutubeLiteVideo *video)
{
    YoutubeLiteSpan status, upcoming;
    char style[48];
    if (lite_json_key(renderer, "thumbnailOverlayTimeStatusRenderer",
                      NULL, &status)
        && lite_member_string(&status, "style", style, sizeof(style),
                              false)) {
        uint8_t broadcast = strcmp(style, "LIVE") == 0
            ? YOUTUBE_LITE_BROADCAST_LIVE
            : strcmp(style, "UPCOMING") == 0
            ? YOUTUBE_LITE_BROADCAST_UPCOMING : YOUTUBE_LITE_BROADCAST_NONE;
        if (broadcast != YOUTUBE_LITE_BROADCAST_NONE) {
            video->broadcast = broadcast;
            video->duration[0] = '\0';
            (void) lite_text_runs(&status, "text", video->duration,
                                  sizeof(video->duration));
        }
    }
    const char *after = renderer->start;
    YoutubeLiteSpan badge;
    for (unsigned badges = 0; badges < 8u
         && video->broadcast == YOUTUBE_LITE_BROADCAST_NONE
         && lite_json_key(renderer, "metadataBadgeRenderer", after, &badge);
         badges++) {
        if (lite_member_string(&badge, "style", style, sizeof(style), false)
            && strcmp(style, "BADGE_STYLE_TYPE_LIVE_NOW") == 0) {
            video->broadcast = YOUTUBE_LITE_BROADCAST_LIVE;
            video->duration[0] = '\0';
            (void) lite_member_string(&badge, "label", video->duration,
                                      sizeof(video->duration), true);
        }
        after = badge.end;
    }
    bool scheduled = lite_json_key(renderer, "upcomingEventData", NULL,
                                   &upcoming);
    if (scheduled) video->broadcast = YOUTUBE_LITE_BROADCAST_UPCOMING;
    lite_upcoming_date(scheduled ? &upcoming : NULL, video->published);
}

/* A card, or with `keep_unplayable` also a row for an entry that cannot be
   played. */
static bool lite_parse_video_entry(const YoutubeLiteSpan *renderer,
                                   size_t kind, bool keep_unplayable,
                                   YoutubeLiteVideo *video)
{
    bool parsed = kind == YOUTUBE_LITE_RENDERER_LOCKUP
        ? lite_parse_lockup(renderer, video)
        : lite_parse_video(renderer,
                          kind == YOUTUBE_LITE_RENDERER_VIDEO_WITH_CONTEXT,
                          video);
    if (!parsed || (video->unplayable && !keep_unplayable)) return false;
    YoutubeLiteSpan overlay, value, endpoint;
    lite_parse_broadcast(renderer, video);
    if ((lite_json_key(renderer, "thumbnailOverlayResumePlaybackProgressRenderer", NULL, &overlay)
            && lite_json_member(&overlay, "percentDurationWatched", &value))
        || lite_json_member(renderer, "percentDurationWatched", &value)
        || (lite_json_member(renderer, "thumbnailOverlays", &overlay)
            && lite_json_key(&overlay, "percentDurationWatched", NULL, &value))
        || (lite_json_key(renderer, "thumbnailOverlayProgressBarViewModel", NULL, &overlay)
            && lite_json_member(&overlay, "startPercent", &value))) {
        unsigned percent = 0;
        bool valid = value.end > value.start && value.end - value.start <= 3;
        for (const char *at = value.start; valid && at < value.end; at++) {
            valid = *at >= '0' && *at <= '9';
            if (valid) percent = percent * 10u + (unsigned) (*at - '0');
        }
        if (valid && percent <= 100u) {
            video->has_progress = true;
            video->progress_percent = percent;
        }
    }
    if (lite_json_key(renderer, "watchEndpoint", NULL, &endpoint)) {
        char id[YOUTUBE_VIDEO_ID_CAPACITY];
        char seconds[32] = {0};
        if (lite_member_string(&endpoint, "videoId", id, sizeof(id), false)
            && strcmp(id, video->id) == 0
            && lite_json_member(&endpoint, "startTimeSeconds", &value)) {
            /* A JSON number, or the same text quoted. */
            const char *start = value.start, *end = value.end;
            if (start < end && *start == '"') {
                start = seconds;
                end = lite_json_string(value.start, value.end, seconds, sizeof(seconds))
                    ? seconds + strlen(seconds) : seconds;
            }
            video->has_resume = youtube_start_seconds_parse(
                start, end, &video->resume_seconds);
        }
    }
    return true;
}

static bool lite_parse_video_renderer(const YoutubeLiteSpan *renderer,
                                      size_t kind, YoutubeLiteVideo *video)
{
    return lite_parse_video_entry(renderer, kind, false, video);
}

/* New playlist cards share the recommendation renderer. Admit only the
   card's direct playback command, bound to this playlist and this video;
   nested menu actions or unrelated recommendations are not membership. */
static bool lite_playlist_lockup_matches(const YoutubeLiteSpan *renderer,
                                         const char *playlist_id,
                                         const char *video_id)
{
    static const char *const path[] = {
        "rendererContext", "commandContext", "onTap", "innertubeCommand",
        "watchEndpoint"
    };
    YoutubeLiteSpan endpoint = *renderer, next;
    for (size_t at = 0; at < sizeof(path) / sizeof(path[0]); at++) {
        if (!lite_json_member(&endpoint, path[at], &next)) return false;
        endpoint = next;
    }
    char playlist[YOUTUBE_ACCOUNT_ID_CAPACITY], video[YOUTUBE_VIDEO_ID_CAPACITY];
    return lite_member_string(&endpoint, "playlistId", playlist, sizeof(playlist), false)
        && strcmp(playlist, playlist_id) == 0
        && lite_member_string(&endpoint, "videoId", video, sizeof(video), false)
        && strcmp(video, video_id) == 0;
}

typedef struct {
    const char *name;
    unsigned char length;
} YoutubeLiteRendererKey;

#define LITE_KEY(name) {name, sizeof(name) - 1u}

/* The opening quote of the first listed key in scope at or after `at`, with
   its value's first byte. Keys are matched whole and outside strings. */
static const char *lite_next_key(const YoutubeLiteSpan *scope, const char *at,
    const YoutubeLiteRendererKey *keys, size_t key_count, size_t *kind,
    const char **value)
{
    size_t longest = 0;
    uint32_t endings = 0;
    for (size_t i = 0; i < key_count; i++) {
        size_t len = keys[i].length;
        if (len > longest) longest = len;
        endings |= UINT32_C(1) << ((unsigned char) keys[i].name[len - 1u] & 31u);
    }
    /* Only a closing key quote followed by a colon can introduce a
       renderer. Most quotes are in values. The suffix filter can only
       admit extra candidates; the length and bytes must still match. */
    const char *scan = at;
    while (scan < scope->end) {
        const char *colon = memchr(scan, ':', (size_t)(scope->end - scan));
        if (!colon) break;
        scan = colon + 1;
        const char *end = colon;
        while (end > at && (end[-1] == ' ' || end[-1] == '\t'
                            || end[-1] == '\r' || end[-1] == '\n')) end--;
        if (end - at < 3 || *--end != '"'
            || !(endings & (UINT32_C(1) << ((unsigned char)end[-1] & 31u)))) continue;
        const char *first = end;
        while (first > at && first[-1] != '"' && (size_t)(end - first) < longest) first--;
        if (first == at || first[-1] != '"') continue;
        size_t length = (size_t)(end - first);
        for (size_t i = 0; i < key_count; i++) {
            if (length != keys[i].length || memcmp(first, keys[i].name, length)) continue;
            const char *quote = first - 1, *back = quote;
            while (back > scope->start && back[-1] == '\\') back--;
            if ((quote - back) & 1) break;
            *kind = i;
            *value = lite_json_space(scan, scope->end);
            return quote;
        }
    }
    return NULL;
}

static bool lite_next_video_renderer(
    const YoutubeLiteSpan *scope, const char *after, unsigned extra_keys,
    YoutubeLiteSpan *renderer, size_t *kind)
{
    static const YoutubeLiteRendererKey keys[] = {
        LITE_KEY("videoWithContextRenderer"), LITE_KEY("videoRenderer"),
        LITE_KEY("gridVideoRenderer"), LITE_KEY("compactVideoRenderer"),
        LITE_KEY("lockupViewModel"), LITE_KEY("playlistVideoRenderer"),
        LITE_KEY("videoDescriptionHeaderRenderer"),
        LITE_KEY("compactPlaylistRenderer"), LITE_KEY("slimOwnerRenderer"),
        LITE_KEY("videoOwnerRenderer"), LITE_KEY("adSlotRenderer"),
        LITE_KEY("reelShelfRenderer"), LITE_KEY("compactRadioRenderer")
    };
    if (scope == NULL || renderer == NULL || kind == NULL) return false;
    const char *at = after == NULL || after < scope->start
        ? scope->start : after, *value;
    size_t key_count = extra_keys & LITE_RENDERER_KEYS_RELATED
        ? sizeof(keys) / sizeof(keys[0])
        : extra_keys & LITE_RENDERER_KEYS_DESCRIPTION
        ? YOUTUBE_LITE_RENDERER_DESCRIPTION_HEADER + 1u
        : YOUTUBE_LITE_RENDERER_DESCRIPTION_HEADER;
    const char *key;
    while ((key = lite_next_key(scope, at, keys, key_count, kind, &value)) != NULL) {
        if ((*kind != YOUTUBE_LITE_RENDERER_DESCRIPTION_HEADER
                || (extra_keys & LITE_RENDERER_KEYS_DESCRIPTION))
            && lite_json_span(value, scope->end, renderer)) return true;
        at = key + 1;
    }
    return false;
}

/* A query parameter, percent-decoded. One that does not fit leaves an empty
   string, unless `truncate` keeps its longest prefix that ends on a UTF-8
   boundary. */
static bool lite_query_value_bounded(const char *url, const char *name,
                                     char *output, size_t output_size,
                                     bool truncate)
{
    TilefinchUrl parsed;
    if (output_size != 0) output[0] = '\0';
    if (!tilefinch_url_parse(url, &parsed) || !parsed.has_query
        || output_size == 0) return false;
    const char *at = parsed.value + parsed.query_offset;
    const char *end = at + parsed.query_length;
    YoutubeQueryField field;
    while (youtube_query_next(&at, end, &field)) {
        if (youtube_query_field_is(&field, name)) {
            const char *field_end = field.value_end;
            size_t used = 0;
            for (const char *value = field.value; value < field_end; value++) {
                unsigned char byte = (unsigned char) *value;
                if (byte == '+') byte = ' ';
                else if (byte == '%' && field_end - value >= 3) {
                    unsigned high = 0, low = 0;
                    if (lite_hex(value[1], &high)
                        && lite_hex(value[2], &low)) {
                        byte = (unsigned char) ((high << 4) | low);
                        value += 2;
                    }
                }
                if (byte == '\0') {
                    output[0] = '\0';
                    return false;
                }
                if (used >= output_size - 1u) {
                    used = truncate ? tilefinch_utf8_complete_prefix(output, used) : 0u;
                    output[used] = '\0';
                    return truncate;
                }
                output[used++] = (char) byte;
            }
            output[used] = '\0';
            return true;
        }
    }
    return false;
}

static bool lite_query_value(const char *url, const char *name,
                             char *output, size_t output_size)
{
    return lite_query_value_bounded(url, name, output, output_size, false);
}

/* The search box's text. A query longer than the box holds is cut on a
   UTF-8 boundary; the heading, the request and the next-page link all use
   this same text, so the page shows what was searched. */
static void lite_search_query(const char *url,
                              char output[YOUTUBE_LITE_QUERY_LIMIT])
{
    (void) lite_query_value_bounded(
        url, "search_query", output, YOUTUBE_LITE_QUERY_LIMIT, true);
}

static bool lite_url_encode(const char *input, char *output,
                            size_t output_size)
{
    static const char hex[] = "0123456789ABCDEF";
    size_t used = 0;
    for (const unsigned char *at = (const unsigned char *) input;
         *at != '\0'; at++) {
        if (isalnum(*at) || *at == '-' || *at == '_' || *at == '.'
            || *at == '~') {
            if (used >= output_size - 1u) return false;
            output[used++] = (char) *at;
        } else {
            if (used > output_size - 4u) return false;
            output[used++] = '%';
            output[used++] = hex[*at >> 4];
            output[used++] = hex[*at & 0x0fu];
        }
    }
    output[used] = '\0';
    return true;
}

static bool lite_html_reserve(YoutubeLiteHtml *html, size_t addition)
{
    if (html->failed || addition > YOUTUBE_LITE_MAXIMUM_HTML_BYTES
        || html->length > YOUTUBE_LITE_MAXIMUM_HTML_BYTES - addition) {
        html->failed = true;
        return false;
    }
    size_t needed = html->length + addition + 1u;
    if (needed <= html->capacity) return true;
    const size_t maximum_capacity =
        YOUTUBE_LITE_MAXIMUM_HTML_BYTES + 1u;
    size_t capacity = html->capacity == 0 ? 4096u : html->capacity;
    while (capacity < needed && capacity < maximum_capacity) {
        capacity = capacity > maximum_capacity / 2u
            ? maximum_capacity : capacity * 2u;
    }
    char *grown = budget_realloc_category(
        html->budget, BUDGET_CATEGORY_RESOURCE, html->data, capacity);
    if (grown == NULL) {
        html->failed = true;
        return false;
    }
    html->data = grown;
    html->capacity = capacity;
    return true;
}

static bool lite_html_bytes(YoutubeLiteHtml *html,
                            const char *text, size_t length)
{
    if (!lite_html_reserve(html, length)) return false;
    memcpy(html->data + html->length, text, length);
    html->length += length;
    html->data[html->length] = '\0';
    return true;
}

static bool lite_html_text(YoutubeLiteHtml *html, const char *text)
{
    return lite_html_bytes(html, text, strlen(text));
}

static bool lite_html_ui_markup(YoutubeLiteHtml *html, const char *markup);

static bool lite_html_vformat(YoutubeLiteHtml *html, bool localized,
                             const char *format, va_list arguments)
    __attribute__((format(printf, 3, 0)));
static bool lite_html_format(YoutubeLiteHtml *html, const char *format, ...)
    __attribute__((format(printf, 2, 3)));
static bool lite_html_ui_format(YoutubeLiteHtml *html, const char *format, ...)
    __attribute__((format(printf, 2, 3)));

static bool lite_html_vformat(YoutubeLiteHtml *html, bool localized,
                             const char *format, va_list arguments)
{
    char buffer[1024];
    int length = vsnprintf(buffer, sizeof(buffer), format, arguments);
    return length >= 0 && (size_t) length < sizeof(buffer)
        && (localized ? lite_html_ui_markup(html, buffer)
                      : lite_html_bytes(html, buffer, (size_t) length));
}

static bool lite_html_format(YoutubeLiteHtml *html, const char *format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    bool okay = lite_html_vformat(html, false, format, arguments);
    va_end(arguments);
    return okay;
}

static bool lite_html_ui_format(YoutubeLiteHtml *html, const char *format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    bool okay = lite_html_vformat(html, true, format, arguments);
    va_end(arguments);
    return okay;
}

static bool lite_html_escape_bytes(YoutubeLiteHtml *html, const char *text,
                                   size_t length)
{
    const unsigned char *at = (const unsigned char *) text;
    const unsigned char *end = at + length;
    for (; at < end; at++) {
        const char *escaped = NULL;
        if (*at == '&') escaped = "&amp;";
        else if (*at == '<') escaped = "&lt;";
        else if (*at == '>') escaped = "&gt;";
        else if (*at == '"') escaped = "&quot;";
        else if (*at == '\'') escaped = "&#39;";
        if (escaped != NULL) {
            if (!lite_html_text(html, escaped)) return false;
        } else if (!lite_html_bytes(html, (const char *) at, 1)) {
            return false;
        }
    }
    return true;
}

static bool lite_html_escape(YoutubeLiteHtml *html, const char *text)
{
    return lite_html_escape_bytes(html, text, strlen(text));
}

/* Only the surrounding markup is trusted. Keep the same escaping and
   allocation-failure handling for card, channel and detail metadata. */
static bool lite_html_wrapped(YoutubeLiteHtml *html, const char *before,
                              const char *value, const char *after)
{
    return lite_html_text(html, before) && lite_html_escape(html, value)
        && lite_html_text(html, after);
}

/* The icon name is native-template data, never service content. Small vector
   silhouettes have a box-painted fallback when optional images are disabled
   or refused. No font pack or network request is needed for either path. */
static bool lite_html_action_content(YoutubeLiteHtml *html,
    const char *label, const char *icon)
{
    static const struct { const char *name, *shape; } icons[] = {
        {"bell", "<path d='M18 9a6 6 0 0 0-12 0c0 6-2 6-2 8h16c0-2-2-2-2-8M10 20a2 2 0 0 0 4 0'/>"},
        {"bell-on", "<path fill='#eee' d='M18 9a6 6 0 0 0-12 0c0 6-2 6-2 8h16c0-2-2-2-2-8'/><path d='M10 20a2 2 0 0 0 4 0'/>"},
        {"like", "<path d='M7 10v11H3V10h4Zm0 0 5-8c2 0 3 1 2 4l-1 4h6c1 0 2 1 2 2l-2 7c0 1-1 2-2 2H7'/>"},
        {"clock", "<circle cx=12 cy=12 r=9/><path d='M12 7v5l4 2'/>"},
        {"playlist", "<path d='M4 5h12M4 10h12M4 15h7M17 14v7M13.5 17.5h7'/>"},
        {"download", "<path d='M12 3v12M7 10l5 5 5-5M4 17v4h16v-4'/>"},
        {"more", "<circle cx=4 cy=12 r=1.5/><circle cx=12 cy=12 r=1.5/><circle cx=20 cy=12 r=1.5/>"}
    };
    const char *shape = NULL;
    for (size_t i = 0; icon != NULL && i < sizeof(icons) / sizeof(icons[0]); i++)
        if (strcmp(icon, icons[i].name) == 0) { shape = icons[i].shape; break; }
    if (icon != NULL && shape == NULL) return false;
    const char *translated = tilefinch_ui_logical_text(label);
    return lite_html_wrapped(html, "aria-label=\"", translated, "\" title=\"")
        && lite_html_escape(html, translated)
        && lite_html_text(html, "\">")
        && (icon == NULL ? lite_html_escape(html, translated)
            : lite_html_format(html, "<span aria-hidden=true class=\"action-icon icon-%s\">"
                "<i class=a></i><i class=b></i><i class=c></i>%s", icon,
                strcmp(icon, "playlist") == 0 ? "<i class=d></i>" : "")
                && lite_html_text(html, "<svg class=action-vector aria-hidden=true xmlns='http://www.w3.org/2000/svg' "
                    "width=20 height=20 viewBox='0 0 24 24'><rect width=24 height=24 fill='#0f0f0f'/>"
                    "<g fill=none stroke='#eee' stroke-width='1.6' stroke-linecap=round stroke-linejoin=round>")
                && lite_html_text(html, shape) && lite_html_text(html, "</g></svg></span>"));
}

/* Only trusted native templates use {{English key}}. Values are escaped as
   data, including inside quoted attributes; author text never enters here.
   Format arguments in these templates are validated IDs or numeric values. */
static bool lite_html_ui_markup(YoutubeLiteHtml *html, const char *markup)
{
    const char *at = markup, *start;
    while ((start = strstr(at, "{{")) != NULL) {
        const char *end = strstr(start + 2, "}}");
        char key[256];
        if (end == NULL || end - start - 2 >= (ptrdiff_t) sizeof(key)) return false;
        size_t length = (size_t)(end - start - 2);
        memcpy(key, start + 2, length);
        key[length] = '\0';
        if (!lite_html_bytes(html, at, (size_t)(start - at))
            || !lite_html_escape(html, tilefinch_ui_logical_text(key))) return false;
        at = end + 2;
    }
    return lite_html_text(html, at);
}

static bool lite_html_continuation_link(
    YoutubeLiteHtml *html, const char *base_url, const char *token,
    const char *label)
{
    char encoded[YOUTUBE_LITE_CONTINUATION_LIMIT * 3u] = {0};
    return base_url != NULL && token != NULL && token[0] != '\0'
        && label != NULL
        && lite_url_encode(token, encoded, sizeof(encoded))
        && lite_html_text(html, "<p><a class=more href=\"")
        && lite_html_escape(html, base_url)
        && lite_html_text(html, encoded)
        && lite_html_wrapped(html, "\">", tilefinch_ui_logical_text(label), "</a></p>");
}

enum { LITE_PAGE_PLAIN = 0, LITE_PAGE_WATCH, LITE_PAGE_CHANNEL };

static bool lite_html_search_filters(YoutubeLiteHtml *, const char *, const char *);

static bool lite_html_header(YoutubeLiteHtml *html, const char *query,
                             const char *page_title,
                             bool search_autofocus,
                             bool compact_results, bool signed_in, unsigned page,
                             const char *filter_url)
{
    static const char prefix[] =
        "<!doctype html><html><head><meta charset=utf-8>"
        "<meta name=viewport content=\"width=device-width,initial-scale=1\">"
        "<title>";
    static const char style[] =
        "</title><style>"
        "*{box-sizing:border-box}html{background:#0f0f0f;color:#f1f1f1}"
        "body{margin:0;font-family:Arial,sans-serif;font-size:14px}"
        "header{background:#0f0f0f;border-bottom:1px solid #333;padding:8px 10px}"
        ".top{display:flex;align-items:baseline;gap:10px;margin-bottom:8px}"
        ".brand{color:#fff;text-decoration:none;font-size:19px;font-weight:bold}"
        ".account{color:#ddd;text-decoration:none;font-size:12px;padding:5px}";
    static const char account_header_style[] =
        ".account-menu{position:relative}.account-menu summary{list-style:none;font-weight:normal}"
        ".account-panel{position:fixed;left:10px;top:36px;width:calc(100% - 20px);max-width:460px;z-index:3;background:#222;border:1px solid #666;padding:10px}"
        ".account-panel h2{font-size:16px;line-height:20px;margin:0 0 4px}"
        ".account-panel p{font-size:12px;line-height:16px;margin:4px 0}"
        ".account-panel a{display:inline-block;color:#ddd;font-size:13px;line-height:18px;margin:3px 10px 3px 0}";
    static const char header_tail[] =
        ".feed-status{font-size:11px;white-space:nowrap;height:16px;color:#aaa}"
        ".feed-refresh{color:#ddd;font-size:12px;display:inline-block;white-space:nowrap;margin:4px 0 10px}"
        ".feed-home{position:relative}.feed-home h1{padding-right:130px}"
        ".feed-home .feed-refresh.corner{position:absolute;right:10px;top:18px;margin:0}"
        ".watch-progress{position:absolute;left:0;bottom:0;width:100%;height:3px;background:#666}"
        ".watch-progress-fill{display:block;height:3px;background:#f33}"
        "form{display:flex;gap:6px;width:100%}";
    static const char filters_style[] =
        /* The two forms are siblings. Only the disclosure sits in the
           search row; the open panel pushes the results down normally. */
        ".search-line{position:relative}.search-line form{gap:50px}"
        ".search-line input{width:calc(100% - 126px)}"
        ".search-line button{background:#222;color:#fff;border:1px solid #666}"
        ".search-filters summary{display:block;list-style:none;position:absolute;"
        "right:82px;top:0;width:38px;height:32px;border:1px solid #666;border-radius:16px}"
        ".filtered summary,.search-filters[open] summary{background:#254663;border-color:#75beff}"
        ".search-filters i{position:absolute;display:block;left:9px;width:18px;height:2px;background:#eee}"
        ".search-filters b{position:absolute;display:block;top:-2px;width:6px;height:6px;border-radius:3px;background:#eee}"
        ".search-filters form{display:block;border:1px solid #555;border-radius:6px;"
        "margin-top:6px;padding:10px}.filter-fields{display:flex;gap:8px}"
        ".filter-field{flex:1;min-width:0}.filter-label{display:block;font-size:12px;line-height:18px;margin:4px 0 2px}"
        ".search-filters select{width:100%;height:30px;line-height:20px;padding:4px 8px;background:#222;color:#fff;border:1px solid #777}"
        ".search-filters button{width:auto;min-width:110px;max-width:100%;margin-top:8px}"
        ".filter-reset{display:inline-block;margin-left:12px;padding:6px 0}";
    static const char form_style[] =
        "input{flex:none;width:calc(100% - 82px);min-width:0;"
        "background:#181818;color:#fff;"
        "border:1px solid #666;border-radius:16px;height:32px;"
        "line-height:16px;padding:8px 11px 6px}"
        "input:focus,button:focus,summary:focus,.icon-action:focus,.comments-link:focus{outline:2px solid #fff;outline-offset:1px}"
        "button,.play{background:#eee;color:#111;border:0;border-radius:16px;"
        "text-decoration:none}.play{padding:7px 13px}"
        "button{flex:none;width:76px;height:32px;padding:0 13px;"
        "line-height:32px;text-align:center;font-family:inherit;font-size:14px}"
        "main{padding:10px;max-width:720px;margin:0 auto}"
        "h1{font-size:18px;margin:4px 0 12px}h2{font-size:16px}"
        ".hint,.meta,.empty{color:#aaa}.empty{padding:20px 0;line-height:1.5}";
    static const char content_style[] =
        ".result-row{display:flex;gap:7px;align-items:center;margin:0 0 8px;min-height:90px}"
        ".card{display:flex;flex:1;min-width:0;color:#fff;text-decoration:none;"
        "gap:10px;min-height:90px;padding:4px;border-radius:7px}.details{display:block;position:relative;"
        "flex:none;width:40px;height:38px;color:#ddd;text-decoration:none;"
        "border:1px solid #666;border-radius:15px}"
        ".details-icon{display:block;position:absolute;left:10px;top:9px;"
        "width:18px;height:18px;border:1px solid #eee;border-radius:9px}"
        ".details-i-dot,.details-i-stem{display:block;position:absolute;left:7px;width:2px;background:#eee}"
        ".details-i-dot{top:3px;height:2px}.details-i-stem{top:7px;height:6px}"
        ".card:focus,.details:focus{outline:2px solid #fff}"
        /* Keep the skeleton on the wrapper, behind the replaced image. The
           PSP renderer deliberately flattens replaced-element decoration;
           placing the gradient on <img> can therefore cover decoded pixels
           even though CSS painting order would put its background behind
           them. This parent layer needs no animation or repeated raster. */
        ".thumb-wrap{position:relative;width:160px;min-width:0;height:90px;flex:none;"
        "background:#242424 linear-gradient(110deg,#242424 30%,"
        "#383838 48%,#242424 66%);border-radius:7px}"
        ".thumb{display:block;width:100%;height:100%;border-radius:7px;"
        "object-fit:cover}"
        /* The fixed thumbnail and gap already determine the space left for
           text. A zero flex basis avoids an intrinsic pass over every title,
           channel and snippet just to arrive at that same column width. */
        ".info{flex:1;min-width:0}.title{display:-webkit-box;-webkit-box-orient:vertical;"
        "-webkit-line-clamp:2;font-size:15px;line-height:1.25;"
        "font-weight:bold;margin:1px 0 5px;max-height:38px;overflow:clip}.meta{font-size:12px;"
        "display:block;line-height:1.35;margin-top:2px}.duration{position:"
        "absolute;right:5px;bottom:4px;color:#eee;background:rgba(0,0,0,.78);"
        "font-size:11px;line-height:1.1;padding:2px 4px;border-radius:3px}"
        ".duration.live{background:#c4302b;color:#fff;font-weight:bold}"
        ".result-row.unplayable{min-height:0}.unplayable .title{color:#888;font-weight:normal}"
        /* The snippet fills the space a 90px thumbnail leaves beside three
           metadata lines, so it is held to a single clipped line. The right
           padding is the ellipsis marker's own width: the marker is placed
           past the content edge when nothing more fits, and without that
           reserve it would be sliced by the clip and collide with the
           scrollbar. */
        ".snippet{display:block;font-size:11px;line-height:1.3;color:#8f8f8f;"
        "margin-top:3px;padding-right:13px;white-space:nowrap;overflow:clip;"
        "text-overflow:ellipsis}"
        ".hero{background:#181818;border-radius:10px;padding:18px;"
        "margin-top:8px}.hero h1{margin:0}.hero p{margin:8px 0 0;line-height:1.4}"
        /* The question and both answers fit the first screen in every
           interface language. */
        ".confirm{padding:12px 14px}.confirm h1{font-size:16px;line-height:1.3}"
        ".hero .confirm-actions{margin-top:12px}.confirm-actions a{margin-right:10px}";
    static const char watch_style[] =
        ".chapters{border:1px solid #555;border-radius:6px;margin:10px 0;padding:8px}"
        ".chapters summary{color:#fff;line-height:24px}"
        ".chapter{display:block;color:#ddd;text-decoration:none;padding:6px 0;border-top:1px solid #444;line-height:20px}"
        ".watch-hero{display:flex;gap:12px;"
        "align-items:flex-start;margin-bottom:4px}.watch-target{display:block;"
        "position:relative;overflow:hidden;background:#222;"
        "flex:0 0 48%;max-width:230px;border-radius:8px;"
        "color:#fff;text-decoration:none}.watch-target:focus{outline:2px solid "
        "#fff;outline-offset:2px}.watch{display:block;width:100%;min-width:0;"
        "aspect-ratio:16 / 9;object-fit:cover;"
        /* The badge is a painted box, not an inline <svg>: an inline SVG only
           reaches the screen through the image pipeline (discovery, NanoSVG
           parse, rasterise, decoded-image budget), so it vanished on any
           commit where images were capped or off while the glyph above it
           still drew.  Same 50x38 rectangle at radius 12 in #25282b/76% the
           native overlay paints, centred on the same point the 52x40 box
           reserved: left 50%, top 64px. */
        "border-radius:8px}.play-icon{display:block;position:absolute;"
        "left:50%;top:64px;width:50px;height:38px;margin-left:-25px;"
        "margin-top:-19px;border-radius:12px;"
        "background:rgba(37,40,43,.76);z-index:1}.play-glyph{display:block;"
        "position:absolute;left:50%;top:64px;width:52px;height:40px;"
        "margin-left:-26px;margin-top:-20px;line-height:40px;text-align:center;"
        "color:#e4e6e8;font-family:Arial,sans-serif;font-size:22px;"
        "font-weight:normal;z-index:2}"
        ".watch-copy{flex:1;min-width:0}.watch-copy h1{font-size:17px;"
        "line-height:1.25;margin:0 0 5px}.watch-meta{font-size:13px;line-height:16px;color:#ccc;"
        "margin:0}"
        ".watch-actions{position:relative;margin:8px 0 4px}.watch-actions p{margin:6px 0;line-height:36px}"
        ".watch-actions .comments-link{margin:0 6px 4px 0;line-height:18px}"
        ".watch-actions summary{line-height:28px;color:#ddd}";
    static const char action_row_style[] =
        ".watch-action-row{display:flex;align-items:center;gap:8px;flex-wrap:wrap}"
        ".watch-action-row details{display:contents}"
        ".watch-action-row .comments-link{margin:0;white-space:nowrap}"
        ".watch-action-row .icon-action{display:block;flex:none;width:40px;height:36px;padding:7px 9px}";
    /* The account menu and the action icons, shared with channel pages. */
    static const char account_menu_style[] =
        ".watch-account-menu{margin:0;padding:0;border:0;flex:none;width:40px}"
        ".watch-account-menu summary{list-style:none;border:1px solid #666;border-radius:16px}"
        ".watch-account-panel{position:absolute;left:0;top:44px;width:100%;padding:8px;"
        "background:#222;border:1px solid #666;border-radius:6px;z-index:3}";
    static const char icon_style[] =
        ".action-icon{display:block;position:relative;width:20px;height:20px;color:#eee}"
        ".action-vector{display:block;position:absolute;left:0;top:0;width:20px;height:20px}"
        ".action-icon i{display:block;position:absolute}";
    static const char account_icon_style[] =
        ".icon-bell .a{left:4px;top:2px;width:12px;height:13px;border:2px solid #eee;border-radius:6px}"
        ".icon-bell .b{left:2px;top:14px;width:16px;height:2px;background:#eee}"
        ".icon-bell .c{left:8px;top:18px;width:4px;height:2px;background:#eee;border-radius:2px}"
        ".icon-bell-on .a{left:4px;top:2px;width:12px;height:13px;background:#eee;border-radius:6px}"
        ".icon-bell-on .b{left:2px;top:14px;width:16px;height:2px;background:#eee}"
        ".icon-bell-on .c{left:8px;top:18px;width:4px;height:2px;background:#eee;border-radius:2px}"
        ".icon-like .a{left:7px;top:7px;width:12px;height:12px;border:2px solid #eee;border-radius:2px}"
        ".icon-like .b{left:1px;top:8px;width:4px;height:11px;background:#eee}"
        ".icon-like .c{left:8px;top:1px;width:5px;height:9px;border:2px solid #eee;border-radius:2px}"
        ".icon-clock .a{left:1px;top:1px;width:18px;height:18px;border:2px solid #eee;border-radius:10px}"
        ".icon-clock .b{left:9px;top:4px;width:2px;height:7px;background:#eee}"
        ".icon-clock .c{left:9px;top:9px;width:5px;height:2px;background:#eee}"
        ".icon-playlist .a{left:1px;top:3px;width:12px;height:12px;border-top:2px solid #eee;border-bottom:2px solid #eee}"
        ".icon-playlist .b{left:1px;top:8px;width:12px;height:2px;background:#eee}"
        ".icon-playlist .c{left:15px;top:14px;width:6px;height:2px;background:#eee}"
        ".icon-playlist .d{left:17px;top:12px;width:2px;height:6px;background:#eee}";
    static const char download_icon_style[] =
        ".icon-download .a{left:8px;top:1px;width:3px;height:11px;background:#eee}"
        ".icon-download .b{left:5px;top:6px;width:9px;height:9px;border-right:3px solid #eee;border-bottom:3px solid #eee;transform:rotate(45deg)}"
        ".icon-download .c{left:2px;top:16px;width:16px;height:4px;border:2px solid #eee;border-top:0}";
    static const char more_icon_style[] =
        ".icon-more .a,.icon-more .b,.icon-more .c{top:8px;width:4px;height:4px;border-radius:2px;background:#eee}"
        ".icon-more .a{left:1px}.icon-more .b{left:8px}.icon-more .c{left:15px}";
    static const char watch_channel_style[] =
        "#yt-watch-owner{line-height:16px;margin-bottom:2px;overflow-wrap:anywhere}"
        ".watch-actions .watch-account-panel{position:static;flex:0 0 100%;display:flex;flex-wrap:wrap;gap:8px}"
        ".watch-account-panel .comments-link{white-space:normal;overflow-wrap:anywhere}"
        ".channel-avatar{display:inline-block;width:24px;height:24px;border-radius:12px;"
        "vertical-align:middle;margin-right:6px;background:#333}";
    static const char content_tail[] =
        ".playlist-heading{display:flex;align-items:center;gap:10px;margin:0 0 12px}"
        ".playlist-heading h1{flex:1;min-width:0;margin:0;font-size:16px;line-height:20px}"
        ".playlist-heading .comments-link{flex:none}"
        "p.watch-status{font-size:12px;line-height:16px;color:#aaa;min-height:16px;margin:2px 0}"
        ".description{background:#1d1d1d;border-radius:8px;padding:10px;"
        "line-height:1.45;color:#ddd}.comments-link{display:inline-block;"
        "color:#fff;border:1px solid #666;border-radius:16px;padding:7px 13px;"
        "text-decoration:none}.more{display:block;background:#272727;color:#fff;"
        "border-radius:18px;padding:10px;text-align:center;text-decoration:none;"
        "margin:12px 0}.channel{color:#aaa;text-decoration:none}"
        ".comment{border-top:1px solid #333;"
        "padding:10px 0;line-height:1.4}.comment-author{font-weight:bold}"
        ".comment-meta{color:#aaa;font-size:12px;margin-left:6px}"
        ".comment-text{margin:5px 0}.comment-likes{color:#aaa;font-size:12px}"
        "@media(max-width:380px){.thumb-wrap{width:136px;height:77px}"
        ".filter-fields{display:block}"
        ".card{min-height:77px}.title{font-size:14px}"
        ".watch-hero{display:block}.watch-target{max-width:none}"
        ".watch-copy{margin-top:10px}}";
    static const char compact_style[] =
        ".compact-results main{padding-top:7px}"
        ".compact-results h1{font-size:15px;margin:3px 0 7px}"
        ".compact-results .result-row{min-height:60px;margin-bottom:3px;gap:6px}"
        ".compact-results .card{min-height:60px;padding:2px 4px;gap:8px;align-items:center}"
        ".compact-results .thumb-wrap{width:106px;height:60px}"
        ".compact-results .thumb{border-radius:5px}"
        ".compact-results .title{font-size:13px;line-height:1.2;"
        "margin:0 0 2px;max-height:32px;overflow:clip}"
        ".compact-results .meta{font-size:11px;line-height:1.2;margin-top:1px}"
        ".compact-results .snippet{display:none}";
    static const char style_end[] = "</style></head><body";
    static const char header[] =
        "><header><div class=top>"
        "<a class=brand href=\"https://www.youtube.com/\">"
        "YouTube</a>";
    static const char search_form[] =
        "<form action=\"https://www.youtube.com/results\" method=get>"
        /* Its own text decides its direction: this page stays left to right
           in every language, which would put the "YouTube" of an Arabic
           placeholder on the wrong side of the words around it. */
        "<input id=yt-search name=search_query type=search dir=auto"
        " aria-label=\"{{Search YouTube}}\""
        " placeholder=\"{{Search YouTube}}\" value=\"";
    return lite_html_wrapped(html, prefix, page_title, style)
        && (!signed_in || lite_html_text(html, account_header_style))
        && lite_html_text(html, header_tail)
        && (!filter_url || lite_html_text(html, filters_style))
        && lite_html_text(html, form_style)
        && lite_html_text(html, content_style)
        && (page != LITE_PAGE_WATCH || lite_html_text(html, watch_style))
        && lite_html_text(html, content_tail)
        && (page != LITE_PAGE_WATCH || lite_html_text(html, action_row_style))
        && ((page != LITE_PAGE_WATCH && !(page == LITE_PAGE_CHANNEL && signed_in))
            || (lite_html_text(html, account_menu_style)
                && lite_html_text(html, icon_style)
                && (!signed_in || lite_html_text(html, account_icon_style))
                && (page != LITE_PAGE_WATCH || lite_html_text(html, download_icon_style))
                && lite_html_text(html, more_icon_style)))
        && (page != LITE_PAGE_WATCH || lite_html_text(html, watch_channel_style))
        && (page != LITE_PAGE_CHANNEL || lite_html_text(html,
            ".channel-banner{display:block;width:100%;height:76px;border-radius:8px;margin-bottom:8px}"
            ".channel-id{display:flex;align-items:center;gap:10px}"
            ".channel-avatar{flex:none;width:48px;height:48px;border-radius:24px}"
            ".channel-names{flex:1;min-width:0}"
            ".channel-id h1{margin:0;font-size:17px}.channel-id .hint{margin:2px 0 0}"
            ".channel-about{display:block;color:#aaa;font-size:12px;margin:6px 0;text-decoration:none}"
            ".channel-about:focus{outline:2px solid #fff;outline-offset:1px}"
            ".channel-links{list-style:none;margin:0 0 8px;padding:0}"
            ".channel-links li{margin:0 0 8px;line-height:1.35;overflow-wrap:anywhere}"
            ".channel-links a{color:#3ea6ff;text-decoration:none}"
            ".channel-tabs{margin:8px 0}.channel-tabs .on{background:#f1f1f1;color:#0f0f0f}"
            ".see-all{white-space:nowrap;overflow:clip;text-overflow:ellipsis;padding:10px 16px}"))
        && (page != LITE_PAGE_CHANNEL || !signed_in || lite_html_text(html,
                ".channel-actions{display:flex;flex:none;gap:6px;position:relative}"
                ".channel-actions .icon-action{display:block;width:40px;height:36px;padding:7px 9px;margin:0}"
                ".channel-actions .watch-account-panel{left:auto;right:0;width:200px;top:42px}"
                ".channel-id .watch-status{font-size:12px;line-height:16px;color:#aaa;min-height:16px;margin:0}"))
        && (!compact_results || lite_html_text(html, compact_style))
        && (tilefinch_ui_translation_bound_language() == TILEFINCH_UI_LANGUAGE_ENGLISH
            || lite_html_text(html,
                "input{width:calc(100% - 116px)}button{width:110px;font-size:13px;padding:0 8px}"
                ".top{gap:6px}.account{padding:4px}.feed-home h1{padding-right:170px}"
                ".feed-home .feed-refresh.corner{width:160px;text-align:right}"))
        && (!filter_url || tilefinch_ui_translation_bound_language() == TILEFINCH_UI_LANGUAGE_ENGLISH
            || lite_html_text(html, ".search-line input{width:calc(100% - 160px)}.search-filters summary{right:116px}"))
        && (!tilefinch_ui_language_right_to_left(
                tilefinch_ui_translation_bound_language())
            || lite_html_text(html,
                ".account,.account-panel,.feed-status,.feed-refresh,.hint,h1,h2,button{direction:rtl}"))
        && lite_html_text(html, style_end)
        && (!compact_results
            || lite_html_text(html, " class=compact-results"))
        && lite_html_text(html, header)
        && lite_html_ui_markup(html, signed_in
            ? "<details id=yt-account-menu class=account-menu><summary id=yt-account-action class=account>{{Account}}</summary><section id=yt-account-panel class=account-panel><h2>{{YouTube account}}</h2><a href=\"https://www.youtube.com/feed/recommended\">{{Recommendations}}</a><a href=\"https://www.youtube.com/feed/subscriptions\">{{Subscriptions}}</a><a href=\"https://www.youtube.com/playlist?list=WL\">{{Watch Later}}</a><a href=\"https://www.youtube.com/feed/history\">{{History}}</a><a href=\"https://www.youtube.com/feed/playlists\">{{Playlists}}</a><a id=yt-channel-picker-open href=\""
            : "<a id=yt-account-action class=account href=\"" YOUTUBE_LITE_SIGNIN_HTML_URL "\">{{Sign in}}</a>")
        && (!signed_in || (lite_html_text(html, html->channel_switching
            ? YOUTUBE_LITE_CHANNELS_URL : YOUTUBE_LITE_ACCOUNT_CHOOSER_URL)
            && lite_html_ui_markup(html, "\">{{Switch account}}</a><a id=yt-signout-open href=\"" YOUTUBE_LITE_SIGNOUT_CONFIRM_URL "\">{{Sign out}}</a><p>{{Select Account again to close.}}</p></section></details>")))
        && lite_html_ui_markup(html,
            "<a class=account href=\"https://www.youtube.com/feed/subscriptions\">{{Subscriptions}}</a>")
        && lite_html_text(html, filter_url ? "</div><div class=search-line>" : "</div>")
        && lite_html_ui_markup(html, search_form)
        && lite_html_escape(html, query)
        /* Close the value attribute before autofocus. A quote glued to the
           attribute name parses as part of the name (`autofocus"`), so the
           engine's autofocus lookup would never see it. */
        && lite_html_text(html, "\"")
        && (!search_autofocus || lite_html_text(html, " autofocus"))
        && lite_html_text(html, ">")
        && lite_html_ui_markup(html, "<button type=submit>{{Search}}</button></form>")
        && (!filter_url || (lite_html_search_filters(html, filter_url, query)
            && lite_html_text(html, "</div>")))
        && lite_html_text(html, "</header>")
        && lite_html_text(html, search_autofocus ? "<main class=feed-home>" : "<main>");
}

/* A playlist entry that cannot be played: YouTube's own title for it
   ("[Private video]"), dimmed, with no link, thumbnail or player. */
static bool lite_html_unplayable_row(YoutubeLiteHtml *html,
                                     const YoutubeLiteVideo *video)
{
    return lite_html_wrapped(html, "<div class=\"result-row unplayable\"><span class=info><span class=title>",
            video->title, "</span></span></div>");
}

/* A playlist row's accessible name, which the PSP hint bar shows on focus:
   "Play from here: <title>". The bar's label holds 63 bytes, so a longer
   title is cut on a character boundary and marked with "...", which the
   bar's font draws (it has no single-glyph ellipsis). */
static bool lite_html_queue_label(YoutubeLiteHtml *html, const char *title)
{
    enum { LABEL_BYTES = 63u, MARKER_BYTES = 3u };
    const char *action = tilefinch_ui_logical_text("Play from here");
    size_t used = strlen(action) + 2u;
    if (title[0] == '\0' || used + MARKER_BYTES + 8u > LABEL_BYTES)
        return lite_html_escape(html, action);
    size_t length = strlen(title);
    bool cut = length > LABEL_BYTES - used;
    if (cut) {
        length = tilefinch_utf8_complete_prefix(title, LABEL_BYTES - used - MARKER_BYTES);
        while (length > 0 && ((unsigned char) title[length - 1u] <= ' '
               || strchr(".,;:", title[length - 1u]) != NULL)) length--;
    }
    return lite_html_escape(html, action) && lite_html_text(html, ": ")
        && lite_html_escape_bytes(html, title, length)
        && (!cut || lite_html_text(html, "..."));
}

static bool lite_html_video(YoutubeLiteHtml *html,
                            const YoutubeLiteVideo *video,
                            bool autofocus, const char *search_query,
                            size_t queue_index, bool stable_search_focus)
{
    char encoded_query[YOUTUBE_LITE_QUERY_LIMIT * 3u] = {0};
    bool retain_query = search_query != NULL && search_query[0] != '\0';
    if (retain_query
        && !lite_url_encode(
            search_query, encoded_query, sizeof(encoded_query))) {
        return false;
    }
    if (!lite_html_format(
            html, "<div class=result-row><a class=card%s%s href=\""
                  "https://www.youtube.com/watch?v=%s",
            autofocus ? " autofocus" : "",
            /* A scheduled broadcast has nothing to play yet: the card
               opens its page rather than the player. */
            video->broadcast == YOUTUBE_LITE_BROADCAST_UPCOMING
                ? "" : " data-tilefinch-provider-media", video->id)
        || (video->resume_seconds != 0u
            && !lite_html_format(html, "&amp;t=%u", video->resume_seconds))
        || (queue_index != SIZE_MAX
            && (!lite_html_format(html, "&amp;tilefinch_queue=%zu\" aria-label=\"", queue_index)
                || !lite_html_queue_label(html, video->title)))
        || !lite_html_text(html, "\"")
        || (queue_index == SIZE_MAX && video->broadcast != YOUTUBE_LITE_BROADCAST_UPCOMING
            && !lite_html_ui_markup(html, " aria-label=\"{{Play}}\""))
        || (stable_search_focus && !lite_html_format(html, " id=yt-result-card-%s", video->id))
        || !lite_html_text(html, ">")
        || !lite_html_format(
            html, "<span class=thumb-wrap><img class=thumb "
                  "src=\"https://i.ytimg.com/vi/%s/mqdefault.jpg\" "
                  "width=160 height=90 loading=lazy alt=\"\">",
            video->id)
        || (video->has_progress && !lite_html_ui_format(html,
            "<span class=watch-progress aria-label=\"%u {{percent watched}}\"><span class=watch-progress-fill style=\"width:%u%%\"></span></span>",
            video->progress_percent, video->progress_percent))
        || (video->duration[0] != '\0'
            && !lite_html_wrapped(html,
                    video->broadcast == YOUTUBE_LITE_BROADCAST_LIVE
                        ? "<span class=\"duration live\">"
                        : "<span class=duration>",
                    video->duration, "</span>"))
        || (video->duration[0] == '\0'
            && video->broadcast == YOUTUBE_LITE_BROADCAST_LIVE
            && !lite_html_ui_markup(
                html, "<span class=\"duration live\">{{LIVE}}</span>"))
        || !lite_html_wrapped(html, "</span><span class=info><span class=title>",
                video->title, "</span>")) return false;
    if (video->channel[0] != '\0') {
        /* A result is one semantic link. Nesting a channel anchor inside the
           card anchor is invalid HTML; parser repair split each result into
           several focus targets and made spatial navigation and scrolling do
           redundant work. */
        if (!lite_html_wrapped(html, "<span class=\"meta channel\">", video->channel, "</span>")) {
            return false;
        }
    }
    if (video->views[0] != '\0' || video->published[0] != '\0') {
        if (!lite_html_wrapped(html, "<span class=meta>", video->views,
                video->views[0] && video->published[0] ? " &middot; " : "")
            || !lite_html_escape(html, video->published)
            || !lite_html_text(html, "</span>")) return false;
    }
    if (video->snippet[0] != '\0'
        && (!lite_html_wrapped(html, "<span class=snippet>", video->snippet, "</span>"))) return false;
    if (!lite_html_text(
            html, "</span></a><a class=details href=\""
                  "https://www.youtube.com/watch?v=")
        || !lite_html_escape(html, video->id)
        || (video->resume_seconds != 0u
            && !lite_html_format(html, "&amp;t=%u", video->resume_seconds))
        || (retain_query
            && (!lite_html_text(html, "&amp;search_query=")
                || !lite_html_text(html, encoded_query)))
        || !lite_html_text(html, "\"")
        || (stable_search_focus && !lite_html_format(html, " id=yt-result-details-%s", video->id))
        || !lite_html_ui_markup(
            html, " aria-label=\"{{Open video details}}\"><span class=details-icon aria-hidden=true><span class=details-i-dot></span><span class=details-i-stem></span></span></a></div>")) {
        return false;
    }
    return true;
}

#include "youtube_library.inc"
#include "youtube_navigation.inc"
#include "youtube_related.inc"

static bool lite_html_multiline(YoutubeLiteHtml *html, const char *text)
{
    const char *at = text;
    const char *line = text;
    while (*at != '\0') {
        if (*at == '\r' || *at == '\n') {
            if (!lite_html_escape_bytes(
                    html, line, (size_t) (at - line)))
                return false;
            if (*at == '\r' && at[1] == '\n') at++;
            if (!lite_html_text(html, "<br>")) return false;
            line = at + 1;
        }
        at++;
    }
    if (at != line
        && !lite_html_escape_bytes(
            html, line, (size_t) (at - line))) return false;
    return true;
}

/* Only format the raw decimal fallback. Work on the digits in place:
   counts can exceed a PSP unsigned long. A language's first power of
   ten and stride give 3/6/9, 4/8 or 3/5/7 without floating point. */
static void lite_compact_views(char *views, unsigned language)
{
    static const struct {
        unsigned char first, stride;
        char decimal;
        const char *one, *suffix[4];
    } formats[] = {
        [TILEFINCH_UI_LANGUAGE_ENGLISH] = {3,3,'.'," view",
            {" views", "K views", "M views", "B views"}},
        [TILEFINCH_UI_LANGUAGE_SPANISH] = {3,3,','," vista",
            {" vistas", " mil vistas", " M de vistas", " mil M de vistas"}},
        [TILEFINCH_UI_LANGUAGE_FRENCH] = {3,3,','," vue",
            {" vues", " k vues", " M de vues", " Md de vues"}},
        [TILEFINCH_UI_LANGUAGE_GERMAN] = {3,3,','," Aufruf",
            {" Aufrufe", " Tsd. Aufrufe", " Mio. Aufrufe", " Mrd. Aufrufe"}},
        [TILEFINCH_UI_LANGUAGE_JAPANESE] = {4,4,'.',NULL,
            {"回視聴", "万回視聴", "億回視聴"}},
        [TILEFINCH_UI_LANGUAGE_RUSSIAN] = {3,3,',',NULL,
            {" просм.", " тыс. просм.", " млн просм.", " млрд просм."}},
        [TILEFINCH_UI_LANGUAGE_UKRAINIAN] = {3,3,',',NULL,
            {" перегл.", " тис. перегл.", " млн перегл.", " млрд перегл."}},
        [TILEFINCH_UI_LANGUAGE_CHINESE_SIMPLIFIED] = {4,4,'.',NULL,
            {"次观看", "万次观看", "亿次观看"}},
        [TILEFINCH_UI_LANGUAGE_KOREAN] = {4,4,'.',NULL,
            {"회", "만회", "억회"}},
        [TILEFINCH_UI_LANGUAGE_HINDI] = {3,2,'.',NULL,
            {" बार देखा गया", " हज़ार बार देखा गया", " लाख बार देखा गया", " करोड़ बार देखा गया"}},
        [TILEFINCH_UI_LANGUAGE_ARABIC] = {3,3,'.',NULL,
            {" مشاهدة", " ألف مشاهدة", " مليون مشاهدة", " مليار مشاهدة"}},
        [TILEFINCH_UI_LANGUAGE_PORTUGUESE] = {3,3,','," visualização",
            {" visualizações", " mil visualizações", " mi de visualizações", " bi de visualizações"}},
        [TILEFINCH_UI_LANGUAGE_BENGALI] = {3,2,'.',NULL,
            {" ভিউ", " হাজার ভিউ", " লাখ ভিউ", " কোটি ভিউ"}},
        [TILEFINCH_UI_LANGUAGE_ASSAMESE] = {3,2,'.',NULL,
            {" দৰ্শন", " হাজাৰ দৰ্শন", " লাখ দৰ্শন", " কোটি দৰ্শন"}},
        [TILEFINCH_UI_LANGUAGE_HEBREW] = {3,3,'.'," צפייה",
            {" צפיות", " אלף צפיות", " מיליון צפיות", " מיליארד צפיות"}},
        [LITE_ITALIAN] = {3,3,','," visualizzazione",
            {" visualizzazioni", " mila visualizzazioni", " Mln di visualizzazioni", " Mld di visualizzazioni"}},
        [LITE_DUTCH] = {3,3,','," weergave",
            {" weergaven", "K weergaven", " mln. weergaven", " mld. weergaven"}},
        [LITE_CHINESE_TRADITIONAL] = {4,4,'.',NULL,
            {"次觀看", "萬次觀看", "億次觀看"}}
    };
    _Static_assert(sizeof(formats) / sizeof(*formats) == LITE_LANGUAGE_COUNT,
                   "add a view count format for new metadata languages");
    size_t n = strlen(views);
    if (!n || n > 20 || strspn(views, "0123456789") != n) return;
    size_t unit = 0, end = n;
    for (size_t exponent = formats[language].first; unit < 3 && exponent < n
         && formats[language].suffix[unit + 1]; exponent += formats[language].stride) {
        end = n - exponent;
        unit++;
    }
    char fraction = views[end];
    if (unit && end == 1 && fraction != '0') {
        views[end++] = formats[language].decimal;
        views[end++] = fraction;
    }
    const char *suffix = n == 1 && views[0] == '1' && formats[language].one
        ? formats[language].one : formats[language].suffix[unit];
    snprintf(views + end, YOUTUBE_LITE_METADATA_LIMIT - end, "%s", suffix);
}

static void lite_watch_details(
    const YoutubeLiteSpan *details, YoutubeLiteWatch *watch, unsigned language)
{
    char channel[YOUTUBE_CHANNEL_ID_CAPACITY] = {0};
    if (lite_json_key_string(details, "channelId", channel, sizeof(channel))
        && lite_valid_account_id(channel, true))
        memcpy(watch->channel_id, channel, sizeof(channel));
    (void) lite_json_key_string_truncated(
        details, "title", watch->video.title, sizeof(watch->video.title));
    (void) lite_json_key_string_truncated(
        details, "author", watch->video.channel,
        sizeof(watch->video.channel));
    if (!watch->localized_views) {
        if (lite_json_key_string(
            details, "viewCount", watch->video.views,
            sizeof(watch->video.views)))
            lite_compact_views(watch->video.views, language);
    }
    (void) lite_json_key_string_truncated(
        details, "shortDescription", watch->description,
        sizeof(watch->description));
    char seconds[32] = {0};
    if (lite_json_key_string(
            details, "lengthSeconds", seconds, sizeof(seconds))) {
        unsigned long total = strtoul(seconds, NULL, 10);
        if (total <= 604800u) watch->duration_seconds = (unsigned) total;
        /* A live broadcast reports a length of 0: show none. */
        if (total != 0u)
            snprintf(watch->video.duration, sizeof(watch->video.duration),
                     "%lu:%02lu", total / 60u, total % 60u);
    }
}

static bool lite_watch_numeric_date(
    const char *source, char *output, size_t output_size)
{
    if (source == NULL || output == NULL || output_size == 0
        || strlen(source) < 10u
        || source[4] != '-' || source[7] != '-') return false;
    if (source[10] != '\0' && source[10] != 'T' && source[10] != 't')
        return false;
    unsigned parts[3] = {0};
    for (size_t i = 0, part = 0; i < 10u; i++) {
        if (i == 4u || i == 7u) {
            part++;
            continue;
        }
        unsigned digit = (unsigned)(source[i] - '0');
        if (digit > 9u) return false;
        parts[part] = parts[part] * 10u + digit;
    }
    unsigned year = parts[0], month = parts[1], day = parts[2];
    static const unsigned char days_per_month[] = {
        31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31
    };
    if (year == 0 || month == 0 || month > 12u) return false;
    unsigned maximum_day = days_per_month[month - 1u];
    if (month == 2u
        && (year % 400u == 0u
            || (year % 4u == 0u && year % 100u != 0u))) maximum_day = 29u;
    if (day == 0 || day > maximum_day) return false;
    return lite_format_date(year, month, day, output, output_size);
}

static void lite_watch_microformat(
    const YoutubeLiteSpan *microformat, YoutubeLiteWatch *watch)
{
    char machine_date[YOUTUBE_LITE_METADATA_LIMIT] = {0};
    (void) lite_json_key_string(
        microformat, "publishDate", machine_date, sizeof(machine_date));
    if (machine_date[0] == '\0')
        (void) lite_json_key_string(
            microformat, "uploadDate", machine_date, sizeof(machine_date));
    if (machine_date[0] != '\0' && watch->published[0] == '\0') {
        if (!lite_watch_numeric_date(
                machine_date, watch->published,
                sizeof(watch->published))) {
            snprintf(
                watch->published, sizeof(watch->published), "%s",
                machine_date);
        }
    }
    (void) lite_json_key_string_truncated(
        microformat, "category", watch->category,
        sizeof(watch->category));
}

static void lite_watch_description_header(
    const YoutubeLiteSpan *renderer, YoutubeLiteWatch *watch)
{
    char display[YOUTUBE_LITE_METADATA_LIMIT] = {0};
    if (lite_text_runs(
            renderer, "publishDate", display, sizeof(display))) {
        snprintf(
            watch->published, sizeof(watch->published), "%s", display);
    }
    display[0] = '\0';
    if (lite_text_runs(renderer, "views", display, sizeof(display))) {
        snprintf(
            watch->video.views, sizeof(watch->video.views), "%s", display);
        watch->localized_views = true;
    }
}

static bool lite_parse_comment_renderer(
    const YoutubeLiteSpan *renderer, YoutubeLiteComment *comment)
{
    YoutubeLiteComment parsed = {0};
    (void) lite_text_runs(
        renderer, "authorText", parsed.author,
        sizeof(parsed.author));
    (void) lite_text_runs(
        renderer, "contentText", parsed.text,
        sizeof(parsed.text));
    (void) lite_text_runs(
        renderer, "publishedTimeText", parsed.published,
        sizeof(parsed.published));
    (void) lite_text_runs(
        renderer, "voteCount", parsed.likes,
        sizeof(parsed.likes));
    if (parsed.text[0] == '\0') return false;
    *comment = parsed;
    return true;
}

static bool lite_next_continuation(
    const char *json, size_t length,
    char token[YOUTUBE_LITE_CONTINUATION_LIMIT])
{
    if (json == NULL || length == 0 || token == NULL) return false;
    YoutubeLiteSpan all = {json, json + length};
    const char *after = all.start;
    bool found = false;
    token[0] = '\0';
    while (after < all.end) {
        YoutubeLiteSpan item;
        if (!lite_json_key(
                &all, "continuationItemRenderer", after, &item))
            break;
        YoutubeLiteSpan command;
        YoutubeLiteSpan value;
        char candidate[YOUTUBE_LITE_CONTINUATION_LIMIT] = {0};
        if (lite_json_key(&item, "continuationCommand", NULL, &command)
            && lite_json_key(&command, "token", NULL, &value)
            && lite_json_string(
                value.start, value.end, candidate, sizeof(candidate))) {
            snprintf(token, YOUTUBE_LITE_CONTINUATION_LIMIT, "%s",
                     candidate);
            found = true;
        }
        after = item.end;
    }
    return found;
}

static bool lite_html_comment(YoutubeLiteHtml *html,
                              const YoutubeLiteComment *comment)
{
    if (!lite_html_text(html, "<article class=comment><div>")
        || (comment->author[0] != '\0'
            && (!lite_html_wrapped(html, "<span class=comment-author>", comment->author, "</span>")))
        || (comment->published[0] != '\0'
            && (!lite_html_wrapped(html, "<span class=comment-meta>", comment->published, "</span>")))
        || !lite_html_text(html, "</div><p class=comment-text>")
        || !lite_html_multiline(html, comment->text)
        || !lite_html_text(html, "</p>")) return false;
    if (comment->likes[0] != '\0'
        && (!lite_html_wrapped(html, "<div class=comment-likes>", comment->likes, " likes</div>"))) return false;
    return lite_html_text(html, "</article>");
}

static bool lite_comments_view_requested(const char *url)
{
    char view[32] = {0};
    return lite_query_value(url, "tilefinch_view", view, sizeof(view))
        && strcmp(view, "comments") == 0;
}

static bool lite_description_view_requested(const char *url)
{
    char view[32] = {0};
    return lite_query_value(url, "tilefinch_view", view, sizeof(view))
        && strcmp(view, "description") == 0;
}

static bool lite_compact_results_requested(const char *url)
{
    char layout[16] = {0};
    return lite_query_value(
               url, "tilefinch_layout", layout, sizeof(layout))
        && strcmp(layout, "compact") == 0;
}

/* Channel banners show unless the page is asked to leave them out. */
static bool lite_channel_banners_requested(const char *url)
{
    char value[8] = {0};
    return !lite_query_value(url, "tilefinch_banners", value, sizeof(value))
        || strcmp(value, "0") != 0;
}

static bool lite_topics_requested(const char *url)
{
    char value[8] = {0};
    return lite_query_value(url, "tilefinch_topics", value, sizeof(value))
        && strcmp(value, "1") == 0;
}

bool youtube_lite_navigation_requires_network(const char *url)
{
    /* Exactly the local entry-surface condition used by the loader below.
       Explicit discovery and authentication handoffs still perform I/O. */
    return youtube_lite_route(url) != YOUTUBE_LITE_ROUTE_HOME
        || lite_topics_requested(url) || youtube_lite_signin_handoff_url(url);
}

bool youtube_lite_signout_confirmation(const char *url)
{
    char value[4] = {0};
    return youtube_lite_route(url) == YOUTUBE_LITE_ROUTE_HOME
        && lite_query_value(url, "tilefinch_signout", value, sizeof(value))
        && strcmp(value, "1") == 0;
}

/* Home with nothing loaded yet. Signed in, a heading names the page while
   suggestions load; signed out, Home is the header and its search box
   (which holds the initial focus) and nothing else. */
static bool lite_html_home_hero(YoutubeLiteHtml *html, bool signed_in)
{
    return !signed_in || lite_html_ui_markup(html,
        "<section class=hero><h1>{{Watch YouTube on this device}}</h1></section>");
}

/* The step before Sign out, reached from the Account panel. Cancel holds
   the focus, so a stray X keeps the account; O goes back. Only this page's
   Sign out control is bound to the provider command. */
static bool lite_html_signout_confirm(YoutubeLiteHtml *html)
{
    return lite_html_ui_markup(html,
        "<section class=\"hero confirm\"><h1>{{Sign out of YouTube and your Google account on this PSP?}}</h1>"
        "<p class=hint>{{Signing in again needs your Google password.}}</p>"
        "<p class=confirm-actions><a id=yt-signout-cancel autofocus class=comments-link"
        " href=\"https://www.youtube.com/\">{{Cancel}}</a> "
        "<a id=yt-signout-action class=comments-link href=\"" YOUTUBE_LITE_FRAGMENT_SIGNOUT "\">"
        "{{Sign out}}</a></p></section>");
}

static bool lite_feed_requested(const char *url)
{
    char value[24] = {0};
    return lite_query_value(url, "tilefinch_feed", value, sizeof(value))
        && (strcmp(value, "recommended") == 0 || strcmp(value, "subscriptions") == 0);
}

/* On a feed page the link sits in the heading's corner; on Home, where a
   hero box fills that corner, it stays in flow under the status line. */
static bool lite_html_feed_refresh(YoutubeLiteHtml *html, bool corner)
{
    return lite_html_ui_markup(html, corner
        ? "<a id=yt-feed-refresh class=\"feed-refresh corner\" href=\"" YOUTUBE_LITE_FRAGMENT_REFRESH "\">{{Refresh suggestions}}</a>"
        : "<a id=yt-feed-refresh class=feed-refresh href=\"" YOUTUBE_LITE_FRAGMENT_REFRESH "\">{{Refresh suggestions}}</a>");
}

static bool lite_html_feed_notice(YoutubeLiteHtml *html, bool defer_refresh,
                                  bool signed_in)
{
    /* Public explore topics may still load while signed out, but they are
       not a personalized feed. Do not advertise account suggestions there. */
    if (!signed_in) return true;
    /* One fixed-size native status line: idle updates repaint this line only,
       never relayout or replace the result nodes beneath a selection. */
    return lite_html_ui_markup(html,
        "<p id=yt-feed-status class=feed-status>{{Suggestions will load in the background.}}</p>")
        && (defer_refresh || lite_html_feed_refresh(html, false));
}

/* These are provider-supplied navigation categories, not fabricated trends.
   Only destinations handled by the lightweight provider are admitted. */
static bool lite_next_topic(YoutubeLiteSpan scope, YoutubeLiteSpan *renderer,
                            YoutubeLiteTopic *topic)
{
    YoutubeLiteSpan navigation = {0}, chip = {0};
    bool have_navigation = lite_json_key(
        &scope, "navigationItemViewModel", NULL, &navigation);
    bool have_chip = lite_json_key(
        &scope, "chipCloudChipRenderer", NULL, &chip);
    if (!have_navigation && !have_chip) return false;
    bool is_navigation = have_navigation
        && (!have_chip || navigation.start < chip.start);
    *renderer = is_navigation ? navigation : chip;
    *topic = (YoutubeLiteTopic) {0};
    char destination[256] = {0};
    YoutubeLiteSpan text = {0};
    bool titled = is_navigation
        ? lite_json_member(renderer, "text", &text)
            && lite_member_string(&text, "content", topic->title,
                                  sizeof(topic->title), true)
        : lite_text_runs(renderer, "text", topic->title,
                         sizeof(topic->title));
    if (!titled || topic->title[0] == '\0'
        || !lite_json_key_string(renderer, "url", destination,
                                 sizeof(destination))) return true;
    char resolved[256];
    if (!tilefinch_url_resolve("https://www.youtube.com/", destination,
                              resolved, sizeof(resolved))) return true;
    YoutubeLiteRoute route = youtube_lite_route(resolved);
    if ((route != YOUTUBE_LITE_ROUTE_SEARCH
         && route != YOUTUBE_LITE_ROUTE_CHANNEL)
        || strlen(resolved) >= sizeof(topic->url)) return true;
    snprintf(topic->url, sizeof(topic->url), "%s", resolved);
    return true;
}

static void lite_topic_append(YoutubeLiteTopic topics[YOUTUBE_LITE_MAXIMUM_TOPICS],
                              size_t *count, const YoutubeLiteTopic *topic)
{
    if (topic->url[0] == '\0' || *count >= YOUTUBE_LITE_MAXIMUM_TOPICS) return;
    for (size_t at = 0; at < *count; at++)
        if (strcmp(topics[at].url, topic->url) == 0) return;
    topics[(*count)++] = *topic;
}

static bool lite_html_topics(YoutubeLiteHtml *html,
                             const YoutubeLiteTopic *topics, size_t count)
{
    if (count == 0) return lite_html_ui_markup(html,
        "<p class=hint>{{Explore topics are unavailable. Search above to find videos.}}</p>");
    if (!lite_html_ui_markup(html, "<h2>{{Explore YouTube}}</h2><section>")) return false;
    for (size_t at = 0; at < count; at++) {
        if (!lite_html_wrapped(html, "<p><a class=more href=\"", topics[at].url, "\">")
            || !lite_html_escape(html, topics[at].title)
            || !lite_html_text(html, "</a></p>")) return false;
    }
    return lite_html_text(html, "</section>");
}

static bool lite_html_search_intro(YoutubeLiteHtml *html, size_t result_count)
{
    return result_count != 0 || lite_html_ui_markup(
        html, "<p class=empty>{{No videos found. Try another search.}}</p>");
}

static bool lite_search_continuation_base(
    const char *url, const char *query, char *base, size_t base_size)
{
    char encoded_query[YOUTUBE_LITE_QUERY_LIMIT * 3u] = {0};
    char suffix[96];
    if (!lite_url_encode(query, encoded_query, sizeof(encoded_query))
        || !lite_filter_suffix(url, suffix))
        return false;
    int written = snprintf(
        base, base_size,
        "https://www.youtube.com/results?search_query=%s%s"
        "&tilefinch_token=",
        encoded_query, suffix);
    return written >= 0 && (size_t) written < base_size;
}

static bool lite_html_description_summary(YoutubeLiteHtml *html,
                                          const char *description)
{
    size_t length = strlen(description);
    if (length <= YOUTUBE_LITE_DESCRIPTION_SUMMARY_LIMIT)
        return lite_html_multiline(html, description);
    length = YOUTUBE_LITE_DESCRIPTION_SUMMARY_LIMIT;
    while (length != 0
           && ((unsigned char) description[length] & 0xc0u) == 0x80u)
        length--;
    char summary[YOUTUBE_LITE_DESCRIPTION_SUMMARY_LIMIT + 1];
    memcpy(summary, description, length);
    summary[length] = '\0';
    return lite_html_multiline(html, summary)
        && lite_html_text(html, "&hellip;");
}

static bool lite_html_watch_intro(
    YoutubeLiteHtml *html, const YoutubeLiteWatch *watch,
    bool autofocus, unsigned resume_seconds, bool signed_in)
{
    bool ok = lite_html_format(
        html, "<section class=watch-hero><a class=watch-target%s "
              "data-tilefinch-provider-media data-tilefinch-youtube-watch-play "
              "href=\"https://www.youtube.com/watch?v=%s",
        autofocus ? " autofocus" : "", watch->video.id)
        && (resume_seconds == 0u || lite_html_format(html, "&amp;t=%u", resume_seconds))
        && lite_html_ui_format(html,
              "\" aria-label=\"{{Play video}}\"><span class=play-icon aria-hidden=true></span><span class=play-glyph aria-hidden=true>&#9658;</span><img class=watch src=\"https://i.ytimg.com/vi/%s/hqdefault.jpg\" loading=lazy alt=\"\">",
              watch->video.id)
        && (!watch->video.duration[0] || lite_html_format(html,
            "<span class=duration>%s</span>", watch->video.duration))
        && lite_html_wrapped(html, "</a><div class=watch-copy><h1>",
                watch->video.title, "</h1>")
        && lite_html_watch_owner(html, watch)
        && lite_html_text(html, "<p class=watch-meta>")
        && lite_html_escape(html, watch->video.views);
    if (ok && watch->published[0] != '\0')
        ok = lite_html_text(html, watch->video.views[0] ? " &middot; " : "")
            && lite_html_escape(html, watch->published);
    if (ok && watch->category[0])
        ok = ((!watch->video.views[0] && !watch->published[0]) || lite_html_text(html, "<br>"))
            && lite_html_escape(html, watch->category);
    ok = ok && lite_html_text(html, "</p></div></section><section id=yt-watch-actions class=watch-actions>"
        "<div class=watch-action-row>");
    if (ok && signed_in) {
        ok = (watch->channel_id[0] == '\0'
                || lite_html_account_action(html, YOUTUBE_LITE_ACTION_SUBSCRIBE,
                    watch->channel_id, "", "Subscribe", "yt-subscribe-action", "bell"))
            && lite_html_text(html, "<a id=yt-like-action class=\"comments-link icon-action\" href=\"" YOUTUBE_LITE_FRAGMENT_LIKE "\" ")
            && lite_html_action_content(html, "Like", "like") && lite_html_text(html, "</a>")
            && lite_html_account_action(html, YOUTUBE_LITE_ACTION_PLAYLIST_ADD,
                "WL", watch->video.id, "Watch Later", "yt-watch-later-add", "clock")
            && lite_html_format(html,
                "<a id=yt-playlist-save class=\"comments-link icon-action\" href=\"https://www.youtube.com/feed/playlists?tilefinch_save=%s\" ", watch->video.id)
            && lite_html_action_content(html, "Save to playlist", "playlist") && lite_html_text(html, "</a>");
    }
    /* Signed out, the account actions are absent; the header's Sign in is
       the one way to them. */
    ok = ok && lite_html_format(html,
        "<a id=yt-offline-save class=\"comments-link icon-action\" href=\"https://tilefinch.local/offline/youtube?id=%s\" ", watch->video.id)
        && lite_html_action_content(html, "Save video offline", "download") && lite_html_text(html, "</a>");
    if (ok && (signed_in || lite_watch_channel_link(watch)[0])) {
        /* The response does not always expose current membership/rating.
           Keep explicit removal available without presenting contradictory
           primary actions or guessing a user's account state. */
        ok = lite_html_ui_markup(html,
            "<details id=yt-watch-account class=watch-account-menu><summary data-yt-popup=1 class=icon-action ")
            && lite_html_action_content(html, "Select an action.", "more")
            && lite_html_text(html, "</summary><div class=watch-account-panel>")
            && lite_html_watch_channel(html, watch);
        if (ok && signed_in)
            ok = (watch->channel_id[0] == '\0'
                || lite_html_account_action(html, YOUTUBE_LITE_ACTION_UNSUBSCRIBE,
                    watch->channel_id, "", "Unsubscribe", "yt-unsubscribe-action", NULL))
            && lite_html_ui_markup(html, "<a id=yt-unlike-action class=comments-link href=\"" YOUTUBE_LITE_FRAGMENT_UNLIKE "\">{{Unlike}}</a> ")
            && lite_html_account_action(html, YOUTUBE_LITE_ACTION_PLAYLIST_REMOVE,
                "WL", watch->video.id, "Remove from Watch Later", "yt-watch-later-remove", NULL);
        ok = ok && lite_html_text(html, "</div></details>");
    }
    return ok && lite_html_text(html, "</div>")
        && (!signed_in || lite_html_text(html, "<p id=yt-like-status class=watch-status>&nbsp;</p><p id=yt-library-status class=watch-status>&nbsp;</p>"))
        && lite_html_text(html, "</section>")
        && lite_html_chapters(html, watch);
}

static void lite_resume_suffix(const char *url, char suffix[32])
{
    uint64_t seconds = youtube_watch_url_start_time_us(url) / UINT64_C(1000000);
    suffix[0] = '\0';
    if (seconds != 0)
        snprintf(suffix, 32, "&amp;t=%u", (unsigned) seconds);
}

static bool lite_build_library_sync(Budget *budget, const char *url,
    const char *source, size_t length, const char *decoded, size_t decoded_length,
    bool signed_in, bool channel_switching, YoutubeLiteDocument *document);
static bool lite_build_work_sync(Budget *budget, const char *url,
    const char *source, size_t source_length, const char *supplemental,
    size_t supplemental_length, const char *decoded, size_t decoded_length,
    bool signed_in, bool channel_switching, YoutubeLiteDocument *document,
    char *error, size_t error_size);

static bool lite_build_document_with_comments_decoded(
    Budget *budget, const char *url, const char *source,
    size_t source_length, const char *comments_source,
    size_t comments_length, YoutubeLiteDocument *document,
    char *error, size_t error_size,
    const char *prepared_decoded, size_t prepared_decoded_length,
    bool signed_in, bool channel_switching)
{
    if (error != NULL && error_size != 0) error[0] = '\0';
    char canonical[TILEFINCH_URL_SERIALIZED_LIMIT];
    url = lite_canonical_url(url, canonical, sizeof(canonical));
    YoutubeLiteRoute route =
        url == NULL ? YOUTUBE_LITE_ROUTE_NONE : youtube_lite_route(url);
    bool direct_search_continuation =
        route != YOUTUBE_LITE_ROUTE_WATCH && route != YOUTUBE_LITE_ROUTE_HOME
        && comments_source != NULL && comments_length != 0;
    if (budget == NULL || url == NULL || document == NULL
        || (source_length != 0 && source == NULL)
        || (route != YOUTUBE_LITE_ROUTE_HOME && route != YOUTUBE_LITE_ROUTE_HISTORY
            && !direct_search_continuation && (source == NULL || source_length == 0))
        || source_length > YOUTUBE_LITE_MAXIMUM_SOURCE_BYTES
        || comments_length > LITE_SUPPLEMENTAL_LIMIT(route)
        || (comments_length != 0 && comments_source == NULL)) {
        youtube_error(error, error_size, "invalid bounded YouTube page data");
        return false;
    }
    if (route == YOUTUBE_LITE_ROUTE_NONE) {
        youtube_error(error, error_size, "unsupported YouTube lite route");
        return false;
    }
    *document = (YoutubeLiteDocument) {.budget = budget, .route = route};
    if (route == YOUTUBE_LITE_ROUTE_PLAYLISTS || route == YOUTUBE_LITE_ROUTE_PLAYLIST
        || route == YOUTUBE_LITE_ROUTE_CHANNEL)
        return lite_build_library_sync(budget, url, source, source_length,
            direct_search_continuation ? comments_source : prepared_decoded,
            direct_search_continuation ? comments_length : prepared_decoded_length,
            signed_in, channel_switching, document);
    /* Watch, history and search pages have only the cooperative builder,
       the one browser loads use (search slices a response's entries into
       pages; review 1109 pass 2, YT-03). */
    if (route == YOUTUBE_LITE_ROUTE_WATCH || route == YOUTUBE_LITE_ROUTE_HISTORY
        || route == YOUTUBE_LITE_ROUTE_SEARCH)
        return lite_build_work_sync(budget, url, source, source_length,
            comments_source, comments_length, prepared_decoded,
            prepared_decoded_length, signed_in, channel_switching, document, error, error_size);
    /* The only payload this local shell consumes is Home's optional
       topics. The account picker is session-bound and its rows are built
       separately by lite_channels_document, never by parsing videos. */
    size_t display_count = 0, decoded_length = 0;
    const char *decoded = NULL;
    bool topics_requested = route == YOUTUBE_LITE_ROUTE_HOME && lite_topics_requested(url);
    if (topics_requested) {
        decoded_length = prepared_decoded_length;
        decoded = prepared_decoded ? prepared_decoded :
            lite_initial_data(budget, source, source_length, &decoded_length);
    }
    char query[YOUTUBE_LITE_QUERY_LIMIT] = {0};
    lite_search_query(url, query);
    bool compact_results = lite_compact_results_requested(url);
    /* Search, including continuations, returned through the cooperative
       builder above. Do not duplicate its filters and paging controls. */
    YoutubeLiteHtml html = {.budget = budget, .channel_switching = channel_switching};
    bool confirm = signed_in && youtube_lite_signout_confirmation(url);
    bool ok = lite_html_header(
        &html, query, "YouTube", route == YOUTUBE_LITE_ROUTE_HOME && !confirm,
        compact_results, signed_in, LITE_PAGE_PLAIN, NULL);
    if (ok && confirm) {
        ok = lite_html_signout_confirm(&html);
    } else if (ok && route == YOUTUBE_LITE_ROUTE_HOME) {
        YoutubeLiteTopic topics[YOUTUBE_LITE_MAXIMUM_TOPICS] = {0};
        size_t count = 0;
        if (topics_requested) {
            YoutubeLiteSpan scope = {
                decoded, decoded == NULL ? NULL : decoded + decoded_length
            };
            YoutubeLiteSpan renderer;
            YoutubeLiteTopic topic;
            for (size_t walked = 0; decoded != NULL && walked < 256u
                 && count < YOUTUBE_LITE_MAXIMUM_TOPICS
                 && lite_next_topic(scope, &renderer, &topic); walked++) {
                lite_topic_append(topics, &count, &topic);
                scope.start = renderer.end;
            }
            display_count = count;
        }
        ok = (count != 0 || lite_html_home_hero(&html, signed_in))
            && lite_html_feed_notice(&html, false, signed_in
                || strcmp(url, "https://www.youtube.com/?tilefinch_signin=1") == 0)
            && (!topics_requested || lite_html_topics(&html, topics, count));
    }
    ok = ok && lite_html_text(&html, "</main></body></html>");
    if (decoded != prepared_decoded) budget_free(budget, (void *) decoded);
    if (!ok || html.failed || html.data == NULL) {
        budget_free(budget, html.data);
        youtube_error(error, error_size,
                   "YouTube lite HTML exceeded its memory bound");
        return false;
    }
    document->html = html.data;
    document->html_length = html.length;
    document->source_bytes = source_length + comments_length;
    document->result_count = display_count;
    return true;
}

bool youtube_lite_build_document_with_comments(
    Budget *budget, const char *url, const char *source,
    size_t source_length, const char *comments_source,
    size_t comments_length, YoutubeLiteDocument *document,
    char *error, size_t error_size)
{
    return lite_build_document_with_comments_decoded(
        budget, url, source, source_length, comments_source,
        comments_length, document, error, error_size, NULL, 0, false, false);
}

bool youtube_lite_home_rebuild_header(Budget *budget, bool signed_in, bool compact,
    bool channel_switching,
    const char *body_markup, size_t body_length, YoutubeLiteDocument *document)
{
    if (body_markup == NULL || body_length > YOUTUBE_LITE_MAXIMUM_HTML_BYTES
        || memchr(body_markup, '\0', body_length + 1u) != body_markup + body_length)
        return false;
    const char *main = strstr(body_markup, "<main");
    const char *end = main == NULL ? NULL : strstr(main, "</main>");
    if (main == NULL || end == NULL) return false;
    if (!lite_build_document_with_comments_decoded(budget,
        compact ? "https://www.youtube.com/?tilefinch_signin=1&tilefinch_layout=compact"
            : "https://www.youtube.com/?tilefinch_signin=1", NULL, 0, NULL, 0,
        document, NULL, 0, NULL, 0, signed_in, channel_switching)) return false;
    char *target = strstr(document->html, "<main");
    if (target == NULL) { youtube_lite_document_destroy(document); return false; }
    size_t prefix = (size_t) (target - document->html);
    size_t length = (size_t) (end + 7 - main);
    static const char tail[] = "</body></html>";
    if (prefix > YOUTUBE_LITE_MAXIMUM_HTML_BYTES - sizeof(tail)
        || length > YOUTUBE_LITE_MAXIMUM_HTML_BYTES - prefix - sizeof(tail)) {
        youtube_lite_document_destroy(document); return false;
    }
    char *html = budget_malloc_category(budget, BUDGET_CATEGORY_RESOURCE, prefix + length + sizeof(tail));
    if (html == NULL) { youtube_lite_document_destroy(document); return false; }
    memcpy(html, document->html, prefix);
    memcpy(html + prefix, main, length);
    memcpy(html + prefix + length, tail, sizeof(tail));
    budget_free(budget, document->html);
    document->html = html;
    document->html_length = prefix + length + sizeof(tail) - 1;
    return true;
}

bool youtube_lite_build_document(
    Budget *budget, const char *url, const char *source,
    size_t source_length, YoutubeLiteDocument *document,
    char *error, size_t error_size)
{
    return youtube_lite_build_document_with_comments(
        budget, url, source, source_length, NULL, 0,
        document, error, error_size);
}

/*
 * Browser-driven builds use a separate cooperative path.  Input discovery is
 * capped to a 16 KiB advance with at most one 32 KiB renderer object per
 * pump.  Renderer/object caps are deliberately much larger than every field
 * we retain, but prevent an attacker-controlled JSON object from becoming an
 * uninterruptible multi-megabyte scan.
 */
#define YOUTUBE_LITE_BUILD_SCAN_BYTES (16u * 1024u)
#define YOUTUBE_LITE_BUILD_OBJECT_BYTES (32u * 1024u)

typedef enum {
    YOUTUBE_LITE_BUILD_VIDEOS = 0,
    YOUTUBE_LITE_BUILD_LIBRARY_METADATA,
    YOUTUBE_LITE_BUILD_WATCH_MARKER,
    YOUTUBE_LITE_BUILD_WATCH_DETAILS,
    YOUTUBE_LITE_BUILD_WATCH_MICROFORMAT,
    YOUTUBE_LITE_BUILD_WATCH_CHAPTERS,
    YOUTUBE_LITE_BUILD_COMMENTS,
    YOUTUBE_LITE_BUILD_EMIT_HEADER,
    YOUTUBE_LITE_BUILD_EMIT_INTRO,
    YOUTUBE_LITE_BUILD_EMIT_RECENT,
    YOUTUBE_LITE_BUILD_EMIT_DESCRIPTION,
    YOUTUBE_LITE_BUILD_EMIT_COMMENTS_HEADER,
    YOUTUBE_LITE_BUILD_EMIT_COMMENTS,
    YOUTUBE_LITE_BUILD_EMIT_COMMENTS_END,
    YOUTUBE_LITE_BUILD_EMIT_UP_NEXT,
    YOUTUBE_LITE_BUILD_EMIT_VIDEOS,
    YOUTUBE_LITE_BUILD_EMIT_CONTINUATION,
    YOUTUBE_LITE_BUILD_EMIT_FOOTER,
    YOUTUBE_LITE_BUILD_DONE,
    YOUTUBE_LITE_BUILD_FAILED
} YoutubeLiteBuildPhase;

typedef struct {
    Budget *budget;
    const char *url;
    const char *source;
    size_t source_length;
    size_t source_bytes;
    const char *decoded;
    size_t decoded_length;
    const char *supplemental;
    size_t supplemental_length;
    YoutubeLiteRoute route;
    YoutubeLiteBuildPhase phase;
    size_t scan_offset;
    /* Bytes scan_offset has moved forward, over every phase. */
    size_t walked_bytes;
    size_t metadata_start;
    size_t emit_index;
    YoutubeLiteVideo videos[YOUTUBE_LITE_MAXIMUM_RESULTS];
    size_t video_count;
    YoutubeLiteTopic topics[YOUTUBE_LITE_MAXIMUM_TOPICS];
    size_t topic_count;
    union {
        YoutubeLiteWatch watch;
        YoutubeLiteChannel channel;
    };
    YoutubeLiteComment comments[YOUTUBE_LITE_MAXIMUM_COMMENTS];
    size_t comment_count;
    bool comments_count_found;
    bool comments_requested;
    bool description_requested;
    bool compact_results;
    bool channel_banners;
    bool personalized_feed;
    bool signed_in;
    bool recent_video;
    bool watch_details_found;
    uint8_t language;
    bool watch_microformat_found;
    bool watch_description_header_found;
    char query[YOUTUBE_LITE_QUERY_LIMIT];
    char comments_count[YOUTUBE_LITE_METADATA_LIMIT];
    char next_continuation[YOUTUBE_LITE_CONTINUATION_LIMIT];
    char playlist_id[YOUTUBE_ACCOUNT_ID_CAPACITY];
    char save_video[YOUTUBE_VIDEO_ID_CAPACITY];
    char channel_id[YOUTUBE_CHANNEL_ID_CAPACITY];
    bool playlist_editable;
    size_t playlist_offset, playlist_base, playlist_seen, playlist_playable;
    size_t playlist_row_offset, playlist_rows, playlist_next_row;
    bool playlist_row_cursor;
    bool playlist_more;
    /* Search, Your playlists and History show one slice of a response's
       entries: tilefinch_row names the first row, and list_more says the
       response holds rows past this slice, so "Load more" continues inside
       the same response before it takes YouTube's continuation token. */
    size_t list_row_offset, list_rows, list_next_row;
    bool list_more;
    unsigned library_depth;
    unsigned library_owner_depth;
    bool library_string, library_escape, library_matches, library_editable;
    YoutubeLiteHtml html;
} YoutubeLiteBuildWork;

typedef char YoutubeLiteBuildWorkMustRemainSmall[
    sizeof(YoutubeLiteBuildWork) <= 32u * 1024u ? 1 : -1];

static YoutubeLiteSpan lite_build_window(
    const char *data, size_t length, size_t offset)
{
    if (offset > length) offset = length;
    size_t remaining = length - offset;
    size_t window = YOUTUBE_LITE_BUILD_SCAN_BYTES
                  + YOUTUBE_LITE_BUILD_OBJECT_BYTES;
    if (window > remaining) window = remaining;
    return (YoutubeLiteSpan) {
        data + offset, data + offset + window
    };
}

/* Every move of the build's scan cursor goes through here, so that
   walked_bytes counts each forward step, however many happen in a pump. */
static void lite_build_seek(YoutubeLiteBuildWork *work, size_t offset)
{
    if (offset > work->scan_offset)
        work->walked_bytes += offset - work->scan_offset;
    work->scan_offset = offset;
}

static void lite_build_work_fail(YoutubeLiteBuildWork *work)
{
    if (work != NULL) work->phase = YOUTUBE_LITE_BUILD_FAILED;
}

static void lite_build_begin_emission(YoutubeLiteBuildWork *work)
{
    if (work->route == YOUTUBE_LITE_ROUTE_WATCH) {
        if (work->watch.video.id[0] == '\0')
            (void) youtube_watch_url_video_id(
                work->url, work->watch.video.id);
        if (work->watch.video.title[0] == '\0')
            snprintf(
                work->watch.video.title,
                sizeof(work->watch.video.title), "YouTube video");
    }
    lite_build_seek(work, 0);
    work->phase = YOUTUBE_LITE_BUILD_EMIT_HEADER;
}

static void lite_build_after_videos(YoutubeLiteBuildWork *work)
{
    lite_build_seek(work, 0);
    if (work->route == YOUTUBE_LITE_ROUTE_CHANNEL || work->route == YOUTUBE_LITE_ROUTE_PLAYLIST) {
        work->phase = YOUTUBE_LITE_BUILD_LIBRARY_METADATA;
    } else if (work->route == YOUTUBE_LITE_ROUTE_WATCH) {
        work->phase = YOUTUBE_LITE_BUILD_WATCH_MARKER;
    } else if (work->comments_requested
               && work->supplemental != NULL
               && work->supplemental_length != 0) {
        work->phase = YOUTUBE_LITE_BUILD_COMMENTS;
    } else {
        lite_build_begin_emission(work);
    }
}

#include "youtube_channel.inc"

/* A playlist's contents can exceed the object window. Walk its immediate
   metadata in slices instead of requiring the entire list to fit a span. */
static void lite_build_library_metadata_pump(YoutubeLiteBuildWork *work)
{
    if (work->route == YOUTUBE_LITE_ROUTE_CHANNEL) {
        lite_build_channel_header_pump(work); return;
    }
    YoutubeLiteSpan window = lite_build_window(work->decoded, work->decoded_length, work->scan_offset);
    size_t stop = work->decoded_length - work->scan_offset;
    if (stop > YOUTUBE_LITE_BUILD_SCAN_BYTES) stop = YOUTUBE_LITE_BUILD_SCAN_BYTES;
    stop += work->scan_offset;
    for (size_t at = work->scan_offset; at < stop; at++) {
        char byte = work->decoded[at];
        if (work->library_string) {
            if (work->library_escape) work->library_escape = false;
            else if (byte == '\\') work->library_escape = true;
            else if (byte == '"') work->library_string = false;
            continue;
        }
        if (byte == '"') {
            static const char metadata[] = "\"playlistMetadataRenderer\"";
            static const char owner[] = "\"playlistVideoListRenderer\"";
            /* The watch title buffer is otherwise unused on playlist routes.
               Discover the name in the existing sliced metadata walk. */
            if (work->watch.video.title[0] == '\0'
                && sizeof(metadata) - 1u <= work->decoded_length - at
                && memcmp(work->decoded + at, metadata, sizeof(metadata) - 1u) == 0) {
                YoutubeLiteSpan suffix = {work->decoded + at, window.end}, value;
                if (lite_json_key(&suffix, "playlistMetadataRenderer", NULL, &value))
                    (void) lite_member_string(&value, "title", work->watch.video.title,
                        sizeof(work->watch.video.title), true);
            } else if (sizeof(owner) - 1u <= work->decoded_length - at
                && memcmp(work->decoded + at, owner, sizeof(owner) - 1u) == 0) {
                const char *value = work->decoded + at + sizeof(owner) - 1u;
                const char *end = window.end;
                while (value < end && isspace((unsigned char) *value)) value++;
                if (value < end && *value++ == ':') {
                    while (value < end && isspace((unsigned char) *value)) value++;
                    if (value < end && *value == '{') {
                        work->library_owner_depth = work->library_depth + 1u;
                        work->library_matches = work->library_editable = false;
                    }
                }
            } else if (work->library_owner_depth != 0u
                && work->library_depth == work->library_owner_depth) {
                char id[YOUTUBE_ACCOUNT_ID_CAPACITY];
                if (lite_json_key_string_at(work->decoded, work->decoded_length, at + 1u,
                    "playlistId", id, sizeof(id)))
                    work->library_matches = strcmp(id, work->playlist_id) == 0;
                YoutubeLiteSpan suffix = {work->decoded + at, window.end}, value;
                if (window.end - suffix.start >= 12 && memcmp(suffix.start, "\"isEditable\"", 12) == 0
                    && lite_json_key(&suffix, "isEditable", NULL, &value))
                    work->library_editable = value.end - value.start == 4 && memcmp(value.start, "true", 4) == 0;
            }
            work->library_string = true;
        } else if (byte == '{' || byte == '[') {
            if (++work->library_depth > 48u) { lite_build_work_fail(work); return; }
        } else if (byte == '}' || byte == ']') {
            if (work->library_depth == work->library_owner_depth) {
                work->playlist_editable = work->library_matches && work->library_editable;
                work->library_owner_depth = 0u;
                if (work->playlist_editable && (work->watch.video.title[0]
                    || strcmp(work->playlist_id, "WL") == 0)) {
                    lite_build_begin_emission(work); return;
                }
            }
            if (work->library_depth != 0u) work->library_depth--;
        }
    }
    lite_build_seek(work, stop);
    if (stop == work->decoded_length) lite_build_begin_emission(work);
}

static void lite_build_after_chapters(YoutubeLiteBuildWork *work)
{
    lite_build_seek(work, 0);
    if (work->comments_requested
        && work->supplemental != NULL
        && work->supplemental_length != 0) {
        work->phase = YOUTUBE_LITE_BUILD_COMMENTS;
    } else {
        lite_build_begin_emission(work);
    }
}

static void lite_build_after_watch(YoutubeLiteBuildWork *work)
{
    lite_build_seek(work, 0);
    work->phase = YOUTUBE_LITE_BUILD_WATCH_CHAPTERS;
}

static void lite_build_chapters_pump(YoutubeLiteBuildWork *work)
{
    if (work->decoded == NULL || work->scan_offset >= work->decoded_length
        || work->watch.chapter_count >= YOUTUBE_LITE_MAXIMUM_CHAPTERS) {
        lite_build_after_chapters(work);
        return;
    }
    YoutubeLiteSpan scope = lite_build_window(work->decoded, work->decoded_length, work->scan_offset);
    const char *after = lite_chapter_next(&work->watch, &scope);
    if (after) lite_build_seek(work, (size_t) (after - work->decoded));
    else if (scope.end == work->decoded + work->decoded_length) lite_build_after_chapters(work);
    else lite_build_seek(work, work->scan_offset + YOUTUBE_LITE_BUILD_SCAN_BYTES);
}

static YoutubeLiteBuildWork *lite_build_work_create(
    Budget *budget, const char *url, const char *source,
    size_t source_length, size_t source_bytes, const char *supplemental,
    size_t supplemental_length, const char *decoded,
    size_t decoded_length, bool compact_results, bool parsed_watch,
    char *error, size_t error_size)
{
    YoutubeLiteRoute route =
        url == NULL ? YOUTUBE_LITE_ROUTE_NONE : youtube_lite_route(url);
    bool direct_search_continuation =
        route != YOUTUBE_LITE_ROUTE_WATCH && route != YOUTUBE_LITE_ROUTE_HOME
        && supplemental != NULL && supplemental_length != 0;
    bool raw_source_required = route == YOUTUBE_LITE_ROUTE_WATCH && !parsed_watch;
    if (budget == NULL || url == NULL || route == YOUTUBE_LITE_ROUTE_NONE
        || (raw_source_required && (source == NULL || source_length == 0))
        || source_length > YOUTUBE_LITE_MAXIMUM_SOURCE_BYTES
        || source_bytes > YOUTUBE_LITE_MAXIMUM_SOURCE_BYTES
        || supplemental_length > LITE_SUPPLEMENTAL_LIMIT(route)
        || (supplemental_length != 0 && supplemental == NULL)) {
        youtube_error(error, error_size, "invalid bounded YouTube build data");
        return NULL;
    }
    YoutubeLiteBuildWork *work = budget_calloc_category(
        budget, BUDGET_CATEGORY_RESOURCE, 1, sizeof(*work));
    if (work == NULL) {
        youtube_error(error, error_size,
                   "YouTube cooperative build exceeded its memory bound");
        return NULL;
    }
    work->budget = budget;
    work->url = url;
    work->source = source;
    work->source_length = source_length;
    work->source_bytes = source_bytes;
    work->supplemental = supplemental;
    work->supplemental_length = supplemental_length;
    work->route = route;
    work->language = tilefinch_ui_translation_bound_language();
    work->html.budget = budget;
    work->comments_requested = route == YOUTUBE_LITE_ROUTE_WATCH
        && lite_comments_view_requested(url);
    work->description_requested = (route == YOUTUBE_LITE_ROUTE_WATCH
        || route == YOUTUBE_LITE_ROUTE_CHANNEL) && lite_description_view_requested(url);
    work->compact_results = compact_results;
    work->channel_banners = lite_channel_banners_requested(url);
    work->personalized_feed = lite_feed_requested(url);
    if (route == YOUTUBE_LITE_ROUTE_PLAYLIST) {
        if (!lite_query_value(url, "list", work->playlist_id, sizeof(work->playlist_id))
            || !lite_valid_account_id(work->playlist_id, false)) {
            budget_free(budget, work); return NULL;
        }
        char number[16];
        if (lite_query_value(url, "tilefinch_offset", number, sizeof(number))) {
            char *end; unsigned long n = strtoul(number, &end, 10);
            if (!number[0] || *end || n > 65535u) { budget_free(budget, work); return NULL; }
            work->playlist_offset = n;
        }
        if (lite_query_value(url, "tilefinch_base", number, sizeof(number))) {
            char *end; unsigned long n = strtoul(number, &end, 10);
            if (!number[0] || *end || n > 65535u - work->playlist_offset) { budget_free(budget, work); return NULL; }
            work->playlist_base = n;
        }
        if (lite_query_value(url, "tilefinch_row", number, sizeof(number))) {
            char *end; unsigned long n = strtoul(number, &end, 10);
            if (!number[0] || *end || n > 65535u) { budget_free(budget, work); return NULL; }
            work->playlist_row_cursor = true;
            work->playlist_row_offset = n;
        }
    }
    if (route == YOUTUBE_LITE_ROUTE_SEARCH
        || route == YOUTUBE_LITE_ROUTE_PLAYLISTS
        || route == YOUTUBE_LITE_ROUTE_HISTORY) {
        char number[16];
        if (lite_query_value(url, "tilefinch_row", number, sizeof(number))) {
            char *end; unsigned long n = strtoul(number, &end, 10);
            if (!number[0] || *end || n > 65535u) { budget_free(budget, work); return NULL; }
            work->list_row_offset = n;
        }
    }
    if (lite_query_value(url, "tilefinch_save", work->save_video, sizeof(work->save_video))
        && !lite_valid_video_id(work->save_video)) work->save_video[0] = '\0';
    lite_search_query(url, work->query);
    if (route == YOUTUBE_LITE_ROUTE_WATCH)
        (void) youtube_watch_url_video_id(url, work->watch.video.id);
    if (direct_search_continuation) {
        work->decoded = supplemental;
        work->decoded_length = supplemental_length;
    } else {
        work->decoded = decoded;
        work->decoded_length = decoded_length;
    }
    if (route == YOUTUBE_LITE_ROUTE_CHANNEL) {
        size_t base;
        unsigned tab;
        (void) lite_channel_path(url, &base, &tab);
        work->channel.tab = (unsigned char) tab;
        work->channel.subscribed = -1;
    }
    if (work->decoded != NULL && work->decoded_length != 0
        && route != YOUTUBE_LITE_ROUTE_CHANNEL) {
        work->phase = YOUTUBE_LITE_BUILD_VIDEOS;
    } else {
        lite_build_after_videos(work);
    }
    return work;
}

static void lite_build_video_pump(YoutubeLiteBuildWork *work)
{
    if (work->route == YOUTUBE_LITE_ROUTE_PLAYLISTS) {
        if (work->scan_offset >= work->decoded_length) {
            lite_build_after_videos(work); return;
        }
        YoutubeLiteSpan scope = lite_build_window(work->decoded,
            work->decoded_length, work->scan_offset), renderer;
        YoutubeLiteVideo record;
        if (lite_parse_playlist_card(&scope, &renderer, &record)) {
            /* Every card that names a playlist is a row, so each slice of
               the same response numbers its rows alike. */
            size_t row = record.playlist_id[0] != '\0'
                ? work->list_rows++ : SIZE_MAX;
            if (row != SIZE_MAX && row >= work->list_row_offset
                && work->video_count >= YOUTUBE_LITE_MAXIMUM_RESULTS) {
                work->list_more = true;
                work->list_next_row = row;
                lite_build_after_videos(work);
                return;
            }
            bool duplicate = false;
            for (size_t i = 0; i < work->video_count; i++)
                duplicate |= strcmp(work->videos[i].playlist_id, record.playlist_id) == 0;
            if (row != SIZE_MAX && row >= work->list_row_offset && !duplicate)
                work->videos[work->video_count++] = record;
            lite_build_seek(work, (size_t) (renderer.end - work->decoded));
        } else {
            (void) lite_next_continuation(scope.start, (size_t) (scope.end - scope.start),
                                        work->next_continuation);
            if (scope.end == work->decoded + work->decoded_length)
                lite_build_after_videos(work);
            else lite_build_seek(work, work->scan_offset + YOUTUBE_LITE_BUILD_SCAN_BYTES);
        }
        return;
    }
    if (work->route == YOUTUBE_LITE_ROUTE_HOME && !work->personalized_feed) {
        if (work->scan_offset >= work->decoded_length
            || work->topic_count >= YOUTUBE_LITE_MAXIMUM_TOPICS) {
            lite_build_after_videos(work);
            return;
        }
        YoutubeLiteSpan scope = lite_build_window(
            work->decoded, work->decoded_length, work->scan_offset);
        YoutubeLiteSpan renderer;
        YoutubeLiteTopic topic;
        if (lite_next_topic(scope, &renderer, &topic)) {
            lite_topic_append(work->topics, &work->topic_count, &topic);
            lite_build_seek(work, (size_t) (renderer.end - work->decoded));
        } else if (scope.end == work->decoded + work->decoded_length) {
            lite_build_after_videos(work);
        } else {
            lite_build_seek(work, work->scan_offset + YOUTUBE_LITE_BUILD_SCAN_BYTES);
        }
        return;
    }
    if (work->scan_offset >= work->decoded_length
        || (work->video_count >= YOUTUBE_LITE_MAXIMUM_RESULTS
            && work->route != YOUTUBE_LITE_ROUTE_SEARCH
            && work->route != YOUTUBE_LITE_ROUTE_CHANNEL
            && work->route != YOUTUBE_LITE_ROUTE_PLAYLIST
            && work->route != YOUTUBE_LITE_ROUTE_HISTORY)) {
        lite_build_after_videos(work);
        return;
    }
    if (work->video_count >= YOUTUBE_LITE_MAXIMUM_RESULTS
        && work->route == YOUTUBE_LITE_ROUTE_CHANNEL) {
        /* Once the bounded result table is full, only the next-page token is
           useful. The object-window parser below deliberately overlaps each
           16 KiB advance by 32 KiB so a renderer cannot straddle a window;
           repeating that scan across the remainder of a large response did
           roughly three times the necessary lexical work. Find continuation
           objects once, then parse only their bounded object windows. */
        size_t found = 0, offset = work->scan_offset;
        YoutubeLiteScanStatus status = lite_bytes_scan_pump(
            work->decoded, work->decoded_length, work->decoded_length,
            "\"continuationItemRenderer\"", &offset, &found);
        lite_build_seek(work, offset);
        if (status == YOUTUBE_LITE_SCAN_FOUND) {
            size_t remaining = work->decoded_length - found;
            size_t window = YOUTUBE_LITE_BUILD_OBJECT_BYTES
                          + YOUTUBE_LITE_BUILD_SCAN_BYTES;
            if (window > remaining) window = remaining;
            char token[YOUTUBE_LITE_CONTINUATION_LIMIT] = {0};
            if (lite_next_continuation(
                    work->decoded + found, window, token)) {
                snprintf(work->next_continuation,
                         sizeof(work->next_continuation), "%s", token);
            }
            return;
        }
        if (status == YOUTUBE_LITE_SCAN_EXHAUSTED) {
            lite_build_after_videos(work);
        }
        return;
    }
    YoutubeLiteSpan scope = lite_build_window(
        work->decoded, work->decoded_length, work->scan_offset);
    if (work->route == YOUTUBE_LITE_ROUTE_SEARCH
        || work->route == YOUTUBE_LITE_ROUTE_CHANNEL
        || work->route == YOUTUBE_LITE_ROUTE_PLAYLIST
        || work->route == YOUTUBE_LITE_ROUTE_HISTORY) {
        char token[YOUTUBE_LITE_CONTINUATION_LIMIT] = {0};
        if (lite_next_continuation(
                scope.start, (size_t) (scope.end - scope.start), token)) {
            snprintf(
                work->next_continuation,
                sizeof(work->next_continuation), "%s", token);
        }
    }
    YoutubeLiteSpan renderer = {0};
    size_t kind = 0;
    /* Discover the localized watch header in the renderer walk already
       needed for result cards. A separate key scan doubled the overlapping
       JSON-window work on PSP until the header happened to be found. */
    bool found = (work->video_count < YOUTUBE_LITE_MAXIMUM_RESULTS
                 || work->route == YOUTUBE_LITE_ROUTE_PLAYLIST
                 || work->route == YOUTUBE_LITE_ROUTE_SEARCH
                 || work->route == YOUTUBE_LITE_ROUTE_HISTORY)
        && lite_next_video_renderer(
            &scope, scope.start,
            (work->route == YOUTUBE_LITE_ROUTE_WATCH
                && !work->watch_description_header_found
                ? LITE_RENDERER_KEYS_DESCRIPTION : 0u)
            | (work->route == YOUTUBE_LITE_ROUTE_WATCH
                || work->route == YOUTUBE_LITE_ROUTE_HISTORY
                ? LITE_RENDERER_KEYS_RELATED : 0u),
            &renderer, &kind);
    if (found) {
        if (kind == YOUTUBE_LITE_RENDERER_DESCRIPTION_HEADER) {
            lite_watch_description_header(&renderer, &work->watch);
            work->watch_description_header_found = true;
            /* Description has no recommendation cards. Once its localized
               metadata is known, the remaining initial-data tail cannot
               contribute visible content; retain the ordinary bounded
               player-metadata phases, but stop this renderer walk. */
            if (work->description_requested) {
                lite_build_after_videos(work);
                return;
            }
            lite_build_seek(
                work, (size_t) (renderer.end - work->decoded));
            return;
        }
        if ((kind > YOUTUBE_LITE_RENDERER_DESCRIPTION_HEADER
                || (kind == YOUTUBE_LITE_RENDERER_LOCKUP
                    && work->route == YOUTUBE_LITE_ROUTE_WATCH
                    && !work->description_requested))
            && lite_related_extra(&renderer, kind, work->route == YOUTUBE_LITE_ROUTE_WATCH,
                &work->watch, work->description_requested ? NULL : work->videos,
                &work->video_count)) {
            lite_build_seek(
                work, (size_t) (renderer.end - work->decoded));
            return;
        }
        YoutubeLiteVideo parsed;
        if (!work->description_requested
            /* A playlist response also carries unrelated recommendations.
               Only playlist entries belong in its editable rows. */
            && (work->route != YOUTUBE_LITE_ROUTE_PLAYLIST
                || kind == YOUTUBE_LITE_RENDERER_PLAYLIST_VIDEO
                || kind == YOUTUBE_LITE_RENDERER_LOCKUP)
            && lite_parse_video_entry(&renderer, kind,
                   work->route == YOUTUBE_LITE_ROUTE_PLAYLIST, &parsed)
            && (work->route != YOUTUBE_LITE_ROUTE_PLAYLIST
                || kind != YOUTUBE_LITE_RENDERER_LOCKUP
                || lite_playlist_lockup_matches(&renderer, work->playlist_id, parsed.id))
            && (work->route == YOUTUBE_LITE_ROUTE_PLAYLIST
                || work->route == YOUTUBE_LITE_ROUTE_SEARCH
                || work->route == YOUTUBE_LITE_ROUTE_HISTORY
                || !lite_video_duplicate(
                    work->videos, work->video_count, parsed.id))) {
            /* Display slices count every row; queue positions count only
               playable videos. Keep a separate raw cursor so even a whole
               slice of unavailable entries advances without losing rows. */
            if (work->route == YOUTUBE_LITE_ROUTE_SEARCH
                || work->route == YOUTUBE_LITE_ROUTE_HISTORY) {
                /* A repeat is still a row, so every slice of the response
                   numbers its rows alike; it is only not shown twice in
                   one slice. */
                size_t row = work->list_rows++;
                if (row >= work->list_row_offset
                    && work->video_count >= YOUTUBE_LITE_MAXIMUM_RESULTS) {
                    work->list_more = true;
                    work->list_next_row = row;
                    lite_build_after_videos(work);
                    return;
                }
                if (row >= work->list_row_offset
                    && !lite_video_duplicate(
                        work->videos, work->video_count, parsed.id))
                    work->videos[work->video_count++] = parsed;
            } else if (work->route != YOUTUBE_LITE_ROUTE_PLAYLIST)
                work->videos[work->video_count++] = parsed;
            else {
                size_t row = work->playlist_rows++;
                bool eligible = work->playlist_row_cursor
                    ? row >= work->playlist_row_offset
                    : work->playlist_seen >= work->playlist_offset;
                if (!parsed.unplayable) work->playlist_seen++;
                if (!eligible) {
                    lite_build_seek(work, (size_t) (renderer.end - work->decoded));
                    return;
                }
                if (!work->playlist_more
                    && work->video_count < YOUTUBE_LITE_MAXIMUM_RESULTS) {
                    work->videos[work->video_count++] = parsed;
                    if (!parsed.unplayable) work->playlist_playable++;
                } else if (!work->playlist_more) {
                    work->playlist_more = true;
                    work->playlist_next_row = row;
                }
            }
        }
        lite_build_seek(
            work, (size_t) (renderer.end - work->decoded));
        return;
    }
    if (scope.end == work->decoded + work->decoded_length) {
        lite_build_after_videos(work);
    } else {
        lite_build_seek(
            work, work->scan_offset + YOUTUBE_LITE_BUILD_SCAN_BYTES);
    }
}

static void lite_build_watch_marker_pump(YoutubeLiteBuildWork *work)
{
    if (work->scan_offset >= work->source_length) {
        lite_build_after_watch(work);
        return;
    }
    size_t from = work->scan_offset;
    size_t stop = work->source_length - from > YOUTUBE_LITE_BUILD_SCAN_BYTES
        ? from + YOUTUBE_LITE_BUILD_SCAN_BYTES : work->source_length;
    YoutubePageDataSite site;
    if (youtube_page_data_find(work->source, work->source_length, &from,
                               stop, YOUTUBE_PAGE_DATA_PLAYER, &site)) {
        work->metadata_start = site.value;
        lite_build_seek(work, work->metadata_start);
        work->phase = YOUTUBE_LITE_BUILD_WATCH_DETAILS;
    } else if (stop == work->source_length) {
        lite_build_after_watch(work);
    } else {
        lite_build_seek(work, stop);
    }
}

static void lite_build_watch_key_pump(
    YoutubeLiteBuildWork *work, const char *key, bool details)
{
    if (work->scan_offset >= work->source_length) {
        lite_build_seek(work, work->metadata_start);
        if (details) {
            work->phase = YOUTUBE_LITE_BUILD_WATCH_MICROFORMAT;
        } else {
            lite_build_after_watch(work);
        }
        return;
    }
    YoutubeLiteSpan scope = lite_build_window(
        work->source, work->source_length, work->scan_offset);
    YoutubeLiteSpan value = {0};
    if (lite_json_key(&scope, key, NULL, &value)) {
        if (details) {
            lite_watch_details(&value, &work->watch, work->language);
            work->watch_details_found = true;
            lite_build_seek(work, work->metadata_start);
            work->phase = YOUTUBE_LITE_BUILD_WATCH_MICROFORMAT;
        } else {
            lite_watch_microformat(&value, &work->watch);
            work->watch_microformat_found = true;
            lite_build_after_watch(work);
        }
    } else if (scope.end == work->source + work->source_length) {
        lite_build_seek(work, work->source_length);
    } else {
        lite_build_seek(
            work, work->scan_offset + YOUTUBE_LITE_BUILD_SCAN_BYTES);
    }
}

static void lite_build_comments_pump(YoutubeLiteBuildWork *work)
{
    if (work->scan_offset >= work->supplemental_length) {
        lite_build_begin_emission(work);
        return;
    }
    YoutubeLiteSpan scope = lite_build_window(
        work->supplemental, work->supplemental_length,
        work->scan_offset);
    if (!work->comments_count_found) {
        YoutubeLiteSpan header;
        if (lite_json_key(
                &scope, "commentsHeaderRenderer", NULL, &header)) {
            work->comments_count_found =
                lite_text_runs(
                    &header, "commentsCount",
                    work->comments_count,
                    sizeof(work->comments_count))
                || lite_text_runs(
                    &header, "countText",
                    work->comments_count,
                    sizeof(work->comments_count));
        }
    }
    char token[YOUTUBE_LITE_CONTINUATION_LIMIT] = {0};
    if (lite_next_continuation(
            scope.start, (size_t) (scope.end - scope.start), token)) {
        snprintf(
            work->next_continuation,
            sizeof(work->next_continuation), "%s", token);
    }
    YoutubeLiteSpan renderer = {0};
    bool found = work->comment_count < YOUTUBE_LITE_MAXIMUM_COMMENTS
        && lite_json_key(
            &scope, "commentRenderer", NULL, &renderer);
    if (found) {
        YoutubeLiteComment parsed;
        if (lite_parse_comment_renderer(&renderer, &parsed))
            work->comments[work->comment_count++] = parsed;
        lite_build_seek(
            work, (size_t) (renderer.end - work->supplemental));
        return;
    }
    if (scope.end
        == work->supplemental + work->supplemental_length) {
        lite_build_begin_emission(work);
    } else {
        lite_build_seek(
            work, work->scan_offset + YOUTUBE_LITE_BUILD_SCAN_BYTES);
    }
}

static bool lite_build_emit_header(YoutubeLiteBuildWork *work)
{
    char title[YOUTUBE_LITE_TITLE_LIMIT + 32];
    if (work->route == YOUTUBE_LITE_ROUTE_HOME) {
        snprintf(title, sizeof(title), "YouTube");
    } else if (work->route == YOUTUBE_LITE_ROUTE_PLAYLISTS
        || work->route == YOUTUBE_LITE_ROUTE_PLAYLIST) {
        snprintf(title, sizeof(title), "%s", work->watch.video.title[0]
            ? work->watch.video.title : tilefinch_ui_logical_text("Playlists"));
    } else if (work->route == YOUTUBE_LITE_ROUTE_SEARCH) {
        snprintf(title, sizeof(title), "%s%s",
                 work->query[0] == '\0' ? "" : work->query,
                 work->query[0] == '\0'
                    ? "YouTube Search" : " - YouTube");
    } else if (work->route == YOUTUBE_LITE_ROUTE_CHANNEL) {
        snprintf(title, sizeof(title), "%s", work->channel.name[0]
            ? work->channel.name : "YouTube Channel");
    } else if (work->route == YOUTUBE_LITE_ROUTE_HISTORY) {
        snprintf(title, sizeof(title), "%s", tilefinch_ui_logical_text("History"));
    } else {
        snprintf(
            title, sizeof(title), "%s", work->watch.video.title);
    }
    return lite_html_header(
        &work->html, work->query, title,
        work->route == YOUTUBE_LITE_ROUTE_HOME
            && !(work->signed_in && youtube_lite_signout_confirmation(work->url)),
        work->compact_results, work->personalized_feed || work->signed_in,
        work->route == YOUTUBE_LITE_ROUTE_WATCH
            ? LITE_PAGE_WATCH : work->route == YOUTUBE_LITE_ROUTE_CHANNEL
            ? LITE_PAGE_CHANNEL : LITE_PAGE_PLAIN,
        work->route == YOUTUBE_LITE_ROUTE_SEARCH ? work->url : NULL);
}

static bool lite_build_emit_intro(YoutubeLiteBuildWork *work)
{
    YoutubeLiteHtml *html = &work->html;
    if (work->route == YOUTUBE_LITE_ROUTE_PLAYLISTS || work->route == YOUTUBE_LITE_ROUTE_PLAYLIST) {
        if (work->route == YOUTUBE_LITE_ROUTE_PLAYLIST) {
            bool okay = lite_html_wrapped(html, "<div class=playlist-heading><h1>",
                strcmp(work->playlist_id, "WL") == 0
                    ? tilefinch_ui_logical_text("Watch Later") : work->watch.video.title[0]
                    ? work->watch.video.title : tilefinch_ui_logical_text("Playlist"),
                "</h1>");
            size_t first = 0;
            while (first < work->video_count && work->videos[first].unplayable) first++;
            if (okay && first < work->video_count)
                okay = lite_html_format(html,
                    "<a id=yt-play-all autofocus class=comments-link data-tilefinch-provider-media "
                    "href=\"https://www.youtube.com/watch?v=%s&amp;tilefinch_queue=all\">", work->videos[first].id)
                    && lite_html_escape(html, tilefinch_ui_logical_text("Play all"))
                    && lite_html_text(html, "</a>");
            return okay && lite_html_text(html, "</div>")
                && (!work->playlist_editable || lite_html_account_notice(html))
                && (work->video_count || lite_html_ui_markup(html,
                    "<p class=empty>{{No entries were returned. Sign in or try again.}}</p>"));
        }
        bool okay = lite_html_library_nav(html)
            && lite_html_ui_markup(html, work->route == YOUTUBE_LITE_ROUTE_PLAYLISTS
                ? "<h1>{{Your playlists}}</h1>" : strcmp(work->playlist_id, "WL") == 0
                ? "<h1>{{Watch Later}}</h1>" : "<h1>{{Playlist}}</h1>")
            && lite_html_account_notice(html);
        if (work->video_count == 0u) okay = okay && lite_html_ui_markup(html,
            "<p class=empty>{{No entries were returned. Sign in or try again.}}</p>");
        return okay;
    }
    if (work->route == YOUTUBE_LITE_ROUTE_HOME) {
        if (work->personalized_feed) {
            char feed[24] = {0};
            (void) lite_query_value(work->url, "tilefinch_feed", feed, sizeof(feed));
            return lite_html_ui_markup(html, strcmp(feed, "subscriptions") == 0
                ? "<h1>{{Your subscriptions}}</h1>" : "<h1>{{Recommended for you}}</h1>")
                && lite_html_feed_notice(html, true, true)
                && (work->video_count != 0 || lite_html_ui_markup(html,
                    "<p class=empty>{{No videos are available in this feed yet.}}</p>"));
        }
        if (work->signed_in && youtube_lite_signout_confirmation(work->url))
            return lite_html_signout_confirm(html);
        return ((lite_topics_requested(work->url) && work->topic_count != 0)
            || lite_html_home_hero(html, work->signed_in))
            && lite_html_feed_notice(html, false, work->signed_in)
            && (!lite_topics_requested(work->url)
                || lite_html_topics(html, work->topics, work->topic_count));
    }
    if (work->route == YOUTUBE_LITE_ROUTE_HISTORY) {
        /* Signed out, no request is made: point to sign-in instead. */
        return lite_html_library_nav(html)
            && lite_html_ui_markup(html, "<h1>{{History}}</h1>")
            && (work->signed_in
                ? work->video_count != 0 || lite_html_ui_markup(html,
                    "<p class=empty>{{No entries were returned. Sign in or try again.}}</p>")
                : lite_html_ui_markup(html,
                    "<p class=empty>{{Sign in to view your history.}}</p>"
                    "<p><a id=yt-history-signin autofocus class=comments-link href=\"" YOUTUBE_LITE_SIGNIN_HTML_URL "\">{{Sign in}}</a></p>"));
    }
    if (work->route == YOUTUBE_LITE_ROUTE_SEARCH) {
        return lite_html_search_intro(html, work->video_count);
    }
    if (work->route == YOUTUBE_LITE_ROUTE_CHANNEL)
        return lite_build_channel_intro(work);
    YoutubeLiteWatch *watch = &work->watch;
    bool ok = lite_html_watch_intro(
        html, watch,
        !work->comments_requested && !work->description_requested,
        (unsigned) (youtube_watch_url_start_time_us(work->url) / 1000000u), work->signed_in);
    return ok;
}

static bool lite_build_emit_description(YoutubeLiteBuildWork *work)
{
    if (work->route == YOUTUBE_LITE_ROUTE_CHANNEL)
        return lite_build_channel_description(work);
    if (work->route != YOUTUBE_LITE_ROUTE_WATCH) return true;
    YoutubeLiteHtml *html = &work->html;
    YoutubeLiteWatch *watch = &work->watch;
    char resume[32];
    lite_resume_suffix(work->url, resume);
    bool ok = true;
    if (watch->description[0] != '\0') {
        ok = lite_html_ui_markup(
                 html, "<h2>{{Description}}</h2><div id=description class=description>")
            && (work->description_requested
                ? lite_html_multiline(html, watch->description)
                : lite_html_description_summary(
                      html, watch->description))
            && lite_html_text(html, "</div>");
    }
    if (ok && watch->description[0] != '\0') {
        if (!work->description_requested)
            ok = lite_html_ui_format(
                html, "<p><a class=comments-link href=\"https://www.youtube.com/watch?v=%s%s&amp;tilefinch_view=description#description\">{{View full description}}</a></p>",
                watch->video.id, resume);
        else
            ok = lite_html_ui_format(
                html, "<p><a class=comments-link href=\"https://www.youtube.com/watch?v=%s%s\">{{Back to video}}</a></p>",
                watch->video.id, resume);
    }
    if (ok && !work->comments_requested
        && !work->description_requested) {
        ok = lite_html_ui_format(
            html, "<p><a class=comments-link href=\"https://www.youtube.com/watch?v=%s%s&amp;tilefinch_view=comments#comments\">{{View comments}}</a></p>",
            watch->video.id, resume);
    }
    return ok;
}

static bool lite_build_emit_comments_header(YoutubeLiteBuildWork *work)
{
    YoutubeLiteHtml *html = &work->html;
    bool ok = lite_html_ui_markup(
        html, "<section id=comments><h2>{{Comments}}");
    if (ok && work->comments_count[0] != '\0')
        ok = lite_html_wrapped(html, " (", work->comments_count, ")");
    ok = ok && lite_html_text(html, "</h2>");
    if (ok && work->comment_count == 0)
        ok = lite_html_ui_markup(
            html, "<p class=empty>{{No comments to show.}}</p>");
    return ok;
}

static bool lite_build_emit_comments_end(YoutubeLiteBuildWork *work)
{
    bool ok = true;
    if (work->next_continuation[0] != '\0') {
        char base[512];
        snprintf(
            base, sizeof(base),
            "https://www.youtube.com/watch?v=%s"
            "&tilefinch_view=comments&tilefinch_token=",
            work->watch.video.id);
        ok = lite_html_continuation_link(
            &work->html, base, work->next_continuation,
            "Load more comments");
    }
    return ok && lite_html_text(&work->html, "</section>");
}

static bool lite_playlist_next_url(YoutubeLiteBuildWork *work, char *url, size_t capacity)
{
    url[0] = '\0';
    char token[YOUTUBE_LITE_CONTINUATION_LIMIT] = {0};
    size_t offset = 0, base = work->playlist_base;
    if (work->playlist_more) {
        (void) lite_query_value(work->url, "tilefinch_token", token, sizeof(token));
        offset = work->playlist_offset + work->playlist_playable;
    } else {
        snprintf(token, sizeof(token), "%s", work->next_continuation);
        if (!token[0]) return true;
        base += work->playlist_seen;
    }
    if (base > 65535u || offset > 65535u - base
        || work->playlist_next_row > 65535u) return false;
    char encoded[YOUTUBE_LITE_CONTINUATION_LIMIT * 3u];
    if (!lite_url_encode(token, encoded, sizeof(encoded))) return false;
    int n = snprintf(url, capacity,
        "https://www.youtube.com/playlist?list=%s&tilefinch_base=%zu&tilefinch_offset=%zu&tilefinch_row=%zu%s%s",
        work->playlist_id, base, offset, work->playlist_more ? work->playlist_next_row : 0u,
        token[0] ? "&tilefinch_token=" : "", encoded);
    return n > 0 && (size_t) n < capacity;
}

/* "Load more" for the rows of this response past the slice: the same
   page (and continuation token, if any) from row list_next_row. */
static bool lite_html_row_cursor_link(YoutubeLiteBuildWork *work)
{
    char token[YOUTUBE_LITE_CONTINUATION_LIMIT] = {0};
    char encoded[YOUTUBE_LITE_CONTINUATION_LIMIT * 3u] = {0};
    (void) lite_query_value(work->url, "tilefinch_token", token, sizeof(token));
    if (!lite_url_encode(token, encoded, sizeof(encoded))
        || work->list_next_row > 65535u) return false;
    char base[1024];
    int count;
    if (work->route == YOUTUBE_LITE_ROUTE_SEARCH) {
        char encoded_query[YOUTUBE_LITE_QUERY_LIMIT * 3u] = {0};
        char suffix[96];
        if (!lite_url_encode(work->query, encoded_query, sizeof(encoded_query))
            || !lite_filter_suffix(work->url, suffix)) return false;
        count = snprintf(base, sizeof(base),
            "https://www.youtube.com/results?search_query=%s%s&",
            encoded_query, suffix);
    } else if (work->route == YOUTUBE_LITE_ROUTE_PLAYLISTS) {
        count = snprintf(base, sizeof(base),
            "https://www.youtube.com/feed/playlists?tilefinch_save=%s&",
            work->save_video);
    } else {
        TilefinchUrl url;
        if (!tilefinch_url_parse(work->url, &url)) return false;
        count = snprintf(base, sizeof(base), "https://www.youtube.com%.*s?",
            (int) url.path_length, url.value + url.path_offset);
    }
    if (count <= 0 || (size_t) count >= sizeof(base)) return false;
    char row[48];
    snprintf(row, sizeof(row), "tilefinch_row=%zu", work->list_next_row);
    return lite_html_text(&work->html, "<p><a class=more href=\"")
        && lite_html_escape(&work->html, base)
        && (token[0] == '\0'
            || (lite_html_text(&work->html, "tilefinch_token=")
                && lite_html_text(&work->html, encoded)
                && lite_html_text(&work->html, "&amp;")))
        && lite_html_text(&work->html, row)
        && lite_html_text(&work->html, "\">")
        && lite_html_escape(&work->html, tilefinch_ui_logical_text(
            work->route == YOUTUBE_LITE_ROUTE_SEARCH
                ? "Load more results" : "Load more"))
        && lite_html_text(&work->html, "</a></p>");
}

static bool lite_build_emit_search_continuation(
    YoutubeLiteBuildWork *work)
{
    if (work->route == YOUTUBE_LITE_ROUTE_PLAYLIST) {
        char next[2048];
        return lite_playlist_next_url(work, next, sizeof(next))
            && (!next[0] || (lite_html_text(&work->html, "<p><a class=more href=\"")
                && lite_html_escape(&work->html, next)
                && lite_html_ui_markup(&work->html, "\">{{Load more}}</a></p>")));
    }
    if (work->list_more) return lite_html_row_cursor_link(work);
    if ((work->route != YOUTUBE_LITE_ROUTE_SEARCH
        && work->route != YOUTUBE_LITE_ROUTE_CHANNEL
        && work->route != YOUTUBE_LITE_ROUTE_PLAYLIST
        && work->route != YOUTUBE_LITE_ROUTE_PLAYLISTS
        && work->route != YOUTUBE_LITE_ROUTE_HISTORY)
        || work->next_continuation[0] == '\0') return true;
    char base[1024];
    if (work->route == YOUTUBE_LITE_ROUTE_SEARCH) {
        if (!lite_search_continuation_base(work->url, work->query, base, sizeof(base))) return false;
    } else {
        TilefinchUrl url;
        if (!tilefinch_url_parse(work->url, &url)) return false;
        int count = work->route == YOUTUBE_LITE_ROUTE_PLAYLIST
            ? snprintf(base, sizeof(base), "https://www.youtube.com/playlist?list=%s&tilefinch_token=", work->playlist_id)
            : work->route == YOUTUBE_LITE_ROUTE_PLAYLISTS
            ? snprintf(base, sizeof(base), "https://www.youtube.com/feed/playlists?tilefinch_save=%s&tilefinch_token=", work->save_video)
            : snprintf(base, sizeof(base), "https://www.youtube.com%.*s?tilefinch_token=",
                (int) url.path_length, url.value + url.path_offset);
        if (count <= 0 || (size_t) count >= sizeof(base)) return false;
    }
    return lite_html_continuation_link(
        &work->html, base, work->next_continuation,
        work->route == YOUTUBE_LITE_ROUTE_SEARCH ? "Load more results"
            : work->route == YOUTUBE_LITE_ROUTE_CHANNEL
                && work->channel.tab != LITE_CHANNEL_PLAYLISTS ? "More videos" : "Load more");
}

static void lite_build_work_pump(YoutubeLiteBuildWork *work)
{
    if (work == NULL || work->phase >= YOUTUBE_LITE_BUILD_DONE) return;
    bool ok = true;
    switch (work->phase) {
    case YOUTUBE_LITE_BUILD_VIDEOS:
        lite_build_video_pump(work);
        return;
    case YOUTUBE_LITE_BUILD_LIBRARY_METADATA:
        lite_build_library_metadata_pump(work);
        return;
    case YOUTUBE_LITE_BUILD_WATCH_MARKER:
        lite_build_watch_marker_pump(work);
        return;
    case YOUTUBE_LITE_BUILD_WATCH_DETAILS:
        lite_build_watch_key_pump(
            work, "videoDetails", true);
        return;
    case YOUTUBE_LITE_BUILD_WATCH_MICROFORMAT:
        lite_build_watch_key_pump(
            work, "playerMicroformatRenderer", false);
        return;
    case YOUTUBE_LITE_BUILD_WATCH_CHAPTERS:
        lite_build_chapters_pump(work);
        return;
    case YOUTUBE_LITE_BUILD_COMMENTS:
        lite_build_comments_pump(work);
        return;
    case YOUTUBE_LITE_BUILD_EMIT_HEADER:
        ok = lite_build_emit_header(work);
        work->phase = YOUTUBE_LITE_BUILD_EMIT_INTRO;
        break;
    case YOUTUBE_LITE_BUILD_EMIT_INTRO:
        ok = lite_build_emit_intro(work);
        work->phase = work->recent_video
            ? YOUTUBE_LITE_BUILD_EMIT_RECENT : YOUTUBE_LITE_BUILD_EMIT_DESCRIPTION;
        break;
    case YOUTUBE_LITE_BUILD_EMIT_RECENT:
        if (work->recent_video) {
            const YoutubeLiteVideo *recent = &work->watch.video;
            ok = lite_html_ui_markup(&work->html, "<section id=yt-recent-video><h2>{{Recently watched}}</h2>");
            if (ok && recent->has_resume)
                ok = lite_html_ui_format(&work->html, "<p class=hint>{{Continue from}} %u:%02u</p>",
                    recent->resume_seconds / 60u, recent->resume_seconds % 60u);
            else if (ok && recent->has_progress)
                ok = lite_html_ui_format(&work->html, "<p class=hint>%u%% {{watched}}</p>", recent->progress_percent);
            ok = ok && lite_html_video(&work->html, recent, false, NULL, SIZE_MAX, false)
                && lite_html_ui_markup(&work->html, "</section><h2>{{Suggestions}}</h2>");
        }
        work->phase = YOUTUBE_LITE_BUILD_EMIT_DESCRIPTION;
        break;
    case YOUTUBE_LITE_BUILD_EMIT_DESCRIPTION:
        ok = lite_build_emit_description(work);
        work->phase = work->comments_requested
            ? YOUTUBE_LITE_BUILD_EMIT_COMMENTS_HEADER
            : YOUTUBE_LITE_BUILD_EMIT_UP_NEXT;
        break;
    case YOUTUBE_LITE_BUILD_EMIT_COMMENTS_HEADER:
        ok = lite_build_emit_comments_header(work);
        work->emit_index = 0;
        work->phase = YOUTUBE_LITE_BUILD_EMIT_COMMENTS;
        break;
    case YOUTUBE_LITE_BUILD_EMIT_COMMENTS:
        if (work->emit_index < work->comment_count) {
            ok = lite_html_comment(
                &work->html, &work->comments[work->emit_index++]);
        } else {
            work->phase = YOUTUBE_LITE_BUILD_EMIT_COMMENTS_END;
        }
        break;
    case YOUTUBE_LITE_BUILD_EMIT_COMMENTS_END:
        ok = lite_build_emit_comments_end(work);
        work->phase = YOUTUBE_LITE_BUILD_EMIT_UP_NEXT;
        break;
    case YOUTUBE_LITE_BUILD_EMIT_UP_NEXT: {
        if (work->route == YOUTUBE_LITE_ROUTE_WATCH
            && !work->description_requested && work->video_count != 0) {
            ok = lite_html_ui_markup(&work->html, "<h2>{{Up next}}</h2>");
        }
        work->emit_index = 0;
        work->phase = YOUTUBE_LITE_BUILD_EMIT_VIDEOS;
        break;
    }
    case YOUTUBE_LITE_BUILD_EMIT_VIDEOS: {
        if (work->route == YOUTUBE_LITE_ROUTE_CHANNEL) {
            ok = lite_build_channel_items_pump(work);
            break;
        }
        if ((work->route != YOUTUBE_LITE_ROUTE_HOME || work->personalized_feed)
            && !work->description_requested
            && work->emit_index < work->video_count) {
            size_t emit_index = work->emit_index++;
            const YoutubeLiteVideo *video = &work->videos[emit_index];
            if (work->route == YOUTUBE_LITE_ROUTE_PLAYLISTS)
                ok = lite_html_playlist_card(&work->html, video, work->save_video);
            else if (video->playlist)
                ok = lite_html_playlist_row(&work->html, video);
            else {
                /* The queue holds playable entries only. */
                size_t queue_index = 0;
                for (size_t i = 0; i < emit_index; i++)
                    if (!work->videos[i].unplayable) queue_index++;
                ok = video->unplayable ? lite_html_unplayable_row(&work->html, video)
                    : lite_html_video(&work->html, video,
                    work->route == YOUTUBE_LITE_ROUTE_SEARCH && emit_index == 0, work->query,
                    work->route == YOUTUBE_LITE_ROUTE_PLAYLIST ? queue_index : SIZE_MAX,
                    work->route == YOUTUBE_LITE_ROUTE_SEARCH);
                if (ok && work->route == YOUTUBE_LITE_ROUTE_PLAYLIST && work->playlist_editable)
                    ok = lite_html_text(&work->html, "<p>")
                        && lite_html_account_action(&work->html, YOUTUBE_LITE_ACTION_PLAYLIST_REMOVE,
                            work->playlist_id, video->id, "Remove from playlist", "", NULL)
                        && lite_html_text(&work->html, "</p>");
            }
        } else {
            work->phase = YOUTUBE_LITE_BUILD_EMIT_CONTINUATION;
        }
        break;
    }
    case YOUTUBE_LITE_BUILD_EMIT_CONTINUATION:
        ok = lite_build_emit_search_continuation(work);
        work->phase = YOUTUBE_LITE_BUILD_EMIT_FOOTER;
        break;
    case YOUTUBE_LITE_BUILD_EMIT_FOOTER:
        /* Visually beside the heading, but after cards in sequential focus
           order: moving down through results never stops on an idle refresh. */
        ok = (!(work->route == YOUTUBE_LITE_ROUTE_HOME && work->personalized_feed)
                || lite_html_feed_refresh(&work->html, true))
            && (work->route != YOUTUBE_LITE_ROUTE_PLAYLIST || lite_html_library_nav(&work->html))
            && lite_html_text(&work->html, "</main></body></html>");
        work->phase = YOUTUBE_LITE_BUILD_DONE;
        break;
    case YOUTUBE_LITE_BUILD_DONE:
    case YOUTUBE_LITE_BUILD_FAILED:
        return;
    }
    if (!ok || work->html.failed)
        lite_build_work_fail(work);
}

static bool lite_build_work_take_document(
    YoutubeLiteBuildWork *work, YoutubeLiteDocument *document)
{
    if (work == NULL || document == NULL
        || work->phase != YOUTUBE_LITE_BUILD_DONE
        || work->html.data == NULL) return false;
    YoutubePlaylistPage *playlist = NULL;
    if (work->route == YOUTUBE_LITE_ROUTE_PLAYLIST) {
        playlist = budget_calloc_category(work->budget, BUDGET_CATEGORY_RESOURCE, 1, sizeof(*playlist));
        if (!playlist) { lite_build_work_fail(work); return false; }
        playlist->first = work->playlist_base + work->playlist_offset;
        playlist->count = 0;
        for (size_t at = 0; at < work->video_count; at++) {
            if (work->videos[at].unplayable) continue;
            size_t i = playlist->count++;
            memcpy(playlist->entries[i].video_id, work->videos[at].id, sizeof(playlist->entries[i].video_id));
            snprintf(playlist->entries[i].title, sizeof(playlist->entries[i].title), "%s", work->videos[at].title);
            size_t length = strlen(playlist->entries[i].title);
            if (length == sizeof(playlist->entries[i].title) - 1u) {
                while (length && ((unsigned char) work->videos[at].title[length] & 0xc0u) == 0x80u) length--;
                playlist->entries[i].title[length] = '\0';
            }
        }
        if (!lite_playlist_next_url(work, playlist->next_url, sizeof(playlist->next_url))) {
            budget_free(work->budget, playlist); lite_build_work_fail(work); return false;
        }
    }
    *document = (YoutubeLiteDocument) {
        .budget = work->budget,
        .html = work->html.data,
        .html_length = work->html.length,
        .source_bytes = work->source_bytes + work->supplemental_length,
        .result_count = work->route == YOUTUBE_LITE_ROUTE_HOME && !work->personalized_feed
            ? work->topic_count : work->video_count + (work->recent_video ? 1u : 0u),
        .route = work->route,
        .playlist = playlist
    };
    work->html.data = NULL;
    work->html.length = 0;
    work->html.capacity = 0;
    return true;
}

static void lite_build_work_destroy(YoutubeLiteBuildWork *work)
{
    if (work == NULL) return;
    Budget *budget = work->budget;
    budget_free(budget, work->html.data);
    budget_free(budget, work);
}

static bool lite_build_library_sync(Budget *budget, const char *url,
    const char *source, size_t length, const char *decoded, size_t decoded_length,
    bool signed_in, bool channel_switching, YoutubeLiteDocument *document)
{
    char *owned = NULL;
    if (decoded == NULL && source != NULL) {
        owned = lite_initial_data(budget, source, length, &decoded_length);
        decoded = owned;
    }
    YoutubeLiteBuildWork *work = decoded == NULL ? NULL : lite_build_work_create(
        budget, url, NULL, 0, length, NULL, 0, decoded, decoded_length, false, false, NULL, 0);
    bool okay = false;
    if (work != NULL) {
        work->signed_in = signed_in;
        work->html.channel_switching = channel_switching;
    }
    for (unsigned i = 0; work != NULL && i < 4096u; i++) {
        lite_build_work_pump(work);
        if (work->phase == YOUTUBE_LITE_BUILD_FAILED) break;
        if (lite_build_work_take_document(work, document)) { okay = true; break; }
    }
    lite_build_work_destroy(work);
    budget_free(budget, owned);
    return okay;
}

/* The pure builder's form of the cooperative watch and history build. */
static bool lite_build_work_sync(Budget *budget, const char *url,
    const char *source, size_t source_length, const char *supplemental,
    size_t supplemental_length, const char *decoded, size_t decoded_length,
    bool signed_in, bool channel_switching, YoutubeLiteDocument *document,
    char *error, size_t error_size)
{
    char *owned = NULL;
    if (decoded == NULL && source != NULL && source_length != 0) {
        owned = lite_initial_data(budget, source, source_length, &decoded_length);
        decoded = owned;
    }
    YoutubeLiteBuildWork *work = lite_build_work_create(budget, url, source,
        source_length, source_length, supplemental, supplemental_length, decoded,
        decoded_length, lite_compact_results_requested(url), false, error, error_size);
    bool okay = false;
    if (work != NULL) {
        work->signed_in = signed_in;
        work->html.channel_switching = channel_switching;
    }
    for (unsigned i = 0; work != NULL && i < 65536u; i++) {
        lite_build_work_pump(work);
        if (work->phase == YOUTUBE_LITE_BUILD_FAILED) break;
        if (lite_build_work_take_document(work, document)) { okay = true; break; }
    }
    if (work != NULL && !okay)
        youtube_error(error, error_size, "YouTube lite HTML exceeded its memory bound");
    lite_build_work_destroy(work);
    budget_free(budget, owned);
    return okay;
}

static void lite_accept_cookies(
    BrowserSession *session, const TilefinchRequestContext *context,
    const FetchResult *fetch, const char *fallback_url)
{
    for (size_t i = 0; i < fetch->set_cookie_count; i++) {
        TilefinchRequestContext response = *context;
        response.target_url = fetch_set_cookie_url(fetch, i, fallback_url);
        (void) browser_session_cookie_set_http_context(
            session, &response, fetch->set_cookies[i]);
    }
}

static bool lite_fetch_url(const char *url, YoutubeLiteRoute route,
                           char output[YOUTUBE_LITE_FETCH_URL_CAPACITY])
{
    if (youtube_lite_signin_handoff_url(url)) {
        /* Preserve the single-use handoff parameters, not just its route. */
        if (strlen(url) >= YOUTUBE_LITE_FETCH_URL_CAPACITY) return false;
        strcpy(output, url);
        return true;
    }
    if (route == YOUTUBE_LITE_ROUTE_HOME || route == YOUTUBE_LITE_ROUTE_ACCOUNT_CHANNELS) {
        snprintf(output, YOUTUBE_LITE_FETCH_URL_CAPACITY, "https://m.youtube.com/");
        return true;
    }
    if (route == YOUTUBE_LITE_ROUTE_PLAYLISTS) {
        snprintf(output, YOUTUBE_LITE_FETCH_URL_CAPACITY, "https://m.youtube.com/feed/playlists"); return true;
    }
    if (route == YOUTUBE_LITE_ROUTE_HISTORY) {
        snprintf(output, YOUTUBE_LITE_FETCH_URL_CAPACITY, "https://m.youtube.com/feed/history"); return true;
    }
    if (route == YOUTUBE_LITE_ROUTE_PLAYLIST) {
        char id[YOUTUBE_ACCOUNT_ID_CAPACITY] = {0};
        if (!lite_query_value(url, "list", id, sizeof(id)) || !lite_valid_account_id(id, false)) return false;
        snprintf(output, YOUTUBE_LITE_FETCH_URL_CAPACITY, "https://m.youtube.com/playlist?list=%s", id); return true;
    }
    if (route == YOUTUBE_LITE_ROUTE_WATCH) {
        char id[YOUTUBE_VIDEO_ID_CAPACITY];
        if (!youtube_watch_url_video_id(url, id)) return false;
        int length = snprintf(
            output, YOUTUBE_LITE_FETCH_URL_CAPACITY, "https://m.youtube.com/watch?v=%s"
                          "&bpctr=9999999999&has_verified=1", id);
        return length >= 0 && length < YOUTUBE_LITE_FETCH_URL_CAPACITY;
    }
    if (route == YOUTUBE_LITE_ROUTE_CHANNEL) {
        TilefinchUrl parsed;
        if (!tilefinch_url_parse(url, &parsed)
            || parsed.path_length == 0 || parsed.path_length > 900u)
            return false;
        int length = snprintf(
            output, YOUTUBE_LITE_FETCH_URL_CAPACITY, "https://m.youtube.com%.*s",
            (int) parsed.path_length,
            parsed.value + parsed.path_offset);
        return length >= 0 && length < YOUTUBE_LITE_FETCH_URL_CAPACITY;
    }
    char query[YOUTUBE_LITE_QUERY_LIMIT] = {0};
    char encoded[YOUTUBE_LITE_QUERY_LIMIT * 3u] = {0};
    char params[48];
    lite_search_query(url, query);
    if (!lite_url_encode(query, encoded, sizeof(encoded)) || !lite_search_params(url, params)) return false;
    int length = snprintf(
        output, YOUTUBE_LITE_FETCH_URL_CAPACITY,
        "https://m.youtube.com/results?search_query=%s%s%s", encoded,
        params[0] ? "&sp=" : "", params);
    return length >= 0 && length < YOUTUBE_LITE_FETCH_URL_CAPACITY;
}

static bool lite_json_quote(const char *input, char *output,
                            size_t output_size)
{
    if (input == NULL || output == NULL || output_size < 3u) return false;
    size_t used = 0;
    output[used++] = '"';
    for (const unsigned char *at = (const unsigned char *) input;
         *at != '\0'; at++) {
        const char *escaped = NULL;
        if (*at == '"') escaped = "\\\"";
        else if (*at == '\\') escaped = "\\\\";
        else if (*at == '\n') escaped = "\\n";
        else if (*at == '\r') escaped = "\\r";
        else if (*at == '\t') escaped = "\\t";
        if (escaped != NULL) {
            if (used + 2u >= output_size) return false;
            output[used++] = escaped[0];
            output[used++] = escaped[1];
        } else {
            if (*at < 0x20u || used + 1u >= output_size) return false;
            output[used++] = (char) *at;
        }
    }
    if (used + 1u >= output_size) return false;
    output[used++] = '"';
    output[used] = '\0';
    return true;
}

typedef struct {
    uint32_t version;
    char api_key[128];
    char client_version[64];
    char visitor[1024];
    char page_id[32];
    unsigned auth_user;
    bool auth_user_known;
    bool page_id_known;
    /* Read from a bootstrap page that named the MWEB client and said
       LOGGED_IN true, and a feed, rating or account action signed with it
       succeeded: those jobs may sign their API request with this identity
       instead of downloading the page again. */
    bool signed_in_mweb;
} YoutubeLiteIdentity;

static bool lite_decimal_id(const char *value)
{
    return *value != '\0' && value[strspn(value, "0123456789")] == '\0';
}

static void lite_bootstrap_page_id(const char *data, size_t length, size_t at,
                                   YoutubeLiteIdentity *identity)
{
    char value[80];
    if (lite_json_key_string_at(data, length, at, "DELEGATED_SESSION_ID", value, sizeof(value))) {
        if (lite_decimal_id(value) && strlen(value) < sizeof(identity->page_id)) {
            strcpy(identity->page_id, value);
            identity->page_id_known = true;
        }
    } else if (!identity->page_id_known && lite_json_key_string_at(data, length, at,
                   "DATASYNC_ID", value, sizeof(value))) {
        char *separator = strstr(value, "||");
        if (separator == NULL) return;
        const bool delegated = lite_decimal_id(separator + 2);
        if (!delegated && separator[2] != '\0') return;
        *separator = '\0';
        if (!lite_decimal_id(value) || (delegated && strlen(value) >= sizeof(identity->page_id)))
            return;
        if (delegated) strcpy(identity->page_id, value);
        identity->page_id_known = true;
    }
}

static bool lite_session_index_at(const char *data, size_t length, size_t at, unsigned *result)
{
    char index[8] = {0};
    if (lite_json_key_string_at(data, length, at, "SESSION_INDEX", index, sizeof(index))) {
        char *end; unsigned long value = strtoul(index, &end, 10);
        if (end != index && *end == '\0' && value <= 99u) {
            *result = (unsigned) value; return true;
        }
    }
    if (at == 0 || at >= length || data[at - 1u] != '"'
        || length - at <= 15u || memcmp(data + at, "SESSION_INDEX\"", 14u) != 0) return false;
    const char *value = data + at + 14u, *end = data + length;
    while (value < end && isspace((unsigned char) *value)) value++;
    if (value == end || *value++ != ':') return false;
    while (value < end && isspace((unsigned char) *value)) value++;
    unsigned number = 0, digits = 0;
    while (value < end && *value >= '0' && *value <= '9' && digits < 3u) {
        number = number * 10u + (unsigned) (*value++ - '0'); digits++;
    }
    if (digits == 0 || number > 99u || value == end
        || (*value != ',' && *value != '}' && !isspace((unsigned char) *value))) return false;
    *result = number; return true;
}

/* `"LOGGED_IN": true|false` at `at`, the key's first byte. */
static bool lite_logged_in_at(const char *data, size_t length, size_t at,
                              bool *logged_in)
{
    static const char key[] = "LOGGED_IN\"";
    if (at == 0 || at >= length || data[at - 1u] != '"'
        || length - at < sizeof(key) - 1u
        || memcmp(data + at, key, sizeof(key) - 1u) != 0) return false;
    const char *value = data + at + sizeof(key) - 1u, *end = data + length;
    while (value < end && isspace((unsigned char) *value)) value++;
    if (value == end || *value++ != ':') return false;
    while (value < end && isspace((unsigned char) *value)) value++;
    if (end - value >= 4 && memcmp(value, "true", 4u) == 0) {
        *logged_in = true; return true;
    }
    if (end - value >= 5 && memcmp(value, "false", 5u) == 0) {
        *logged_in = false; return true;
    }
    return false;
}

/* What the provider's bootstrap page states about the account, beyond the
   cacheable identity. Only the feed and account jobs ask for it. */
typedef struct {
    char client_name[16];
    bool login_known;
    bool logged_in;
} YoutubeLiteBootstrapAccount;

enum { LITE_BOOTSTRAP_SCAN_BYTES = 16u * 1024u };

/*
 * The one reader of a provider bootstrap page's configuration fields, shared
 * by the page load and the feed/account jobs. Resumable: each call examines
 * at most LITE_BOOTSTRAP_SCAN_BYTES positions from *cursor. Every field keeps
 * its first valid value, so the walk stops as soon as everything the caller
 * needs is known -- the API key, client version and visitor id always,
 * SESSION_INDEX when `need_auth_user`, and the client name and LOGGED_IN
 * flag when `account` is given. SESSION_INDEX is still recorded when it is
 * met before the walk ends even if it was not needed. Returns true once the
 * walk is over, at the end of the page or early.
 */
static bool lite_bootstrap_scan_pump(const char *data, size_t length,
    size_t *cursor, bool need_auth_user, YoutubeLiteIdentity *identity,
    YoutubeLiteBootstrapAccount *account, bool channel_switching)
{
    size_t stop = length - *cursor;
    if (stop > LITE_BOOTSTRAP_SCAN_BYTES) stop = LITE_BOOTSTRAP_SCAN_BYTES;
    stop += *cursor;
    for (size_t at = *cursor; at < stop; at++) {
        /* JSON key parsing is deliberately stricter than a substring scan,
           but only a few initial bytes merit that work. On a multi-megabyte
           response this prefilter avoids the key comparisons at essentially
           every ordinary payload byte. */
        char byte = data[at];
        if (byte == 'D' && need_auth_user && channel_switching && identity->page_id[0] == '\0')
            lite_bootstrap_page_id(data, length, at, identity);
        if (byte == 'S' && !identity->auth_user_known)
            identity->auth_user_known = lite_session_index_at(
                data, length, at, &identity->auth_user);
        if (byte == 'I') {
            if (identity->api_key[0] == '\0')
                (void) lite_json_key_string_at(data, length, at,
                    "INNERTUBE_API_KEY", identity->api_key,
                    sizeof(identity->api_key));
            if (identity->client_version[0] == '\0')
                (void) lite_json_key_string_at(data, length, at,
                    "INNERTUBE_CONTEXT_CLIENT_VERSION",
                    identity->client_version,
                    sizeof(identity->client_version));
            if (account != NULL && account->client_name[0] == '\0')
                (void) lite_json_key_string_at(data, length, at,
                    "INNERTUBE_CLIENT_NAME", account->client_name,
                    sizeof(account->client_name));
        }
        if (byte == 'V' && identity->visitor[0] == '\0')
            (void) lite_json_key_string_at(data, length, at,
                "VISITOR_DATA", identity->visitor, sizeof(identity->visitor));
        if (byte == 'L' && account != NULL && !account->login_known)
            account->login_known = lite_logged_in_at(
                data, length, at, &account->logged_in);
    }
    *cursor = stop;
    return stop == length
        || (identity->api_key[0] != '\0'
            && identity->client_version[0] != '\0'
            && identity->visitor[0] != '\0'
            && (!need_auth_user || identity->auth_user_known)
            && (!need_auth_user || !channel_switching || identity->page_id_known)
            && (account == NULL
                || (account->client_name[0] != '\0'
                    && account->login_known)));
}

static bool lite_identity_valid(const YoutubeLiteIdentity *identity)
{
    return identity != NULL
        && identity->version == YOUTUBE_LITE_IDENTITY_CACHE_VERSION
        && youtube_api_token_safe(identity->api_key, false)
        && youtube_api_token_safe(identity->client_version, true)
        && youtube_header_value_safe(identity->visitor);
}

/* What the cached identity depends on in the jar: the signed-in account
   (the SAPISID identity) and the visitor cookie that VISITOR_DATA names.
   Not the whole jar: the provider and the resolver each rewrite PREF and
   SOCS with their own language, and other sites' cookies change all the
   time, so a whole-jar fingerprint missed on every play on a non-English
   system (review 1109 pass 2, YT-01). Clearing cookies drops the state. */
static TilefinchRequestContext lite_supplemental_context(
    const char *page_url, const char *endpoint);

static uint64_t lite_identity_binding(BrowserSession *session)
{
    uint64_t hash = UINT64_C(14695981039346656037);
    uint64_t login = youtube_lite_session_login_identity(session);
    for (size_t i = 0; i < sizeof(login); i++)
        hash = (hash ^ (unsigned char) (login >> (i * 8u)))
            * UINT64_C(1099511628211);
    const char *origin = "https://m.youtube.com/";
    TilefinchRequestContext context = lite_supplemental_context(origin, origin);
    context.initiator_url = origin;
    const char *visitor = NULL;
    size_t visitor_length = 0;
    hash = (hash ^ 0xffu) * UINT64_C(1099511628211);
    if (browser_session_cookie_value_context(
            session, &context, "VISITOR_INFO1_LIVE", &visitor,
            &visitor_length) && visitor != NULL) {
        for (size_t i = 0; i < visitor_length; i++)
            hash = (hash ^ (unsigned char) visitor[i])
                * UINT64_C(1099511628211);
    }
    return hash;
}

static bool lite_identity_state_get(
    BrowserSession *session, YoutubeLiteIdentity *identity)
{
    size_t length = 0;
    uint64_t now_ns = tilefinch_platform_monotonic_time_ns();
    return session != NULL
        && browser_session_site_adapter_state_get_bound(
               session, YOUTUBE_LITE_IDENTITY_CACHE_KEY,
               identity, sizeof(*identity), &length, now_ns,
               YOUTUBE_LITE_IDENTITY_CACHE_MAX_AGE_NS,
               lite_identity_binding(session))
        && length == sizeof(*identity);
}

static bool lite_identity_state_put(
    BrowserSession *session, const YoutubeLiteIdentity *identity)
{
    return session != NULL
        && browser_session_site_adapter_state_put_bound(
            session, YOUTUBE_LITE_IDENTITY_CACHE_KEY,
            identity, sizeof(*identity),
            tilefinch_platform_monotonic_time_ns(),
            lite_identity_binding(session));
}

static bool lite_identity_cache_get(
    BrowserSession *session, YoutubeLiteIdentity *identity)
{
    return lite_identity_state_get(session, identity)
        && lite_identity_valid(identity);
}

/* A page load reads the identity without the account facts. When the
   cached entry holds the same identity with them, they are kept: the entry
   is bound to the same sign-in and visitor cookies, so they still hold. */
static bool lite_identity_cache_put(
    BrowserSession *session, const YoutubeLiteIdentity *identity)
{
    if (!lite_identity_valid(identity)) return false;
    YoutubeLiteIdentity merged = *identity, cached = {0};
    if (!merged.signed_in_mweb && lite_identity_cache_get(session, &cached)
        && cached.signed_in_mweb
        && strcmp(cached.api_key, merged.api_key) == 0
        && strcmp(cached.client_version, merged.client_version) == 0
        && strcmp(cached.visitor, merged.visitor) == 0
        && (!merged.page_id_known
            || strcmp(cached.page_id, merged.page_id) == 0)
        && (!merged.auth_user_known
            || (cached.auth_user_known
                && cached.auth_user == merged.auth_user))) {
        merged.signed_in_mweb = true;
        merged.auth_user = cached.auth_user;
        merged.auth_user_known = cached.auth_user_known;
        if (!merged.page_id_known) {
            memcpy(merged.page_id, cached.page_id, sizeof(merged.page_id));
            merged.page_id_known = cached.page_id_known;
        }
    }
    return lite_identity_state_put(session, &merged);
}

/* Drops the account facts of the cached identity, keeping the identity. */
static void lite_identity_cache_forget_account(BrowserSession *session)
{
    YoutubeLiteIdentity cached = {0};
    if (!lite_identity_cache_get(session, &cached) || !cached.signed_in_mweb)
        return;
    cached.signed_in_mweb = false;
    (void) lite_identity_state_put(session, &cached);
}

bool youtube_lite_resolver_identity_get(
    BrowserSession *session, YoutubeLiteResolverIdentity *identity)
{
    if (session == NULL || identity == NULL) return false;
    YoutubeLiteIdentity cached = {0};
    if (!lite_identity_state_get(session, &cached)
        || cached.version != YOUTUBE_LITE_IDENTITY_CACHE_VERSION
        || !youtube_api_token_safe(cached.api_key, false)
        || !youtube_header_value_safe(cached.visitor)) return false;
    snprintf(identity->api_key, sizeof(identity->api_key), "%s",
             cached.api_key);
    snprintf(identity->visitor, sizeof(identity->visitor), "%s",
             cached.visitor);
    return true;
}

static void lite_resolver_identity_cache_put(
    BrowserSession *session, const YoutubeLiteIdentity *identity)
{
    if (session == NULL || identity == NULL
        || !youtube_api_token_safe(identity->api_key, false)
        || !youtube_header_value_safe(identity->visitor)) return;
    (void) lite_identity_state_put(session, identity);
}

typedef enum {
    YOUTUBE_LITE_JOB_PRIMARY = 0,
    YOUTUBE_LITE_JOB_IDENTITY_API_KEY,
    YOUTUBE_LITE_JOB_DECODE,
    YOUTUBE_LITE_JOB_COMMENTS_PANEL,
    YOUTUBE_LITE_JOB_COMMENTS_MARKER,
    YOUTUBE_LITE_JOB_COMMENTS_COMMAND,
    YOUTUBE_LITE_JOB_COMMENTS_TOKEN,
    YOUTUBE_LITE_JOB_PREPARE,
    YOUTUBE_LITE_JOB_SUPPLEMENTAL,
    YOUTUBE_LITE_JOB_BUILD
} YoutubeLiteJobPhase;

typedef struct {
    char endpoint[512];
    char body[8192];
    char extra_headers[1536];
    char cookies[BROWSER_COOKIE_HEADER_CAPACITY];
    TilefinchRequestContext context;
    FetchRequest request;
} YoutubeLiteSupplementalRequest;

typedef struct {
    YoutubeLiteJobPhase phase;
    size_t offset;
    size_t limit;
    char token[YOUTUBE_LITE_CONTINUATION_LIMIT];
} YoutubeLiteCommentsScan;

/* Parsed facts only, never a retained HTML/JSON response. Shares the existing
   two-entry, Budget-owned adapter cache and its cookie/portal/expiry rules. */
#define YOUTUBE_LITE_WATCH_CACHE_ADAPTER "youtube-watch-facts-v5"
typedef struct {
    YoutubeLiteWatch watch;
    YoutubeLiteVideo videos[YOUTUBE_LITE_MAXIMUM_RESULTS];
    size_t video_count;
    YoutubeLiteIdentity identity;
    char token[YOUTUBE_LITE_CONTINUATION_LIMIT];
    unsigned language;
    bool comments_ready;
    TilefinchDateFormat date_format;
} YoutubeLiteWatchFacts;
_Static_assert(sizeof(YoutubeLiteWatchFacts) <= 28u * 1024u,
               "watch facts including chapters and watch-next must stay within 28 KiB");

struct YoutubeLiteLoadJob {
    Budget *budget;
    BrowserSession *session;
    FetchScheduler *scheduler;
    uint64_t request_id;
    YoutubeLiteRoute route;
    YoutubeLiteJobPhase phase;
    YoutubeLiteLoadStatus status;
    long timeout_ms;
    uint64_t started_us;
    uint64_t request_started_us;
    size_t maximum_source_bytes;
    bool supplemental_requested;
    bool supplemental_fetched;
    /* The link names a next page by its token (tilefinch_token). */
    bool continuation_page;
    bool channel_library;
    bool direct_continuation;
    bool fallback_attempted;
    bool identity_available;
    bool document_taken;
    bool signin_handoff;
    bool signin_headers_accepted;
    bool signin_user_activated, signin_initiator_opaque;
    char signin_origin[BROWSER_ORIGIN_LIMIT];
    bool compact_results;
    bool hide_channel_banners;
    bool watch_facts_reused;
    char url[TILEFINCH_URL_SERIALIZED_LIMIT];
    char fetch_url[YOUTUBE_LITE_FETCH_URL_CAPACITY];
    unsigned language;
    char supplemental_url[512];
    char error[256];
    FetchResult source;
    size_t primary_source_bytes;
    long primary_status_code;
    char primary_server[64];
    char primary_cf_mitigated[32];
    FetchResult *supplemental;
    char *decoded;
    size_t decoded_length;
    size_t decode_search_offset;
    /* A response without an ytInitialData marker leaves `decoded` NULL with
       nothing left to scan.  Latch the completed attempt so PREPARE cannot
       hand the job back to DECODE forever. */
    bool decode_attempted;
    YoutubePageDataDecoder decoder;
    size_t fact_scan_offset;
    size_t fact_scan_limit;
    YoutubeLiteCommentsScan comments_scan;
    YoutubeLiteIdentity identity;
    uint64_t chooser_login;
    BrowserProviderChannel chooser_target;
    /* Bytes the decode, fact and comments scans have advanced over; the
       build counts its own walk (YoutubeLiteBuildWork.walked_bytes). */
    size_t walked_bytes;
    YoutubeLiteBuildWork *build;
    YoutubeLiteDocument document;
    YoutubeLiteLoadMetrics metrics;
};

/* A transform slice's work in bytes: how far it moved the decode, the fact
   and comments scans and the build's renderer and metadata walk, plus the
   HTML it emitted. Each counter only grows while its owner lives, so the
   difference across a slice counts every step taken in it, however many.
   Every pump bounds each of these, so the largest difference is a
   host-independent size for the largest slice. */
enum { LITE_SLICE_COUNTERS = 2 };

static void lite_slice_counters(const YoutubeLiteLoadJob *job,
                                size_t counters[LITE_SLICE_COUNTERS])
{
    counters[0] = job->walked_bytes;
    counters[1] = job->build != NULL
        ? job->build->walked_bytes + job->build->html.length : 0;
}

static size_t lite_slice_record_work(YoutubeLiteLoadJob *job,
                                   const size_t before[LITE_SLICE_COUNTERS])
{
    size_t after[LITE_SLICE_COUNTERS];
    lite_slice_counters(job, after);
    size_t work = 0;
    for (size_t at = 0; at < LITE_SLICE_COUNTERS; at++)
        if (after[at] > before[at]) work += after[at] - before[at];
    if (work > job->metrics.maximum_transform_slice_bytes)
        job->metrics.maximum_transform_slice_bytes = work;
    return work;
}

static void lite_load_release_unused_primary(YoutubeLiteLoadJob *job)
{
    if (job == NULL || job->route == YOUTUBE_LITE_ROUTE_WATCH
        || job->source.data == NULL) return;
    /* Home, search and channel builds consume only the bounded decoded
       initial-data buffer by this point. Keep response diagnostics and the
       logical source-byte metric in the job, but return the often-large raw
       HTML before cooperative HTML emission and DOM construction overlap. */
    fetch_result_destroy(&job->source);
}

static TilefinchRequestContext lite_primary_context(
    const char *page_url, const char *fetch_url)
{
    return (TilefinchRequestContext) {
        .target_url = fetch_url,
        .top_level_url = page_url,
        .method = "GET",
        .mode = TILEFINCH_REQUEST_MODE_NAVIGATE,
        .credentials = TILEFINCH_CREDENTIALS_INCLUDE,
        .destination = TILEFINCH_DESTINATION_DOCUMENT,
        .top_level_navigation = true,
        .user_activated = true
    };
}

static TilefinchRequestContext lite_supplemental_context(
    const char *page_url, const char *endpoint)
{
    return (TilefinchRequestContext) {
        .target_url = endpoint,
        .top_level_url = page_url,
        .method = "POST",
        .mode = TILEFINCH_REQUEST_MODE_CORS,
        .credentials = TILEFINCH_CREDENTIALS_INCLUDE,
        .destination = TILEFINCH_DESTINATION_FETCH
    };
}

#include "youtube_feed_authority.inc"

static BrowserProviderChannel lite_request_channel(BrowserSession *session,
                                                   const YoutubeLiteIdentity *identity)
{
    BrowserProviderChannel channel = {.auth_user = identity->auth_user};
    if (!session->provider_channel_switching) return channel;
    if (session->provider_channel.login != 0
        && session->provider_channel.login == youtube_lite_session_login_identity(session))
        return session->provider_channel;
    memcpy(channel.page_id, identity->page_id, sizeof(channel.page_id));
    return channel;
}

bool youtube_lite_commit_channel(BrowserSession *session,
                                  const BrowserProviderChannel *channel)
{
    if (session == NULL || !session->provider_channel_switching
        || channel == NULL || channel->login == 0
        || channel->login != youtube_lite_session_login_identity(session)) return false;
    session->provider_channel = *channel;
    browser_session_site_adapter_document_cache_clear(session);
    return true;
}

void youtube_lite_set_channel_switching(BrowserSession *session, bool enabled)
{
    if (session == NULL || session->provider_channel_switching == enabled) return;
    session->provider_channel_switching = enabled;
    session->provider_channel = (BrowserProviderChannel) {0};
    browser_session_site_adapter_state_remove(session, YOUTUBE_LITE_IDENTITY_CACHE_KEY);
    browser_session_site_adapter_document_cache_clear(session);
}

static bool lite_prepare_supplemental_request(
    BrowserSession *session, const char *page_url,
    const YoutubeLiteIdentity *cached_identity,
    const char *language, bool comments, const char *prepared_token,
    const BrowserProviderChannel *channel_probe,
    YoutubeLiteSupplementalRequest *prepared)
{
    if (prepared == NULL || language == NULL || language[0] == '\0')
        return false;
    memset(prepared, 0, sizeof(*prepared));
    const YoutubeLiteIdentity *identity = cached_identity;
    if (!lite_identity_valid(identity)) return false;
    YoutubeLiteRoute route = youtube_lite_route(page_url);
    bool channels = route == YOUTUBE_LITE_ROUTE_ACCOUNT_CHANNELS;
    bool private_browse = !comments && route != YOUTUBE_LITE_ROUTE_SEARCH
        && youtube_lite_session_signed_in(session);
    BrowserProviderChannel channel = {0};
    if (private_browse) channel = channel_probe != NULL
        ? *channel_probe : lite_request_channel(session, identity);
    if (channels && !private_browse) return false;
    char browse_id[YOUTUBE_ACCOUNT_ID_CAPACITY + 4u] = "\"FEhistory\"";
    bool library = private_browse && (channel.login != 0 || channel.page_id[0])
        && (route == YOUTUBE_LITE_ROUTE_PLAYLIST || route == YOUTUBE_LITE_ROUTE_PLAYLISTS);
    if (library && route == YOUTUBE_LITE_ROUTE_PLAYLISTS) {
        strcpy(browse_id, "\"FEplaylist_aggregation\"");
    } else if (library) {
        char id[YOUTUBE_ACCOUNT_ID_CAPACITY];
        if (!lite_query_value(page_url, "list", id, sizeof(id))
            || !lite_valid_account_id(id, false)) return false;
        int n = snprintf(browse_id, sizeof(browse_id), "\"VL%s\"", id);
        if (n <= 0 || (size_t) n >= sizeof(browse_id)) return false;
    }
    char token[YOUTUBE_LITE_CONTINUATION_LIMIT] = {0};
    if (comments) {
        if (prepared_token == NULL || prepared_token[0] == '\0') return false;
        snprintf(token, sizeof(token), "%s", prepared_token);
        char requested_token[YOUTUBE_LITE_CONTINUATION_LIMIT] = {0};
        if (lite_query_value(
                page_url, "tilefinch_token", requested_token,
                sizeof(requested_token))) {
            snprintf(token, sizeof(token), "%s", requested_token);
        }
    } else if (!lite_query_value(
                   page_url, "tilefinch_token", token, sizeof(token))
               && route != YOUTUBE_LITE_ROUTE_HISTORY && !channels && !library) {
        return false;
    }
    int endpoint_length = snprintf(
        prepared->endpoint, sizeof(prepared->endpoint),
        "https://m.youtube.com/youtubei/v1/%s?key=%s&prettyPrint=false",
        channels ? "account/accounts_list" : comments ? "next"
            : route == YOUTUBE_LITE_ROUTE_SEARCH ? "search" : "browse", identity->api_key);
    char token_json[YOUTUBE_LITE_CONTINUATION_LIMIT * 2u];
    char visitor_json[2048] = "\"\"";
    if (endpoint_length < 0
        || (size_t) endpoint_length >= sizeof(prepared->endpoint)
        || !lite_json_quote(token, token_json, sizeof(token_json))
        || (identity->visitor[0] != '\0'
            && !lite_json_quote(
                identity->visitor, visitor_json,
                sizeof(visitor_json)))) return false;
    /* A history page without a token is the first page of FEhistory. */
    int body_length = snprintf(
        prepared->body, sizeof(prepared->body),
        "{\"context\":{\"client\":{\"clientName\":\"MWEB\","
        "\"clientVersion\":\"%s\",\"hl\":\"%s\",\"gl\":\"US\","
        "\"visitorData\":%s}%s%s%s},\"%s\":%s}",
        identity->client_version, language, visitor_json,
        channel.page_id[0] ? ",\"user\":{\"onBehalfOfUser\":\"" : "",
        channel.page_id, channel.page_id[0] ? "\"}" : "",
        channels ? "requestType" : token[0] != '\0' ? "continuation" : "browseId",
        channels ? "\"ACCOUNTS_LIST_REQUEST_TYPE_CHANNEL_SWITCHER\","
                   "\"callCircumstance\":\"SWITCHING_USERS_FULL\""
            : token[0] != '\0' ? token_json : browse_id);
    int extra_length = snprintf(
        prepared->extra_headers, sizeof(prepared->extra_headers),
        "X-YouTube-Client-Name: 2\n"
        "X-YouTube-Client-Version: %s%s%s",
        identity->client_version,
        identity->visitor[0] == '\0' ? ""
            : "\nX-Goog-Visitor-Id: ",
        identity->visitor[0] == '\0' ? "" : identity->visitor);
    if (body_length < 0
        || (size_t) body_length >= sizeof(prepared->body)
        || extra_length < 0
        || (size_t) extra_length >= sizeof(prepared->extra_headers)) {
        return false;
    }
    prepared->context =
        lite_supplemental_context(page_url, prepared->endpoint);
    if (private_browse) {
        char authorization[96] = {0};
        prepared->context.initiator_url = "https://m.youtube.com/";
        bool authorized = (identity->auth_user_known || channel.login != 0)
            && lite_feed_authorization(session,
            &prepared->context, tilefinch_platform_wall_time_ns() / UINT64_C(1000000000),
            authorization, sizeof(authorization));
        int appended = authorized ? snprintf(prepared->extra_headers + extra_length,
            sizeof(prepared->extra_headers) - (size_t) extra_length,
            "\nAuthorization: %s\nX-Origin: https://m.youtube.com\nX-Goog-AuthUser: %u%s%s",
            authorization, channel.auth_user,
            channel.page_id[0] ? "\nX-Goog-PageId: " : "", channel.page_id) : -1;
        lite_secure_wipe(authorization, sizeof(authorization));
        if (appended < 0 || (size_t) appended >= sizeof(prepared->extra_headers) - (size_t) extra_length)
            return false;
    }
    (void) browser_session_cookie_header_context(
        session, &prepared->context, prepared->cookies,
        sizeof(prepared->cookies));
    prepared->request = (FetchRequest) {
        .method = "POST",
        .body = prepared->body,
        .body_length = (size_t) body_length,
        .content_type = "application/json",
        .extra_headers = prepared->extra_headers,
        .cookie = prepared->cookies,
        .accept = "application/json",
        .sec_fetch_dest = "empty",
        .sec_fetch_mode = "cors",
        .sec_fetch_site = "same-origin",
        .user_agent = YOUTUBE_LITE_MOBILE_UA,
        .credentials = FETCH_CREDENTIALS_INCLUDE,
        .credential_origin = prepared->endpoint,
        .initiator_url = "https://m.youtube.com/",
        .redirect_same_origin_only = true,
        .cookie_session = session,
        .cookie_context = &prepared->context
    };
    return true;
}

static void lite_load_job_fail(YoutubeLiteLoadJob *job,
                               const char *format, ...)
    __attribute__((format(printf, 2, 3)));
static void lite_load_job_fail(YoutubeLiteLoadJob *job,
                               const char *format, ...)
{
    if (job == NULL) return;
    va_list arguments;
    va_start(arguments, format);
    vsnprintf(job->error, sizeof(job->error), format, arguments);
    va_end(arguments);
    job->status = YOUTUBE_LITE_LOAD_FAILED;
}

static void lite_load_after_identity(YoutubeLiteLoadJob *job)
{
    job->identity_available = lite_identity_valid(&job->identity);
    if (job->identity_available) {
        (void) lite_identity_cache_put(job->session, &job->identity);
    } else {
        /* The resolver only requires the API key and optional visitor id;
           retain that useful subset without rescanning the response. */
        lite_resolver_identity_cache_put(job->session, &job->identity);
    }
    bool search_continuation =
        job->route != YOUTUBE_LITE_ROUTE_WATCH
        && job->supplemental_requested;
    job->phase = (job->route != YOUTUBE_LITE_ROUTE_HOME
                   || lite_topics_requested(job->url))
            && !search_continuation
        ? YOUTUBE_LITE_JOB_DECODE : YOUTUBE_LITE_JOB_PREPARE;
    job->fact_scan_offset = 0;
    job->fact_scan_limit = 0;
}

static bool lite_load_identity_pump(YoutubeLiteLoadJob *job)
{
    if (job == NULL || job->source.data == NULL) return false;
    if (job->phase != YOUTUBE_LITE_JOB_IDENTITY_API_KEY) return false;
    size_t start = job->fact_scan_offset;
    /* Search and watch pages do not need the account index to proceed. */
    bool done = lite_bootstrap_scan_pump(job->source.data, job->source.length,
        &job->fact_scan_offset,
        job->route != YOUTUBE_LITE_ROUTE_SEARCH
            && job->route != YOUTUBE_LITE_ROUTE_WATCH,
        &job->identity, NULL, job->session->provider_channel_switching);
    job->walked_bytes += job->fact_scan_offset - start;
    if (done) lite_load_after_identity(job);
    return true;
}

static void lite_load_after_decode(YoutubeLiteLoadJob *job)
{
    job->fact_scan_offset = 0;
    job->fact_scan_limit = job->decoded_length;
    job->comments_scan = (YoutubeLiteCommentsScan) {
        .phase = YOUTUBE_LITE_JOB_COMMENTS_PANEL,
        .limit = job->decoded_length
    };
    job->phase = job->supplemental_requested
            && job->route == YOUTUBE_LITE_ROUTE_WATCH
            && job->decoded != NULL
        ? YOUTUBE_LITE_JOB_COMMENTS_PANEL : YOUTUBE_LITE_JOB_PREPARE;
}

static bool lite_comments_scan_pump(
    const char *decoded, size_t decoded_length, YoutubeLiteCommentsScan *scan)
{
    enum {
        COMMENTS_COMMAND_WINDOW = 256u * 1024u,
        COMMENTS_TOKEN_WINDOW = 16u * 1024u
    };
    if (scan == NULL || decoded == NULL) return false;
    YoutubeLiteScanStatus status = YOUTUBE_LITE_SCAN_EXHAUSTED;
    size_t found = 0;
    switch (scan->phase) {
    case YOUTUBE_LITE_JOB_COMMENTS_PANEL:
        status = lite_bytes_scan_pump(
            decoded, decoded_length, scan->limit,
            "\"engagementPanels\"", &scan->offset, &found);
        if (status == YOUTUBE_LITE_SCAN_FOUND) {
            scan->phase = YOUTUBE_LITE_JOB_COMMENTS_MARKER;
            scan->limit = decoded_length;
        }
        break;
    case YOUTUBE_LITE_JOB_COMMENTS_MARKER:
        status = lite_bytes_scan_pump(
            decoded, decoded_length, scan->limit,
            "engagement-panel-comments-section",
            &scan->offset, &found);
        if (status == YOUTUBE_LITE_SCAN_FOUND) {
            scan->phase = YOUTUBE_LITE_JOB_COMMENTS_COMMAND;
            scan->limit = scan->offset
                    > SIZE_MAX - COMMENTS_COMMAND_WINDOW
                ? decoded_length
                : scan->offset + COMMENTS_COMMAND_WINDOW;
            if (scan->limit > decoded_length)
                scan->limit = decoded_length;
        }
        break;
    case YOUTUBE_LITE_JOB_COMMENTS_COMMAND:
        status = lite_bytes_scan_pump(
            decoded, decoded_length, scan->limit,
            "\"continuationCommand\"",
            &scan->offset, &found);
        if (status == YOUTUBE_LITE_SCAN_FOUND) {
            scan->phase = YOUTUBE_LITE_JOB_COMMENTS_TOKEN;
            scan->limit = scan->offset
                    > SIZE_MAX - COMMENTS_TOKEN_WINDOW
                ? decoded_length
                : scan->offset + COMMENTS_TOKEN_WINDOW;
            if (scan->limit > decoded_length)
                scan->limit = decoded_length;
        }
        break;
    case YOUTUBE_LITE_JOB_COMMENTS_TOKEN:
        status = lite_json_key_string_scan_pump(
            decoded, decoded_length, scan->limit,
            "token", &scan->offset, scan->token, sizeof(scan->token));
        if (status == YOUTUBE_LITE_SCAN_FOUND) {
            scan->phase = YOUTUBE_LITE_JOB_PREPARE;
        }
        break;
    default:
        return false;
    }
    if (status == YOUTUBE_LITE_SCAN_EXHAUSTED)
        scan->phase = YOUTUBE_LITE_JOB_PREPARE;
    return true;
}

static bool lite_load_comments_scan_pump(YoutubeLiteLoadJob *job)
{
    size_t offset = job->comments_scan.offset;
    bool advanced = lite_comments_scan_pump(
        job->decoded, job->decoded_length, &job->comments_scan);
    if (job->comments_scan.offset > offset)
        job->walked_bytes += job->comments_scan.offset - offset;
    return advanced;
}

static bool lite_load_decode_pump(YoutubeLiteLoadJob *job)
{
    enum { TRANSFORM_BYTES_PER_PUMP = 16u * 1024u };
    if (job == NULL || job->source.data == NULL) return false;
    const char *source = job->source.data;
    size_t length = job->source.length;
    if (job->decoded == NULL) {
        size_t from = job->decode_search_offset;
        size_t stop = length - from > TRANSFORM_BYTES_PER_PUMP
            ? from + TRANSFORM_BYTES_PER_PUMP : length;
        YoutubePageDataSite site;
        bool found = youtube_page_data_find(source, length, &from, stop,
            YOUTUBE_PAGE_DATA_INITIAL, &site);
        job->walked_bytes += from - job->decode_search_offset;
        job->decode_search_offset = from;
        if (!found) {
            if (stop == length) {
                job->decode_attempted = true;
                lite_load_after_decode(job);
            }
            return true;
        }
        size_t capacity = youtube_page_data_capacity(&site, length);
        job->decoded = budget_malloc_category(
            job->budget, BUDGET_CATEGORY_RESOURCE, capacity);
        if (job->decoded == NULL) return false;
        youtube_page_data_decoder_init(&job->decoder, &site);
    }
    size_t input = job->decoder.input;
    size_t stop = length - input > TRANSFORM_BYTES_PER_PUMP
        ? input + TRANSFORM_BYTES_PER_PUMP : length;
    YoutubePageDataStatus status = youtube_page_data_decode(
        &job->decoder, source, length, stop, job->decoded,
        youtube_page_data_capacity(&job->decoder.site, length),
        &job->decoded_length);
    job->walked_bytes += job->decoder.input - input;
    if (status == YOUTUBE_PAGE_DATA_FAILED) return false;
    if (status == YOUTUBE_PAGE_DATA_DONE) {
        /* The buffer was sized to the rest of the page; the decoded JSON is
           smaller (the mobile carrier is a hex-escaped string). Nothing
           points into it yet, so give the difference back. */
        char *trimmed = job->decoded_length < SIZE_MAX
            ? budget_realloc_category(
                  job->budget, BUDGET_CATEGORY_RESOURCE, job->decoded,
                  job->decoded_length + 1u)
            : NULL;
        if (trimmed != NULL) job->decoded = trimmed;
        job->decode_attempted = true;
        lite_load_after_decode(job);
    }
    return true;
}

static long lite_load_remaining_timeout_ms(const YoutubeLiteLoadJob *job)
{
    long remaining_ms = job->timeout_ms;
    uint64_t now_us = tilefinch_platform_monotonic_time_us();
    if (now_us < job->started_us) return remaining_ms;
    uint64_t elapsed_ms = (now_us - job->started_us) / UINT64_C(1000);
    if (elapsed_ms >= (uint64_t) job->timeout_ms) return 0;
    return remaining_ms - (long) elapsed_ms;
}

static TilefinchRequestContext lite_load_primary_context(const YoutubeLiteLoadJob *job)
{
    TilefinchRequestContext context = lite_primary_context(job->url, job->fetch_url);
    if (job->signin_handoff) {
        context.initiator_url = job->signin_origin[0] != '\0' ? job->signin_origin : NULL;
        context.top_level_url = context.initiator_url != NULL ? context.initiator_url : job->url;
        context.initiator_opaque = job->signin_initiator_opaque;
        context.user_activated = job->signin_user_activated;
    }
    return context;
}

static bool lite_signin_headers(void *opaque, const FetchResult *metadata)
{
    YoutubeLiteLoadJob *job = opaque;
    TilefinchUrl final;
    const char *url = metadata->effective_url[0] != '\0'
        ? metadata->effective_url : job->fetch_url;
    /* Cookie effects obey ordinary response authority even when a further
       account step prevents completion. Receipt still is not authentication. */
    TilefinchRequestContext context = lite_load_primary_context(job);
    lite_accept_cookies(job->session, &context, metadata, job->fetch_url);
    job->metrics.handoff_http_status = metadata->status_code;
    job->metrics.handoff_service_origin = tilefinch_url_parse(url, &final)
        && final.scheme == TILEFINCH_URL_SCHEME_HTTPS && lite_youtube_host(&final);
    if (metadata->status_code >= 200 && metadata->status_code < 300
        && job->metrics.handoff_service_origin) {
        job->signin_headers_accepted = true;
    }
    /* A header receipt is not authentication. The native feed verifies it.
       Never retain or execute the redirected full application body. */
    return false;
}

static bool lite_signin_body(void *opaque, const unsigned char *data, size_t length)
{
    (void) opaque; (void) data; (void) length;
    return false; /* Header-only contract even if a transport misorders delivery. */
}

static bool lite_load_enqueue_primary(YoutubeLiteLoadJob *job)
{
    TilefinchRequestContext context =
        lite_load_primary_context(job);
    char cookies[BROWSER_COOKIE_HEADER_CAPACITY] = {0};
    (void) browser_session_cookie_header_context(
        job->session, &context, cookies, sizeof(cookies));
    FetchRequest request = {
        .method = "GET",
        .cache_mode = job->signin_handoff ? FETCH_CACHE_NO_STORE : FETCH_CACHE_DEFAULT,
        .cookie = cookies,
        .accept = "text/html,application/xhtml+xml,application/xml;q=0.9,"
                  "*/*;q=0.8",
        .sec_fetch_dest = "document",
        .sec_fetch_mode = "navigate",
        .sec_fetch_site = job->signin_handoff ? tilefinch_request_fetch_site(&context) : "none",
        .sec_fetch_user = context.user_activated,
        .upgrade_insecure_requests = true,
        .user_agent = YOUTUBE_LITE_MOBILE_UA,
        .credentials = FETCH_CREDENTIALS_INCLUDE,
        .credential_origin = job->fetch_url,
        .initiator_url = job->signin_handoff ? context.initiator_url : job->fetch_url,
        .cookie_session = job->session,
        .cookie_context = &context
    };
    long remaining_ms = lite_load_remaining_timeout_ms(job);
    if (remaining_ms <= 0) return false;
    uint64_t request_started_us = tilefinch_platform_monotonic_time_us();
    FetchStreamOptions stream = {
        .on_headers = lite_signin_headers, .on_body = lite_signin_body, .opaque = job};
    job->request_id = job->signin_handoff
        ? fetch_scheduler_enqueue_stream(job->scheduler, job->fetch_url, &request,
            64u * 1024u, remaining_ms, &stream)
        : fetch_scheduler_enqueue(job->scheduler, job->fetch_url, &request,
            job->maximum_source_bytes, remaining_ms);
    if (job->request_id == 0) return false;
    job->request_started_us = request_started_us;
    job->phase = YOUTUBE_LITE_JOB_PRIMARY;
    job->metrics.requests_started++;
    return true;
}

static bool lite_load_enqueue_supplemental(YoutubeLiteLoadJob *job);

static bool lite_document_cacheable(
    YoutubeLiteRoute route, const char *url)
{
    if (route == YOUTUBE_LITE_ROUTE_HOME) return true;
    char token[YOUTUBE_LITE_CONTINUATION_LIMIT] = {0};
    return route == YOUTUBE_LITE_ROUTE_SEARCH
        && !lite_query_value(
            url, "tilefinch_token", token, sizeof(token));
}

static uint32_t lite_document_cache_variant(const YoutubeLiteLoadJob *job)
{
    /* Controls and provider metadata can be in different languages. */
    return (uint32_t)job->compact_results | (job->language << 8u)
        | (tilefinch_ui_translation_bound_language() << 1u);
}

static void lite_apply_preference_cookies(YoutubeLiteLoadJob *job)
{
    if (job == NULL || job->session == NULL || job->fetch_url[0] == '\0')
        return;
    char preference_cookie[64];
    int preference_length = snprintf(
        preference_cookie, sizeof(preference_cookie),
        "PREF=hl=%s&tz=UTC; Domain=.youtube.com; Path=/", lite_language_code(job->language));
    if (preference_length > 0
        && (size_t) preference_length < sizeof(preference_cookie)) {
        (void) browser_session_cookie_set(
            job->session, job->fetch_url, preference_cookie);
    }
    (void) browser_session_cookie_set(
        job->session, job->fetch_url,
        "SOCS=CAI; Domain=.youtube.com; Path=/; Secure");
}

static bool lite_document_cache_get(YoutubeLiteLoadJob *job)
{
    if (job == NULL
        || !lite_document_cacheable(job->route, job->url)) return false;
    BrowserSiteAdapterDocumentCacheView cached = {0};
    TilefinchRequestContext authority =
        lite_primary_context(job->url, job->fetch_url);
    if (!browser_session_site_adapter_document_cache_get(
            job->session, YOUTUBE_LITE_DOCUMENT_CACHE_ADAPTER, job->url,
            lite_document_cache_variant(job),
            &authority,
            tilefinch_platform_monotonic_time_ns(),
            YOUTUBE_LITE_DOCUMENT_CACHE_MAX_AGE_NS, &cached)
        || cached.data == NULL || cached.length == 0
        || cached.length > YOUTUBE_LITE_MAXIMUM_HTML_BYTES
        || cached.length == SIZE_MAX) return false;
    char *html = budget_malloc_category(
        job->budget, BUDGET_CATEGORY_RESOURCE, cached.length + 1u);
    if (html == NULL) return false;
    memcpy(html, cached.data, cached.length);
    html[cached.length] = '\0';
    job->document = (YoutubeLiteDocument) {
        .budget = job->budget,
        .html = html,
        .html_length = cached.length,
        .source_bytes = cached.source_bytes,
        .result_count = cached.result_count,
        .route = job->route,
        .status_code = cached.status_code
    };
    snprintf(job->document.server, sizeof(job->document.server), "%s",
             cached.server == NULL ? "" : cached.server);
    snprintf(
        job->document.cf_mitigated, sizeof(job->document.cf_mitigated),
        "%s", cached.cf_mitigated == NULL ? "" : cached.cf_mitigated);
    job->metrics.document_cache_hits++;
    job->status = YOUTUBE_LITE_LOAD_SUCCEEDED;
    return true;
}

static void lite_document_cache_store(YoutubeLiteLoadJob *job)
{
    if (job != NULL && job->document.playlist != NULL) {
        TilefinchRequestContext authority = lite_primary_context(job->url, job->fetch_url);
        (void) browser_session_site_adapter_document_cache_put(job->session,
            YOUTUBE_LITE_PLAYLIST_CACHE_ADAPTER, job->url, 0, &authority,
            (const char *) job->document.playlist, sizeof(*job->document.playlist),
            job->document.source_bytes, job->document.result_count,
            job->document.status_code, job->document.server, job->document.cf_mitigated,
            tilefinch_platform_monotonic_time_ns());
    }
    if (job == NULL || job->document.html == NULL
        || !lite_document_cacheable(job->route, job->url)) return;
    /* A provider response may refresh PREF/SOCS attributes. Normalize them to
       the exact state the next provider request establishes before binding
       the cached document to the cookie jar, otherwise a harmless expiry
       change makes the new entry miss immediately. */
    lite_apply_preference_cookies(job);
    TilefinchRequestContext authority =
        lite_primary_context(job->url, job->fetch_url);
    if (browser_session_site_adapter_document_cache_put(
            job->session, YOUTUBE_LITE_DOCUMENT_CACHE_ADAPTER, job->url,
            lite_document_cache_variant(job),
            &authority,
            job->document.html, job->document.html_length,
            job->document.source_bytes, job->document.result_count,
            job->document.status_code, job->document.server,
            job->document.cf_mitigated,
            tilefinch_platform_monotonic_time_ns())) {
        job->metrics.document_cache_stores++;
    }
}

bool youtube_lite_playlist_selection(const char *url, size_t *index, bool *all)
{
    char value[16];
    if (!index || !all || !youtube_watch_url_supported(url)
        || !lite_query_value(url, "tilefinch_queue", value, sizeof(value))) return false;
    *all = strcmp(value, "all") == 0;
    *index = 0;
    if (*all) return true;
    char *end; unsigned long n = strtoul(value, &end, 10);
    if (!value[0] || *end || n >= YOUTUBE_LITE_MAXIMUM_RESULTS) return false;
    *index = n;
    return true;
}

bool youtube_lite_playlist_root_url(const char *url, char *output, size_t capacity)
{
    char id[YOUTUBE_ACCOUNT_ID_CAPACITY];
    if (!output || !capacity || youtube_lite_route(url) != YOUTUBE_LITE_ROUTE_PLAYLIST
        || !lite_query_value(url, "list", id, sizeof(id)) || !lite_valid_account_id(id, false)) return false;
    int n = snprintf(output, capacity, "https://www.youtube.com/playlist?list=%s", id);
    return n > 0 && (size_t) n < capacity;
}

bool youtube_lite_copy_playlist(BrowserSession *session, const char *url, YoutubePlaylistPage *page)
{
    char fetch_url[YOUTUBE_LITE_FETCH_URL_CAPACITY];
    if (!session || !page || youtube_lite_route(url) != YOUTUBE_LITE_ROUTE_PLAYLIST
        || !lite_fetch_url(url, YOUTUBE_LITE_ROUTE_PLAYLIST, fetch_url)) return false;
    TilefinchRequestContext authority = lite_primary_context(url, fetch_url);
    BrowserSiteAdapterDocumentCacheView cached = {0};
    if (!browser_session_site_adapter_document_cache_get(session, YOUTUBE_LITE_PLAYLIST_CACHE_ADAPTER,
            url, 0, &authority, tilefinch_platform_monotonic_time_ns(),
            YOUTUBE_LITE_DOCUMENT_CACHE_MAX_AGE_NS, &cached)
        || cached.length != sizeof(*page)) return false;
    memcpy(page, cached.data, sizeof(*page));
    return page->count <= YOUTUBE_LITE_MAXIMUM_RESULTS;
}

void youtube_lite_forget_playlist_page(BrowserSession *session, const char *url)
{
    if (session == NULL || youtube_lite_route(url) != YOUTUBE_LITE_ROUTE_PLAYLIST) return;
    /* Playlist routes never enter the document cache (see
       lite_document_cacheable), so their facts are the only entry. */
    browser_session_site_adapter_document_cache_remove(session, YOUTUBE_LITE_PLAYLIST_CACHE_ADAPTER, url);
}

size_t youtube_lite_copy_chapters(BrowserSession *session, const char *url,
                                 MediaChapter *chapters, size_t capacity)
{
    char fetch_url[YOUTUBE_LITE_FETCH_URL_CAPACITY];
    if (session == NULL || chapters == NULL || capacity == 0
        || !lite_fetch_url(url, YOUTUBE_LITE_ROUTE_WATCH, fetch_url)) return 0;
    BrowserSiteAdapterDocumentCacheView cached = {0};
    TilefinchRequestContext authority = lite_primary_context(url, fetch_url);
    if (!browser_session_site_adapter_document_cache_get(session,
            YOUTUBE_LITE_WATCH_CACHE_ADAPTER, fetch_url, 0, &authority,
            tilefinch_platform_monotonic_time_ns(),
            YOUTUBE_LITE_DOCUMENT_CACHE_MAX_AGE_NS, &cached)
        || cached.length != sizeof(YoutubeLiteWatchFacts)) return 0;
    const YoutubeLiteWatchFacts *facts = (const void *) cached.data;
    if (facts->language != lite_metadata_language(session)) return 0;
    size_t count = facts->watch.chapter_count;
    if (count > MEDIA_CHAPTER_LIMIT) return 0;
    if (count > capacity) count = capacity;
    memcpy(chapters, facts->watch.chapters, count * sizeof(*chapters));
    return count;
}

static bool lite_watch_facts_get(YoutubeLiteLoadJob *job)
{
    /* Normal details emits the same bounded watch facts and watch-next
       entries as the original build. Back must not fetch the raw watch
       response again merely to return from a disclosure. */
    if (job->route != YOUTUBE_LITE_ROUTE_WATCH) return false;
    BrowserSiteAdapterDocumentCacheView cached = {0};
    TilefinchRequestContext authority =
        lite_primary_context(job->url, job->fetch_url);
    if (!browser_session_site_adapter_document_cache_get(
            job->session, YOUTUBE_LITE_WATCH_CACHE_ADAPTER, job->fetch_url,
            0, &authority, tilefinch_platform_monotonic_time_ns(),
            YOUTUBE_LITE_DOCUMENT_CACHE_MAX_AGE_NS, &cached)
        || cached.length != sizeof(YoutubeLiteWatchFacts)
        || cached.source_bytes > job->maximum_source_bytes) return false;
    const YoutubeLiteWatchFacts *facts = (const void *) cached.data;
    if (facts->video_count > YOUTUBE_LITE_MAXIMUM_RESULTS
        || facts->language != job->language
        || facts->date_format != tilefinch_platform_preferred_date_format()
        || (job->supplemental_requested && !facts->comments_ready)) return false;
    job->build = lite_build_work_create(job->budget, job->url, NULL, 0,
        cached.source_bytes, NULL, 0, NULL, 0, job->compact_results, true,
        job->error, sizeof(job->error));
    if (job->build == NULL) {
        job->error[0] = '\0';
        return false;
    }
    job->build->watch = facts->watch;
    job->build->signed_in = youtube_lite_session_signed_in(job->session);
    job->build->html.channel_switching = job->session->provider_channel_switching;
    if (!job->build->description_requested) {
        memcpy(job->build->videos, facts->videos, sizeof(facts->videos));
        job->build->video_count = facts->video_count;
    }
    job->identity = facts->identity;
    job->identity_available = lite_identity_valid(&job->identity);
    memcpy(job->comments_scan.token, facts->token, sizeof(facts->token));
    job->primary_source_bytes = cached.source_bytes;
    job->primary_status_code = cached.status_code;
    snprintf(job->primary_server, sizeof(job->primary_server), "%s", cached.server);
    snprintf(job->primary_cf_mitigated, sizeof(job->primary_cf_mitigated),
             "%s", cached.cf_mitigated);
    job->watch_facts_reused = true;
    job->metrics.document_cache_hits++;
    job->phase = job->supplemental_requested
        ? YOUTUBE_LITE_JOB_PREPARE : YOUTUBE_LITE_JOB_BUILD;
    lite_build_begin_emission(job->build);
    return true;
}

static void lite_watch_facts_store(YoutubeLiteLoadJob *job)
{
    if (job->route != YOUTUBE_LITE_ROUTE_WATCH || job->watch_facts_reused
        || job->build == NULL || job->build->description_requested
        || !job->build->watch_details_found
        || job->primary_status_code < 200 || job->primary_status_code >= 300
        || job->primary_cf_mitigated[0] != '\0') return;
    YoutubeLiteWatchFacts *facts = budget_calloc_category(
        job->budget, BUDGET_CATEGORY_RESOURCE, 1, sizeof(*facts));
    if (facts == NULL) return; /* Optional reuse must never prevent opening. */
    facts->watch = job->build->watch;
    facts->video_count = job->build->video_count;
    memcpy(facts->videos, job->build->videos,
           facts->video_count * sizeof(facts->videos[0]));
    facts->identity = job->identity;
    facts->date_format = tilefinch_platform_preferred_date_format();
    facts->comments_ready = job->comments_scan.phase == YOUTUBE_LITE_JOB_PREPARE;
    memcpy(facts->token, job->comments_scan.token, sizeof(facts->token));
    facts->language = job->language;
    lite_apply_preference_cookies(job);
    TilefinchRequestContext authority = lite_primary_context(job->url, job->fetch_url);
    if (browser_session_site_adapter_document_cache_put(job->session,
            YOUTUBE_LITE_WATCH_CACHE_ADAPTER, job->fetch_url, 0, &authority,
            facts, sizeof(*facts), job->primary_source_bytes, facts->video_count,
            job->primary_status_code, job->primary_server, job->primary_cf_mitigated,
            tilefinch_platform_monotonic_time_ns()))
        job->metrics.document_cache_stores++;
    budget_free(job->budget, facts);
}

static bool lite_feed_authenticated(const YoutubeLiteSpan *context);
#include "youtube_channel_picker.inc"

YoutubeLiteLoadJob *youtube_lite_load_begin_navigation(
    Budget *budget, BrowserSession *session, const char *url,
    bool compact_results, bool hide_channel_banners,
    size_t maximum_source_bytes, long timeout_ms,
    const char *initiator, bool user_activated, char *error, size_t error_size)
{
    if (error != NULL && error_size != 0) error[0] = '\0';
    YoutubeLiteRoute route = youtube_lite_route(url);
    if (budget == NULL || session == NULL || url == NULL
        || route == YOUTUBE_LITE_ROUTE_NONE || maximum_source_bytes == 0
        || timeout_ms <= 0
        || strlen(url) >= TILEFINCH_URL_SERIALIZED_LIMIT) {
        youtube_error(error, error_size, "invalid YouTube lite load");
        return NULL;
    }
    if (maximum_source_bytes > YOUTUBE_LITE_MAXIMUM_SOURCE_BYTES)
        maximum_source_bytes = YOUTUBE_LITE_MAXIMUM_SOURCE_BYTES;
    YoutubeLiteLoadJob *job = budget_calloc_category(
        budget, BUDGET_CATEGORY_RESOURCE, 1, sizeof(*job));
    if (job == NULL) {
        youtube_error(error, error_size,
                   "YouTube lightweight load exceeded its memory bound");
        return NULL;
    }
    job->budget = budget;
    job->session = session;
    job->route = route;
    job->phase = YOUTUBE_LITE_JOB_PRIMARY;
    job->status = YOUTUBE_LITE_LOAD_PENDING;
    job->timeout_ms = timeout_ms;
    job->maximum_source_bytes = maximum_source_bytes;
    job->compact_results = compact_results;
    job->hide_channel_banners = hide_channel_banners;
    job->started_us = tilefinch_platform_monotonic_time_us();
    job->source.budget = budget;
    job->signin_handoff = youtube_lite_signin_handoff_url(url);
    if (job->signin_handoff) {
        job->signin_user_activated = user_activated;
        job->signin_initiator_opaque = initiator != NULL && initiator[0] != '\0'
            && !tilefinch_url_origin(initiator, job->signin_origin, sizeof(job->signin_origin));
    }
    /* Everything after this works from the canonical link. */
    char canonical[TILEFINCH_URL_SERIALIZED_LIMIT];
    snprintf(job->url, sizeof(job->url), "%s",
             lite_canonical_url(url, canonical, sizeof(canonical)));
    url = job->url;
    job->language = lite_metadata_language(session);
    if (route == YOUTUBE_LITE_ROUTE_ACCOUNT_CHANNELS) {
        job->chooser_login = youtube_lite_session_login_identity(session);
        if (!session->provider_channel_switching) {
            /* Still handle a saved/stale picker URL natively, without
               requesting the channel list or restoring its selection. */
            (void) lite_channels_document(job, NULL, NULL);
            return job;
        }
        if (!job->chooser_login || !lite_channel_pick(job, initiator, user_activated)) {
            (void) lite_channels_document(job, NULL, !job->chooser_login
                ? "{{Sign in to use this action.}}"
                : "{{Not confirmed. Select again to retry.}}");
            return job;
        }
    }
    if (!youtube_lite_navigation_requires_network(url)
        || (route == YOUTUBE_LITE_ROUTE_HISTORY && !youtube_lite_session_signed_in(session))) {
        /* The search form is local. Optional discovery gets a separate idle
           job after first paint; it must not delay entering a query. A
           signed-out history page only points to sign-in. */
        if (!lite_build_document_with_comments_decoded(
                budget, url, NULL, 0, NULL, 0,
                &job->document, error, error_size, NULL, 0,
                youtube_lite_session_signed_in(session), session->provider_channel_switching)) {
            youtube_lite_load_destroy(job);
            return NULL;
        }
        job->status = YOUTUBE_LITE_LOAD_SUCCEEDED;
        return job;
    }
    if (!lite_fetch_url(url, route, job->fetch_url)) {
        youtube_error(error, error_size, "invalid YouTube search query");
        youtube_lite_load_destroy(job);
        return NULL;
    }
    if (session->provider_channel_switching &&
        (route == YOUTUBE_LITE_ROUTE_PLAYLIST || route == YOUTUBE_LITE_ROUTE_PLAYLISTS)) {
        YoutubeLiteIdentity cached = {0};
        (void) lite_identity_cache_get(session, &cached);
        BrowserProviderChannel scope = lite_request_channel(session, &cached);
        job->channel_library = scope.login != 0 || scope.page_id[0] != '\0';
        /* The unscoped HTML landing page could be the default channel's
           library. Fetch only bootstrap facts and use a scoped browse. */
        if (job->channel_library) strcpy(job->fetch_url, "https://m.youtube.com/");
    }
    if (!job->signin_handoff && route != YOUTUBE_LITE_ROUTE_ACCOUNT_CHANNELS)
        lite_apply_preference_cookies(job);
    job->supplemental_requested =
        route == YOUTUBE_LITE_ROUTE_WATCH
        && lite_comments_view_requested(url);
    char search_token[YOUTUBE_LITE_CONTINUATION_LIMIT] = {0};
    /* History is read from the signed browse API, never the page: the
       page supplies the identity and account index that sign the request. */
    job->supplemental_requested =
        job->supplemental_requested || route == YOUTUBE_LITE_ROUTE_HISTORY
        || route == YOUTUBE_LITE_ROUTE_ACCOUNT_CHANNELS || job->channel_library ||
        ((route == YOUTUBE_LITE_ROUTE_SEARCH || route == YOUTUBE_LITE_ROUTE_CHANNEL
            || route == YOUTUBE_LITE_ROUTE_PLAYLIST || route == YOUTUBE_LITE_ROUTE_PLAYLISTS)
         && lite_query_value(
             url, "tilefinch_token", search_token, sizeof(search_token)));
    char token_probe[2];
    job->continuation_page =
        job->channel_library || ((route == YOUTUBE_LITE_ROUTE_SEARCH || route == YOUTUBE_LITE_ROUTE_CHANNEL
            || route == YOUTUBE_LITE_ROUTE_PLAYLIST || route == YOUTUBE_LITE_ROUTE_PLAYLISTS)
        && lite_query_value_bounded(url, "tilefinch_token", token_probe,
                                    sizeof(token_probe), true)
        && token_probe[0] != '\0');
    if (!job->signin_handoff && lite_document_cache_get(job)) return job;
    bool reused_watch = !job->signin_handoff && lite_watch_facts_get(job);
    if (reused_watch && !job->supplemental_requested) return job;
    size_t reservation = maximum_source_bytes;
    if (reservation < LITE_SUPPLEMENTAL_LIMIT(route))
        reservation = LITE_SUPPLEMENTAL_LIMIT(route);
    char scheduler_error[96] = {0};
    job->scheduler = fetch_scheduler_create_ex(
        budget, 1, reservation, scheduler_error, sizeof(scheduler_error));
    if (job->scheduler == NULL) {
        char detail[160];
        snprintf(detail, sizeof(detail), "YouTube network startup failed: %s",
                 scheduler_error[0] == '\0'
                     ? "scheduler unavailable" : scheduler_error);
        youtube_error(error, error_size, "%s", detail);
        youtube_lite_load_destroy(job);
        return NULL;
    }
    /* HTML/API parsing, identity caching and supplemental-request policy stay
       in the cooperative provider job. On PSP only the already-authorized
       hop's DNS/TLS/body production moves to the bounded transport worker. */
    (void) fetch_scheduler_enable_background_transport(
        job->scheduler, true);
    if (reused_watch) {
        /* Use the existing one-retry recovery if a cached continuation has
           expired. A missing token still renders the ordinary empty state. */
        job->direct_continuation = true;
        return job;
    }
    /* Retry from the picker itself should refresh the bootstrap, not
       immediately repeat the request with the same cached configuration.
       A row selection still uses the exact scope it was offered under. */
    bool retry_picker = route == YOUTUBE_LITE_ROUTE_ACCOUNT_CHANNELS &&
        !job->chooser_target.login && initiator &&
        youtube_lite_route(initiator) == YOUTUBE_LITE_ROUTE_ACCOUNT_CHANNELS;
    bool can_skip_primary = !retry_picker &&
        route != YOUTUBE_LITE_ROUTE_WATCH && job->supplemental_requested
        && lite_identity_cache_get(session, &job->identity);
    if (can_skip_primary) {
        job->identity_available = true;
        job->direct_continuation = true;
        if (lite_load_enqueue_supplemental(job)) {
            job->phase = YOUTUBE_LITE_JOB_SUPPLEMENTAL;
            return job;
        }
        browser_session_site_adapter_state_remove(
            session, YOUTUBE_LITE_IDENTITY_CACHE_KEY);
        job->identity_available = false;
        job->direct_continuation = false;
    }
    if (!lite_load_enqueue_primary(job)) {
        char detail[160];
        snprintf(
            detail, sizeof(detail), "YouTube request could not start: %s",
            fetch_scheduler_last_error(job->scheduler));
        youtube_error(error, error_size, "%s", detail);
        youtube_lite_load_destroy(job);
        return NULL;
    }
    return job;
}

YoutubeLiteLoadJob *youtube_lite_load_begin_configured(
    Budget *budget, BrowserSession *session, const char *url,
    bool compact_results, size_t maximum_source_bytes, long timeout_ms,
    char *error, size_t error_size)
{
    return youtube_lite_load_begin_navigation(budget, session, url, compact_results,
        false, maximum_source_bytes, timeout_ms, NULL, false, error, error_size);
}

YoutubeLiteLoadJob *youtube_lite_load_begin(
    Budget *budget, BrowserSession *session, const char *url,
    size_t maximum_source_bytes, long timeout_ms,
    char *error, size_t error_size)
{
    return youtube_lite_load_begin_configured(
        budget, session, url, false, maximum_source_bytes, timeout_ms,
        error, error_size);
}

static void lite_metrics_add_pump(
    YoutubeLiteLoadMetrics *metrics, const FetchPumpMetrics *pump)
{
    metrics->network_pumps++;
    metrics->body_bytes += pump->body_bytes;
    metrics->body_callbacks += pump->body_callbacks;
    metrics->network_us += pump->elapsed_us;
    if (pump->peak_buffered_bytes > metrics->peak_buffered_bytes)
        metrics->peak_buffered_bytes = pump->peak_buffered_bytes;
    if (pump->elapsed_us > metrics->maximum_pump_us)
        metrics->maximum_pump_us = pump->elapsed_us;
    if (pump->quota_yielded) metrics->quota_yields++;
}

static uint64_t lite_elapsed_part(uint64_t end, uint64_t start)
{
    return end >= start ? end - start : 0;
}

static void lite_metrics_add_transport(
    YoutubeLiteLoadMetrics *metrics, const FetchResult *result,
    uint64_t request_wall_us)
{
    if (metrics == NULL || result == NULL) return;
    metrics->request_wall_us += request_wall_us;
    if (result->tls_connection_reuse_known
        && result->tls_connection_reused) {
        metrics->reused_connections++;
    }
    const FetchTransportTiming *timing = &result->transport_timing;
    if (!timing->measured) return;
    uint64_t transport_ready_us = timing->connect_us;
    if (timing->appconnect_us > transport_ready_us)
        transport_ready_us = timing->appconnect_us;
    metrics->transport_samples++;
    metrics->transport_total_us += timing->total_us;
    metrics->dns_us += timing->name_lookup_us;
    metrics->tcp_us += lite_elapsed_part(
        timing->connect_us, timing->name_lookup_us);
    metrics->tls_us += lite_elapsed_part(
        timing->appconnect_us, timing->connect_us);
    metrics->server_us += lite_elapsed_part(
        timing->first_byte_us, transport_ready_us);
    metrics->body_transfer_us += lite_elapsed_part(
        timing->total_us, timing->first_byte_us);
    metrics->admission_collect_us += lite_elapsed_part(
        request_wall_us, timing->total_us);
}

static bool lite_load_enqueue_supplemental(YoutubeLiteLoadJob *job)
{
    bool comments = job->route == YOUTUBE_LITE_ROUTE_WATCH;
    YoutubeLiteSupplementalRequest *prepared = budget_calloc_category(
        job->budget, BUDGET_CATEGORY_RESOURCE, 1, sizeof(*prepared));
    if (prepared == NULL) return false;
    if (!lite_prepare_supplemental_request(
            job->session, job->url,
            job->identity_available ? &job->identity : NULL,
            lite_language_code(job->language), comments, job->comments_scan.token,
            job->chooser_target.login ? &job->chooser_target : NULL, prepared)) {
        budget_free(job->budget, prepared);
        return false;
    }
    job->supplemental = budget_calloc_category(
        job->budget, BUDGET_CATEGORY_RESOURCE,
        1, sizeof(*job->supplemental));
    if (job->supplemental == NULL) {
        budget_free(job->budget, prepared);
        return false;
    }
    job->supplemental->budget = job->budget;
    long remaining_ms = lite_load_remaining_timeout_ms(job);
    if (remaining_ms <= 0) {
        budget_free(job->budget, job->supplemental);
        job->supplemental = NULL;
        budget_free(job->budget, prepared);
        return false;
    }
    uint64_t request_started_us = tilefinch_platform_monotonic_time_us();
    job->request_id = fetch_scheduler_enqueue(
        job->scheduler, prepared->endpoint, &prepared->request,
        LITE_SUPPLEMENTAL_LIMIT(job->route), remaining_ms);
    if (job->request_id == 0) {
        budget_free(job->budget, job->supplemental);
        job->supplemental = NULL;
        budget_free(job->budget, prepared);
        return false;
    }
    job->request_started_us = request_started_us;
    snprintf(job->supplemental_url, sizeof(job->supplemental_url), "%s",
             prepared->endpoint);
    budget_free(job->budget, prepared);
    job->metrics.requests_started++;
    return true;
}

/*
 * A next page that could not be fetched. Building page one in its place
 * would put page one under the next page's link, whose own "Load more"
 * leads back to the same page: the reader goes round in a loop. The page
 * says so instead and offers the same link again. It is never cached.
 */
static YoutubeLiteLoadStatus lite_load_continuation_failed(
    YoutubeLiteLoadJob *job)
{
    YoutubeLiteHtml html = {.budget = job->budget,
        .channel_switching = job->session->provider_channel_switching};
    char query[YOUTUBE_LITE_QUERY_LIMIT] = {0};
    lite_search_query(job->url, query);
    bool ok = lite_html_header(&html, query, "YouTube", false,
            job->compact_results, youtube_lite_session_signed_in(job->session),
            LITE_PAGE_PLAIN, NULL)
        && lite_html_ui_markup(&html,
            "<p class=empty>{{More results could not load.}}</p>"
            "<p><a id=yt-continuation-retry autofocus class=comments-link href=\"")
        && lite_html_escape(&html, job->url)
        && lite_html_ui_markup(&html,
            "\">{{Try again}}</a></p></main></body></html>");
    if (!ok || html.failed) {
        budget_free(job->budget, html.data);
        lite_load_job_fail(job, "YouTube next page could not load");
        return job->status;
    }
    youtube_lite_document_destroy(&job->document);
    job->document = (YoutubeLiteDocument) {
        .budget = job->budget,
        .html = html.data,
        .html_length = html.length,
        .route = job->route,
        .status_code = job->supplemental != NULL
            ? job->supplemental->status_code : job->primary_status_code
    };
    job->status = YOUTUBE_LITE_LOAD_SUCCEEDED;
    return job->status;
}

static bool lite_load_fallback_to_primary(YoutubeLiteLoadJob *job)
{
    if (job == NULL || !job->direct_continuation
        || job->fallback_attempted) return false;
    if (job->watch_facts_reused)
        browser_session_site_adapter_document_cache_remove(job->session,
            YOUTUBE_LITE_WATCH_CACHE_ADAPTER, job->fetch_url);
    if (job->supplemental != NULL) {
        fetch_result_destroy(job->supplemental);
        budget_free(job->budget, job->supplemental);
        job->supplemental = NULL;
    }
    lite_build_work_destroy(job->build);
    job->build = NULL;
    youtube_lite_document_destroy(&job->document);
    browser_session_site_adapter_state_remove(
        job->session, YOUTUBE_LITE_IDENTITY_CACHE_KEY);
    job->fallback_attempted = true;
    job->direct_continuation = false;
    job->watch_facts_reused = false;
    job->supplemental_fetched = false;
    job->identity_available = false;
    job->identity = (YoutubeLiteIdentity) {0};
    job->fact_scan_offset = 0;
    job->fact_scan_limit = 0;
    job->comments_scan = (YoutubeLiteCommentsScan) {0};
    if (!lite_load_enqueue_primary(job)) {
        lite_load_job_fail(
            job, "YouTube continuation fallback request could not start");
    }
    return true;
}

static YoutubeLiteLoadStatus lite_load_pump_step(
    YoutubeLiteLoadJob *job, const FetchPumpQuota *quota, size_t *work_bytes)
{
    if (job == NULL) return YOUTUBE_LITE_LOAD_FAILED;
    if (job->status != YOUTUBE_LITE_LOAD_PENDING) return job->status;
    bool identity_scan =
        job->phase == YOUTUBE_LITE_JOB_IDENTITY_API_KEY;
    bool comments_scan =
        job->phase == YOUTUBE_LITE_JOB_COMMENTS_PANEL
        || job->phase == YOUTUBE_LITE_JOB_COMMENTS_MARKER
        || job->phase == YOUTUBE_LITE_JOB_COMMENTS_COMMAND
        || job->phase == YOUTUBE_LITE_JOB_COMMENTS_TOKEN;
    if (identity_scan || comments_scan) {
        size_t counters[LITE_SLICE_COUNTERS];
        lite_slice_counters(job, counters);
        uint64_t started_us = tilefinch_platform_monotonic_time_us();
        job->metrics.build_slices++;
        bool advanced = identity_scan
            ? lite_load_identity_pump(job)
            : lite_load_comments_scan_pump(job);
        if (comments_scan) job->phase = job->comments_scan.phase;
        uint64_t finished_us = tilefinch_platform_monotonic_time_us();
        *work_bytes = lite_slice_record_work(job, counters);
        uint64_t elapsed_us = finished_us >= started_us
            ? finished_us - started_us : 0;
        job->metrics.build_us += elapsed_us;
        if (elapsed_us > job->metrics.maximum_transform_slice_us)
            job->metrics.maximum_transform_slice_us = elapsed_us;
        if (!advanced) {
            lite_load_job_fail(job, "YouTube response fact scan failed");
        }
        return job->status;
    }
    if (job->phase == YOUTUBE_LITE_JOB_BUILD) {
        size_t counters[LITE_SLICE_COUNTERS];
        lite_slice_counters(job, counters);
        uint64_t started_us = tilefinch_platform_monotonic_time_us();
        job->metrics.build_slices++;
        /* Discover the small comments token alongside already-required build
           steps, not by retaining the response or adding a second load later.
           One bounded scan per pump; optional prefetch never delays emission. */
        if (!job->watch_facts_reused && job->route == YOUTUBE_LITE_ROUTE_WATCH
            && !job->supplemental_requested && job->decoded != NULL
            && !lite_description_view_requested(job->url)
            && job->comments_scan.phase != YOUTUBE_LITE_JOB_PREPARE)
            (void) lite_load_comments_scan_pump(job);
        if (job->build == NULL) {
            job->build = lite_build_work_create(
                job->budget, job->url,
                job->source.data, job->source.length,
                job->primary_source_bytes,
                job->supplemental_fetched
                    ? job->supplemental->data : NULL,
                job->supplemental_fetched
                    ? job->supplemental->length : 0,
                job->decoded, job->decoded_length,
                job->compact_results, false,
                job->error, sizeof(job->error));
            if (job->build != NULL) {
                job->build->language = job->language;
                job->build->signed_in = youtube_lite_session_signed_in(job->session);
                job->build->html.channel_switching = job->session->provider_channel_switching;
                if (job->hide_channel_banners) job->build->channel_banners = false;
            }
        } else {
            lite_build_work_pump(job->build);
        }
        uint64_t finished_us = tilefinch_platform_monotonic_time_us();
        *work_bytes = lite_slice_record_work(job, counters);
        uint64_t elapsed_us = finished_us >= started_us
            ? finished_us - started_us : 0;
        job->metrics.build_us += elapsed_us;
        if (elapsed_us > job->metrics.maximum_transform_slice_us)
            job->metrics.maximum_transform_slice_us = elapsed_us;
        if (job->build != NULL
            && job->build->phase != YOUTUBE_LITE_BUILD_DONE
            && job->build->phase != YOUTUBE_LITE_BUILD_FAILED) {
            return YOUTUBE_LITE_LOAD_PENDING;
        }
        bool built = job->build != NULL
            && lite_build_work_take_document(
                job->build, &job->document);
        if (built) {
            const FetchResult *metadata =
                job->direct_continuation && job->supplemental_fetched
                    ? job->supplemental : NULL;
            job->document.status_code = metadata != NULL
                ? metadata->status_code : job->primary_status_code;
            snprintf(
                job->document.server, sizeof(job->document.server), "%s",
                metadata != NULL ? metadata->server : job->primary_server);
            snprintf(
                job->document.cf_mitigated,
                sizeof(job->document.cf_mitigated), "%s",
                metadata != NULL
                    ? metadata->cf_mitigated : job->primary_cf_mitigated);
            lite_document_cache_store(job);
            lite_watch_facts_store(job);
            job->status = YOUTUBE_LITE_LOAD_SUCCEEDED;
        } else if (job->direct_continuation
                   && lite_load_fallback_to_primary(job)) {
            return job->status;
        } else {
            if (job->error[0] == '\0')
                snprintf(
                    job->error, sizeof(job->error),
                    "YouTube cooperative build failed");
            job->status = YOUTUBE_LITE_LOAD_FAILED;
        }
        lite_build_work_destroy(job->build);
        job->build = NULL;
        if (job->supplemental != NULL) {
            fetch_result_destroy(job->supplemental);
            budget_free(job->budget, job->supplemental);
            job->supplemental = NULL;
        }
        fetch_result_destroy(&job->source);
        /* The engine parses and lays out the document before it destroys
           this job; nothing reads the decoded data again. */
        if (job->decoded != NULL) budget_free(job->budget, job->decoded);
        job->decoded = NULL;
        job->decoded_length = 0;
        return job->status;
    }
    if (job->phase == YOUTUBE_LITE_JOB_DECODE) {
        size_t counters[LITE_SLICE_COUNTERS];
        lite_slice_counters(job, counters);
        uint64_t started_us = tilefinch_platform_monotonic_time_us();
        bool advanced = lite_load_decode_pump(job);
        uint64_t finished_us = tilefinch_platform_monotonic_time_us();
        *work_bytes = lite_slice_record_work(job, counters);
        uint64_t elapsed_us = finished_us >= started_us
            ? finished_us - started_us : 0;
        job->metrics.build_us += elapsed_us;
        if (elapsed_us > job->metrics.maximum_transform_slice_us)
            job->metrics.maximum_transform_slice_us = elapsed_us;
        if (!advanced) {
            lite_load_job_fail(
                job, "YouTube initial data decode failed");
            return job->status;
        }
        return YOUTUBE_LITE_LOAD_PENDING;
    }
    if (job->phase == YOUTUBE_LITE_JOB_PREPARE) {
        uint64_t started_us = tilefinch_platform_monotonic_time_us();
        bool supplemental_enqueued = job->supplemental_requested
            && lite_load_enqueue_supplemental(job);
        uint64_t finished_us = tilefinch_platform_monotonic_time_us();
        uint64_t elapsed_us = finished_us >= started_us
            ? finished_us - started_us : 0;
        if (elapsed_us > job->metrics.maximum_irreducible_unit_us)
            job->metrics.maximum_irreducible_unit_us = elapsed_us;
        if (supplemental_enqueued) {
            job->phase = YOUTUBE_LITE_JOB_SUPPLEMENTAL;
        } else {
            if (job->route == YOUTUBE_LITE_ROUTE_ACCOUNT_CHANNELS)
                return lite_channels_document(job, NULL, "{{The page could not be read}} (C1)");
            if (job->watch_facts_reused && job->comments_scan.token[0] != '\0'
                && lite_load_fallback_to_primary(job)) return job->status;
            if (job->continuation_page)
                return lite_load_continuation_failed(job);
#if !defined(__PSP__) || defined(TILEFINCH_PSP_VALIDATION_LOG)
            if (job->supplemental_requested) {
                fprintf(
                    stderr, "youtube-lite supplemental data unavailable: "
                    "continuation/configuration missing or request rejected\n");
            }
#endif
            job->phase =
                (job->route != YOUTUBE_LITE_ROUTE_HOME
                 || lite_topics_requested(job->url))
                && job->decoded == NULL
                && job->source.data != NULL
                && !job->decode_attempted
                    ? YOUTUBE_LITE_JOB_DECODE
                    : YOUTUBE_LITE_JOB_BUILD;
            if (job->phase == YOUTUBE_LITE_JOB_BUILD)
                lite_load_release_unused_primary(job);
        }
        return YOUTUBE_LITE_LOAD_PENDING;
    }

    FetchPumpMetrics pump = {0};
    (void) fetch_scheduler_pump_bounded(
        job->scheduler, 1, 1, quota, &pump);
    lite_metrics_add_pump(&job->metrics, &pump);
    bool fetched = false;
    FetchResult *result = job->phase == YOUTUBE_LITE_JOB_PRIMARY
        ? &job->source : job->supplemental;
    if (result == NULL) {
        lite_load_job_fail(job, "YouTube load result storage is missing");
        return job->status;
    }
    if (!fetch_scheduler_take(
            job->scheduler, job->request_id, &fetched, result)) {
        return YOUTUBE_LITE_LOAD_PENDING;
    }
    job->request_id = 0;
    job->metrics.requests_completed++;
    uint64_t request_finished_us = tilefinch_platform_monotonic_time_us();
    uint64_t request_wall_us = request_finished_us >= job->request_started_us
        ? request_finished_us - job->request_started_us : 0;
    lite_metrics_add_transport(&job->metrics, result, request_wall_us);
    job->request_started_us = 0;
    if (job->signin_handoff) {
        /* The stream deliberately stops at accepted headers. No retry of a
           single-use URL, no source caching, and no website JS execution. */
        bool okay = job->signin_headers_accepted
            && lite_build_document_with_comments_decoded(job->budget,
                "https://www.youtube.com/?tilefinch_signin=1", NULL, 0, NULL, 0, &job->document,
                job->error, sizeof(job->error), NULL, 0,
                youtube_lite_session_signed_in(job->session), job->session->provider_channel_switching);
        lite_secure_release(result);
        if (okay) job->status = YOUTUBE_LITE_LOAD_SUCCEEDED;
        else lite_load_job_fail(job, "YouTube sign-in handoff not completed");
        return job->status;
    }
    if (job->route == YOUTUBE_LITE_ROUTE_ACCOUNT_CHANNELS
        && (job->phase == YOUTUBE_LITE_JOB_SUPPLEMENTAL || !fetched)) {
        YoutubeLiteLoadStatus status = fetched ? lite_channels_response(job, result)
            : lite_channels_document(job, NULL, "{{Could not reach the site}} (C2)");
        lite_secure_release(result);
        return status;
    }
    if (!fetched) {
        if (job->phase == YOUTUBE_LITE_JOB_SUPPLEMENTAL) {
#if !defined(__PSP__) || defined(TILEFINCH_PSP_VALIDATION_LOG)
            fprintf(stderr, "youtube-lite supplemental data unavailable: %s\n",
                    result->error[0] == '\0'
                        ? "transport failure" : result->error);
#endif
            if (lite_load_fallback_to_primary(job))
                return job->status;
            fetch_result_destroy(result);
            budget_free(job->budget, job->supplemental);
            job->supplemental = NULL;
            if (job->continuation_page)
                return lite_load_continuation_failed(job);
            job->phase = YOUTUBE_LITE_JOB_BUILD;
            lite_load_release_unused_primary(job);
            return YOUTUBE_LITE_LOAD_PENDING;
        }
        lite_load_job_fail(
            job, "YouTube page fetch failed: %s",
            result->error[0] == '\0'
                ? "transport failure" : result->error);
        fetch_result_destroy(result);
        return job->status;
    }

    if (job->phase == YOUTUBE_LITE_JOB_PRIMARY) {
        TilefinchRequestContext context =
            lite_primary_context(job->url, job->fetch_url);
        lite_accept_cookies(
            job->session, &context, &job->source, job->fetch_url);
        job->primary_source_bytes = job->source.length;
        job->primary_status_code = job->source.status_code;
        snprintf(
            job->primary_server, sizeof(job->primary_server), "%s",
            job->source.server);
        snprintf(
            job->primary_cf_mitigated,
            sizeof(job->primary_cf_mitigated), "%s",
            job->source.cf_mitigated);
        job->identity = (YoutubeLiteIdentity) {
            .version = YOUTUBE_LITE_IDENTITY_CACHE_VERSION
        };
        job->fact_scan_offset = 0;
        job->fact_scan_limit = job->source.length;
        job->phase = YOUTUBE_LITE_JOB_IDENTITY_API_KEY;
        return YOUTUBE_LITE_LOAD_PENDING;
    }

    if ((job->direct_continuation || job->channel_library)
        && (job->supplemental->status_code < 200
            || job->supplemental->status_code >= 300)) {
        if (lite_load_fallback_to_primary(job))
            return job->status;
        if (job->continuation_page)
            return lite_load_continuation_failed(job);
        lite_load_job_fail(
            job, "YouTube continuation request was rejected");
        return job->status;
    }
    job->supplemental_fetched = true;
    TilefinchRequestContext context =
        lite_supplemental_context(job->url, job->supplemental_url);
    lite_accept_cookies(
        job->session, &context, job->supplemental,
        job->supplemental_url);
    if (job->identity_available)
        (void) lite_identity_cache_put(job->session, &job->identity);
    if (job->watch_facts_reused) {
        job->build->supplemental = job->supplemental->data;
        job->build->supplemental_length = job->supplemental->length;
        lite_build_after_watch(job->build);
    }
    job->phase = YOUTUBE_LITE_JOB_BUILD;
    lite_load_release_unused_primary(job);
    return YOUTUBE_LITE_LOAD_PENDING;
}

YoutubeLiteLoadStatus youtube_lite_load_pump(
    YoutubeLiteLoadJob *job, const FetchPumpQuota *quota)
{
    if (job == NULL) return YOUTUBE_LITE_LOAD_FAILED;
    if (job->status != YOUTUBE_LITE_LOAD_PENDING) return job->status;
    job->metrics.pump_calls++;
    /* Keep the existing largest transform-unit envelope: a 48 KiB renderer
       window, a 16 KiB comments scan, and one bounded HTML emission. Coalesce
       small ready steps, including bounded fact/decode scans; never pump a
       second transport turn merely because the host happens to be fast. */
    const size_t maximum_work = 80u * 1024u;
    uint64_t maximum_time = quota != NULL && quota->maximum_time_us != 0
        ? quota->maximum_time_us : UINT64_C(10000);
    uint64_t started = tilefinch_platform_monotonic_time_us();
    size_t work = 0;
    bool transformed = false;
    for (unsigned step = 0; step < 8u; step++) {
        size_t network_before = job->metrics.network_pumps;
        size_t unit_work = 0;
        (void) lite_load_pump_step(job, quota, &unit_work);
        work += unit_work;
        if (job->metrics.network_pumps != network_before) break;
        transformed = true;
        if (job->status != YOUTUBE_LITE_LOAD_PENDING) break;
        uint64_t now = tilefinch_platform_monotonic_time_us();
        if (now < started || now - started >= maximum_time) break;
        size_t next_bound;
        if (job->phase == YOUTUBE_LITE_JOB_PREPARE) {
            next_bound = 0;
        } else if (job->phase == YOUTUBE_LITE_JOB_IDENTITY_API_KEY
                   || (job->phase >= YOUTUBE_LITE_JOB_COMMENTS_PANEL
                       && job->phase <= YOUTUBE_LITE_JOB_COMMENTS_TOKEN)) {
            next_bound = 16u * 1024u;
        } else if (job->phase == YOUTUBE_LITE_JOB_DECODE) {
            /* A marker-search step can also start decoding 16 KiB. An
               escape crossing its boundary consumes up to twelve more
               source bytes; reserve that before admitting another step. */
            next_bound = 32u * 1024u + 16u;
        } else if (job->phase == YOUTUBE_LITE_JOB_BUILD && job->build != NULL
                   && job->build->phase >= YOUTUBE_LITE_BUILD_EMIT_HEADER
                   && job->build->phase < YOUTUBE_LITE_BUILD_DONE) {
            /* Full descriptions can expand 8 KiB into escaped HTML. Other
               emission units contain only bounded card/control metadata.
               Reserve the concurrent optional comments scan as well. */
            next_bound = job->build->phase == YOUTUBE_LITE_BUILD_EMIT_DESCRIPTION
                && job->build->description_requested ? 64u * 1024u : 32u * 1024u;
            if (!job->watch_facts_reused && job->route == YOUTUBE_LITE_ROUTE_WATCH
                && !job->supplemental_requested && job->decoded != NULL
                && !lite_description_view_requested(job->url)
                && job->comments_scan.phase != YOUTUBE_LITE_JOB_PREPARE)
                next_bound += 16u * 1024u;
        } else {
            break;
        }
        if (work > maximum_work || next_bound > maximum_work - work) break;
        if (!tilefinch_platform_cooperate("youtube-ready-phase", work)) {
            youtube_lite_load_cancel(job, "YouTube lightweight load interrupted");
            break;
        }
        /* Native feedback itself may consume the remaining time allowance. */
        now = tilefinch_platform_monotonic_time_us();
        if (now < started || now - started >= maximum_time) break;
    }
    job->metrics.transform_bytes += work;
    if (transformed) {
        uint64_t finished = tilefinch_platform_monotonic_time_us();
        uint64_t elapsed = finished >= started ? finished - started : 0;
        if (elapsed > job->metrics.maximum_transform_slice_us)
            job->metrics.maximum_transform_slice_us = elapsed;
        if (work > job->metrics.maximum_transform_slice_bytes)
            job->metrics.maximum_transform_slice_bytes = work;
        if (elapsed > maximum_time) job->metrics.transform_quota_overruns++;
    }
    return job->status;
}

YoutubeLiteLoadStatus youtube_lite_load_status(
    const YoutubeLiteLoadJob *job)
{
    return job == NULL ? YOUTUBE_LITE_LOAD_FAILED : job->status;
}

void youtube_lite_load_cancel(YoutubeLiteLoadJob *job,
                              const char *reason)
{
    if (job == NULL || job->status != YOUTUBE_LITE_LOAD_PENDING) return;
    const char *message = reason == NULL
        ? "YouTube lightweight load cancelled" : reason;
    if (job->request_id != 0) {
        (void) fetch_scheduler_cancel(
            job->scheduler, job->request_id, message);
    }
    snprintf(job->error, sizeof(job->error), "%s", message);
    job->status = YOUTUBE_LITE_LOAD_CANCELLED;
}

bool youtube_lite_load_take_document(
    YoutubeLiteLoadJob *job, YoutubeLiteDocument *document)
{
    if (job == NULL || document == NULL
        || job->status != YOUTUBE_LITE_LOAD_SUCCEEDED
        || job->document_taken) return false;
    *document = job->document;
    job->document = (YoutubeLiteDocument) {0};
    job->document_taken = true;
    return true;
}

bool youtube_lite_load_metrics(
    const YoutubeLiteLoadJob *job, YoutubeLiteLoadMetrics *metrics)
{
    if (job == NULL || metrics == NULL) return false;
    *metrics = job->metrics;
    if (job->status == YOUTUBE_LITE_LOAD_SUCCEEDED) {
        metrics->completion_per_mille = 1000;
        return true;
    }
    if (job->status != YOUTUBE_LITE_LOAD_PENDING) return true;
    switch (job->phase) {
    case YOUTUBE_LITE_JOB_PRIMARY: {
        size_t received = job->metrics.body_bytes;
        const size_t horizon = 256u * 1024u;
        size_t denominator = received > SIZE_MAX - horizon
            ? SIZE_MAX : received + horizon;
        size_t advance = received > SIZE_MAX / 400u
            ? 400u : received * 400u / denominator;
        metrics->completion_per_mille = 30u + advance;
        break;
    }
    case YOUTUBE_LITE_JOB_IDENTITY_API_KEY: {
        size_t advance = job->source.length == 0
            ? 0 : job->fact_scan_offset * 30u / job->source.length;
        metrics->completion_per_mille = 420u + advance;
        break;
    }
    case YOUTUBE_LITE_JOB_DECODE: {
        size_t offset = job->decoder.input > job->decode_search_offset
            ? job->decoder.input : job->decode_search_offset;
        if (offset > job->source.length) offset = job->source.length;
        size_t advance = job->source.length == 0
            ? 0 : offset * 150u / job->source.length;
        metrics->completion_per_mille = 450u + advance;
        break;
    }
    case YOUTUBE_LITE_JOB_COMMENTS_PANEL:
    case YOUTUBE_LITE_JOB_COMMENTS_MARKER:
    case YOUTUBE_LITE_JOB_COMMENTS_COMMAND:
    case YOUTUBE_LITE_JOB_COMMENTS_TOKEN:
        metrics->completion_per_mille = 610;
        break;
    case YOUTUBE_LITE_JOB_PREPARE:
        metrics->completion_per_mille = 620;
        break;
    case YOUTUBE_LITE_JOB_SUPPLEMENTAL: {
        size_t supplemental =
            job->metrics.body_bytes > job->primary_source_bytes
            ? job->metrics.body_bytes - job->primary_source_bytes : 0;
        const size_t horizon = 64u * 1024u;
        size_t denominator = supplemental > SIZE_MAX - horizon
            ? SIZE_MAX : supplemental + horizon;
        size_t advance = supplemental > SIZE_MAX / 150u
            ? 150u : supplemental * 150u / denominator;
        metrics->completion_per_mille = 650u + advance;
        break;
    }
    case YOUTUBE_LITE_JOB_BUILD: {
        size_t phase = job->build == NULL
            ? 0u : (size_t) job->build->phase;
        if (phase > (size_t) YOUTUBE_LITE_BUILD_DONE)
            phase = (size_t) YOUTUBE_LITE_BUILD_DONE;
        metrics->completion_per_mille =
            820u + phase * 170u / (size_t) YOUTUBE_LITE_BUILD_DONE;
        break;
    }
    default:
        break;
    }
    return true;
}

const char *youtube_lite_load_error(const YoutubeLiteLoadJob *job)
{
    return job == NULL ? "YouTube lightweight load is null" : job->error;
}

void youtube_lite_load_destroy(YoutubeLiteLoadJob *job)
{
    if (job == NULL) return;
#ifndef TILEFINCH_NO_TRACE
    if (getenv("TILEFINCH_TRACE_PROVIDER") != NULL) {
        fprintf(stderr, "youtube-provider: route=%d status=%d request-us=%llu "
                "build-us=%llu slices=%zu max-transform-us=%llu bytes=%zu\n",
                (int) job->route, (int) job->status,
                (unsigned long long) job->metrics.request_wall_us,
                (unsigned long long) job->metrics.build_us,
                job->metrics.build_slices,
                (unsigned long long) job->metrics.maximum_transform_slice_us,
                job->metrics.body_bytes);
    }
#endif
    Budget *budget = job->budget;
    if (job->status == YOUTUBE_LITE_LOAD_PENDING)
        youtube_lite_load_cancel(job, "YouTube lightweight load destroyed");
    fetch_scheduler_destroy(job->scheduler);
    if (job->supplemental != NULL) {
        if (job->route == YOUTUBE_LITE_ROUTE_ACCOUNT_CHANNELS)
            lite_secure_release(job->supplemental);
        else fetch_result_destroy(job->supplemental);
        budget_free(job->budget, job->supplemental);
    }
    fetch_result_destroy(&job->source);
    if (job->decoded != NULL) budget_free(job->budget, job->decoded);
    lite_build_work_destroy(job->build);
    youtube_lite_document_destroy(&job->document);
    if (job->signin_handoff) {
        lite_secure_wipe(job->url, sizeof(job->url));
        lite_secure_wipe(job->fetch_url, sizeof(job->fetch_url));
    }
    budget_free(budget, job);
}

bool youtube_lite_load(
    Budget *budget, BrowserSession *session, const char *url,
    size_t maximum_source_bytes, long timeout_ms,
    YoutubeLiteDocument *document, char *error, size_t error_size)
{
    if (document == NULL) {
        youtube_error(error, error_size, "invalid YouTube lite load");
        return false;
    }
    *document = (YoutubeLiteDocument) {0};
    YoutubeLiteLoadJob *job = youtube_lite_load_begin(
        budget, session, url, maximum_source_bytes, timeout_ms,
        error, error_size);
    if (job == NULL) return false;
    YoutubeLiteLoadStatus status = YOUTUBE_LITE_LOAD_PENDING;
    while (status == YOUTUBE_LITE_LOAD_PENDING)
        status = youtube_lite_load_pump(job, NULL);
    bool loaded = status == YOUTUBE_LITE_LOAD_SUCCEEDED
        && youtube_lite_load_take_document(job, document);
    if (!loaded) {
        youtube_error(error, error_size, "%s",
                   youtube_lite_load_error(job));
    }
    youtube_lite_load_destroy(job);
    return loaded;
}

bool youtube_lite_home_set_search_value(YoutubeLiteDocument *document,
                                      const char *value, size_t length)
{
    if (document == NULL || document->budget == NULL || document->html == NULL
        || document->route != YOUTUBE_LITE_ROUTE_HOME || value == NULL
        || length >= YOUTUBE_LITE_QUERY_LIMIT
        || memchr(value, '\0', length) != NULL) return false;
    const char *input = strstr(document->html, "<input id=yt-search ");
    const char *start = input == NULL ? NULL : strstr(input, " value=\"");
    if (start == NULL) return false;
    start += sizeof(" value=\"") - 1u;
    const char *end = strchr(start, '"');
    if (end == NULL) return false;
    YoutubeLiteHtml html = {.budget = document->budget};
    bool okay = lite_html_bytes(&html, document->html,
                               (size_t) (start - document->html))
        && lite_html_escape_bytes(&html, value, length)
        && lite_html_bytes(&html, end,
                           document->html_length - (size_t) (end - document->html));
    if (!okay) {
        budget_free(document->budget, html.data);
        return false;
    }
    budget_free(document->budget, document->html);
    document->html = html.data;
    document->html_length = html.length;
    return true;
}

void youtube_lite_document_destroy(YoutubeLiteDocument *document)
{
    if (document == NULL) return;
    if (document->budget != NULL && document->html != NULL)
        budget_free(document->budget, document->html);
    if (document->budget != NULL) budget_free(document->budget, document->playlist);
    *document = (YoutubeLiteDocument) {0};
}

#include "youtube_feed.inc"
#ifndef __PSP__
#include "youtube_feed_test_hooks.inc"
#endif

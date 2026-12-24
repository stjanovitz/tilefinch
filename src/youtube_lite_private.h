/* The YouTube provider: the built-in, script-free YouTube pages (search,
   watch, channel, feeds, library, related videos) built from provider
   responses, and the load job that fetches and builds them. Its public
   interface is internal/include/tilefinch/youtube_lite.h; what it shares
   with the resolver, playlist, login and device code is in
   src/youtube_internal.h.

   src/youtube_lite.c            routes, requests, identity and document
                                 caches, watch facts and the load job;
                                 includes youtube_channel_picker.inc (the
                                 account-channel picker)
   src/youtube_lite_json.c       JSON scanning, query values and video-
                                 entry parsing; includes
                                 youtube_page_data.inc (the embedded page
                                 data locator)
   src/youtube_lite_document.c   HTML emission and the cooperative
                                 document build; includes
                                 youtube_library.inc, youtube_navigation.inc,
                                 youtube_related.inc and youtube_channel.inc
   src/youtube_lite_feed.c       the feed, rating and account-action jobs
                                 and the login identity; includes
                                 youtube_feed_authority.inc and, on the
                                 host, youtube_feed_test_hooks.inc

   Private to these files: nothing outside the owner includes this
   header. */
#ifndef TILEFINCH_YOUTUBE_LITE_PRIVATE_H
#define TILEFINCH_YOUTUBE_LITE_PRIVATE_H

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
    bool compact;
} YoutubeLiteHtml;

typedef enum {
    YOUTUBE_PAGE_DATA_INITIAL,
    YOUTUBE_PAGE_DATA_PLAYER
} YoutubePageDataKind;

typedef enum {
    YOUTUBE_PAGE_DATA_NONE,
    /* A JavaScript string literal; `value` is the byte after its quote. */
    YOUTUBE_PAGE_DATA_STRING,
    /* A raw JSON object; `value` is its opening brace. */
    YOUTUBE_PAGE_DATA_OBJECT,
    /* A raw JSON object as a script element's text; `value` is its brace. */
    YOUTUBE_PAGE_DATA_ELEMENT
} YoutubePageDataForm;

typedef struct {
    YoutubePageDataForm form;
    char quote;
    size_t value;
} YoutubePageDataSite;

typedef struct {
    YoutubePageDataSite site;
    size_t input;
    size_t depth;
    bool in_string;
    bool escaped;
} YoutubePageDataDecoder;

typedef enum {
    YOUTUBE_PAGE_DATA_MORE,
    YOUTUBE_PAGE_DATA_DONE,
    YOUTUBE_PAGE_DATA_FAILED
} YoutubePageDataStatus;

typedef enum {
    YOUTUBE_LITE_SCAN_PENDING = 0,
    YOUTUBE_LITE_SCAN_FOUND,
    YOUTUBE_LITE_SCAN_EXHAUSTED
} YoutubeLiteScanStatus;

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

typedef struct {
    const char *name;
    unsigned char length;
} YoutubeLiteRendererKey;

#define LITE_KEY(name) {name, sizeof(name) - 1u}

enum { LITE_PAGE_PLAIN = 0, LITE_PAGE_WATCH, LITE_PAGE_CHANNEL };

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

/* What the provider's bootstrap page states about the account, beyond the
   cacheable identity. Only the feed and account jobs ask for it. */
typedef struct {
    char client_name[16];
    bool login_known;
    bool logged_in;
} YoutubeLiteBootstrapAccount;

/* src/youtube_lite.c: routes, requests, caches and the load job */
TILEFINCH_OUT_OF_LINE const char *youtube_lite_language_code(unsigned language);
unsigned youtube_lite_metadata_language(const BrowserSession *session);
size_t youtube_lite_path_length(const TilefinchUrl *url);
const char *youtube_lite_canonical_url(const char *url, char *output,
                                      size_t capacity);
void youtube_lite_accept_cookies(
    BrowserSession *session, const TilefinchRequestContext *context,
    const FetchResult *fetch, const char *fallback_url);
bool youtube_lite_json_quote(const char *input, char *output,
                            size_t output_size);
bool youtube_lite_bootstrap_scan_pump(const char *data, size_t length,
    size_t *cursor, bool need_auth_user, YoutubeLiteIdentity *identity,
    YoutubeLiteBootstrapAccount *account, bool channel_switching);
bool youtube_lite_identity_valid(const YoutubeLiteIdentity *identity);
bool youtube_lite_identity_cache_get(
    BrowserSession *session, YoutubeLiteIdentity *identity);
bool youtube_lite_identity_cache_put(
    BrowserSession *session, const YoutubeLiteIdentity *identity);
void youtube_lite_identity_cache_forget_account(BrowserSession *session);
TilefinchRequestContext youtube_lite_primary_context(
    const char *page_url, const char *fetch_url);
TilefinchRequestContext youtube_lite_supplemental_context(
    const char *page_url, const char *endpoint);
BrowserProviderChannel youtube_lite_request_channel(BrowserSession *session,
                                                   const YoutubeLiteIdentity *identity);

/* src/youtube_lite_json.c: JSON scanning and video-entry parsing */
const char *youtube_lite_find_bytes(const char *start, const char *end,
                                   const char *needle);
bool youtube_lite_hex(char byte, unsigned *value);
bool youtube_lite_page_data_find(const char *source, size_t length,
    size_t *from, size_t stop, YoutubePageDataKind kind,
    YoutubePageDataSite *site);
void youtube_lite_page_data_decoder_init(YoutubePageDataDecoder *decoder,
                                           const YoutubePageDataSite *site);
size_t youtube_lite_page_data_capacity(const YoutubePageDataSite *site,
                                         size_t length);
YoutubePageDataStatus youtube_lite_page_data_decode(
    YoutubePageDataDecoder *decoder, const char *source, size_t length,
    size_t stop, char *output, size_t capacity, size_t *used);
char *youtube_lite_initial_data(Budget *budget, const char *source,
                               size_t source_length, size_t *decoded_length);
void youtube_lite_clamp_snippet(char *text, size_t capacity, size_t budget);
bool youtube_lite_json_string(const char *at, const char *end,
                             char *output, size_t output_size);
bool youtube_lite_json_span(const char *at, const char *end,
                           YoutubeLiteSpan *span);
const char *youtube_lite_json_space(const char *at, const char *end);
bool youtube_lite_json_key(const YoutubeLiteSpan *scope, const char *key,
                          const char *after, YoutubeLiteSpan *value);
bool youtube_lite_json_key_string(const YoutubeLiteSpan *scope,
                                 const char *key, char *output,
                                 size_t output_size);
bool youtube_lite_json_key_string_truncated(
    const YoutubeLiteSpan *scope, const char *key,
    char *output, size_t output_size);
bool youtube_lite_json_key_string_at(
    const char *source, size_t source_length, size_t at,
    const char *key, char *output, size_t output_size);
YoutubeLiteScanStatus youtube_lite_json_key_string_scan_pump(
    const char *source, size_t source_length, size_t scan_limit,
    const char *key, size_t *offset, char *output, size_t output_size);
YoutubeLiteScanStatus youtube_lite_bytes_scan_pump(
    const char *source, size_t source_length, size_t scan_limit,
    const char *needle, size_t *offset, size_t *found_offset);
bool youtube_lite_text_runs(const YoutubeLiteSpan *scope, const char *key,
                           char *output, size_t output_size);
bool youtube_lite_valid_video_id(const char *id);
bool youtube_lite_valid_account_id(const char *id, bool channel);
bool youtube_lite_video_duplicate(const YoutubeLiteVideo *videos,
                                 size_t count, const char *id);
bool youtube_lite_json_member(const YoutubeLiteSpan *object, const char *name,
                             YoutubeLiteSpan *value);
bool youtube_lite_member_string(const YoutubeLiteSpan *object, const char *name,
                               char *output, size_t capacity, bool truncate);
bool youtube_lite_array_next(const YoutubeLiteSpan *array, const char **cursor,
                            YoutubeLiteSpan *value);
bool youtube_lite_format_date(unsigned year, unsigned month, unsigned day,
                             char *output, size_t output_size);
bool youtube_lite_parse_video_entry(const YoutubeLiteSpan *renderer,
                                   size_t kind, bool keep_unplayable,
                                   YoutubeLiteVideo *video);
bool youtube_lite_parse_video_renderer(const YoutubeLiteSpan *renderer,
                                      size_t kind, YoutubeLiteVideo *video);
bool youtube_lite_playlist_lockup_matches(const YoutubeLiteSpan *renderer,
                                         const char *playlist_id,
                                         const char *video_id);
const char *youtube_lite_next_key(const YoutubeLiteSpan *scope, const char *at,
    const YoutubeLiteRendererKey *keys, size_t key_count, size_t *kind,
    const char **value);
bool youtube_lite_next_video_renderer(
    const YoutubeLiteSpan *scope, const char *after, unsigned extra_keys,
    YoutubeLiteSpan *renderer, size_t *kind);
bool youtube_lite_query_value_bounded(const char *url, const char *name,
                                     char *output, size_t output_size,
                                     bool truncate);
bool youtube_lite_query_value(const char *, const char *, char *, size_t);
void youtube_lite_search_query(const char *url,
                              char output[YOUTUBE_LITE_QUERY_LIMIT]);
bool youtube_lite_url_encode(const char *input, char *output,
                            size_t output_size);

/* src/youtube_lite_document.c: HTML emission and the document build */
bool youtube_lite_html_bytes(YoutubeLiteHtml *html,
                            const char *text, size_t length);
bool youtube_lite_html_text(YoutubeLiteHtml *html, const char *text);
bool youtube_lite_html_format(YoutubeLiteHtml *html, const char *format, ...)
    __attribute__((format(printf, 2, 3)));
bool youtube_lite_html_escape_bytes(YoutubeLiteHtml *html, const char *text,
                                   size_t length);
bool youtube_lite_html_escape(YoutubeLiteHtml *html, const char *text);
bool youtube_lite_html_ui_markup(YoutubeLiteHtml *html, const char *markup);
bool youtube_lite_html_header(YoutubeLiteHtml *html, const char *query,
                             const char *page_title,
                             bool search_autofocus,
                             bool compact_results, bool signed_in, unsigned page,
                             const char *filter_url);
bool youtube_lite_search_params(const char *url, char output[48]);
bool youtube_lite_comments_view_requested(const char *url);
bool youtube_lite_description_view_requested(const char *url);
bool youtube_lite_topics_requested(const char *url);
bool youtube_lite_build_document_with_comments_decoded(
    Budget *budget, const char *url, const char *source,
    size_t source_length, const char *comments_source,
    size_t comments_length, YoutubeLiteDocument *document,
    char *error, size_t error_size,
    const char *prepared_decoded, size_t prepared_decoded_length,
    bool signed_in, bool channel_switching);
YoutubeLiteSpan youtube_lite_build_window(
    const char *data, size_t length, size_t offset);
void youtube_lite_build_begin_emission(YoutubeLiteBuildWork *work);
void youtube_lite_build_after_watch(YoutubeLiteBuildWork *work);
YoutubeLiteBuildWork *youtube_lite_build_work_create(
    Budget *budget, const char *url, const char *source,
    size_t source_length, size_t source_bytes, const char *supplemental,
    size_t supplemental_length, const char *decoded,
    size_t decoded_length, bool compact_results, bool parsed_watch,
    char *error, size_t error_size);
void youtube_lite_build_work_pump(YoutubeLiteBuildWork *work);
void youtube_lite_queue_video(YoutubePlaylistPage *page, const YoutubeLiteVideo *video);
bool youtube_lite_build_work_take_document(
    YoutubeLiteBuildWork *work, YoutubeLiteDocument *document);
void youtube_lite_build_work_destroy(YoutubeLiteBuildWork *work);

/* src/youtube_lite_feed.c: the signed-in jobs and request signing */
void youtube_lite_secure_wipe(void *data, size_t length);
void youtube_lite_secure_release(FetchResult *response);
bool youtube_lite_feed_authorization(BrowserSession *session,
    const TilefinchRequestContext *context, uint64_t seconds,
    char *output, size_t capacity);
bool youtube_lite_feed_authenticated(const YoutubeLiteSpan *context);

#endif

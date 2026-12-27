/* JSON scanning for the YouTube provider: bounded key, member and
   string reads over provider responses, resumable byte and key scans,
   query-string values and URL encoding; with youtube_page_data.inc, the
   locator and decoder of a page's embedded ytInitialData and player
   response; and the parsers of one video, lockup, broadcast or
   playlist entry. Part of the YouTube provider
   (src/youtube_lite_private.h). */

#include "youtube_lite_private.h"

const char *youtube_lite_find_bytes(const char *start, const char *end,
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

bool youtube_lite_hex(char byte, unsigned *value)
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
        if (!youtube_lite_hex((*at)[i], &nibble)) return false;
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
char *youtube_lite_initial_data(Budget *budget, const char *source,
                               size_t source_length, size_t *decoded_length)
{
    size_t from = 0;
    YoutubePageDataSite site;
    if (!youtube_lite_page_data_find(source, source_length, &from, source_length,
                                YOUTUBE_PAGE_DATA_INITIAL, &site))
        return NULL;
    size_t capacity = youtube_lite_page_data_capacity(&site, source_length);
    char *decoded = budget_malloc_category(
        budget, BUDGET_CATEGORY_RESOURCE, capacity);
    if (decoded == NULL) return NULL;
    YoutubePageDataDecoder decoder;
    youtube_lite_page_data_decoder_init(&decoder, &site);
    size_t used = 0;
    if (youtube_lite_page_data_decode(&decoder, source, source_length,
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
void youtube_lite_clamp_snippet(char *text, size_t capacity, size_t budget)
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

bool youtube_lite_json_string(const char *at, const char *end,
                             char *output, size_t output_size)
{
    return lite_json_string_bounded(
        at, end, output, output_size, false);
}

bool youtube_lite_json_span(const char *at, const char *end,
                           YoutubeLiteSpan *span)
{
    JsonCursor json = {at, end}, value;
    if (!json_scan_value_span(&json, LITE_JSON_DEPTH, &value)) return false;
    *span = (YoutubeLiteSpan) {value.at, value.end};
    return true;
}

const char *youtube_lite_json_space(const char *at, const char *end)
{
    JsonCursor json = {at, end};
    json_scan_space(&json);
    return json.at;
}

bool youtube_lite_json_key(const YoutubeLiteSpan *scope, const char *key,
                          const char *after, YoutubeLiteSpan *value)
{
    size_t key_length = strlen(key);
    const char *at = after == NULL || after < scope->start
        ? scope->start : after;
    while (at < scope->end) {
        const char *found = youtube_lite_find_bytes(at, scope->end, key);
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
                const char *colon = youtube_lite_json_space(
                    found + key_length + 1, scope->end);
                if (colon < scope->end && *colon == ':'
                    && youtube_lite_json_span(colon + 1, scope->end, value)) {
                    return true;
                }
            }
        }
        at = found + key_length;
    }
    return false;
}

bool youtube_lite_json_key_string(const YoutubeLiteSpan *scope,
                                 const char *key, char *output,
                                 size_t output_size)
{
    YoutubeLiteSpan value;
    return youtube_lite_json_key(scope, key, NULL, &value)
        && youtube_lite_json_string(value.start, value.end, output, output_size);
}

bool youtube_lite_json_key_string_truncated(
    const YoutubeLiteSpan *scope, const char *key,
    char *output, size_t output_size)
{
    YoutubeLiteSpan value;
    return youtube_lite_json_key(scope, key, NULL, &value)
        && lite_json_string_bounded(
            value.start, value.end, output, output_size, true);
}

bool youtube_lite_json_key_string_at(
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
    colon = youtube_lite_json_space(colon, end);
    if (colon >= end || *colon != ':') return false;
    colon = youtube_lite_json_space(colon + 1, end);
    return colon < end && *colon == '"'
        && youtube_lite_json_string(colon, end, output, output_size);
}

/* Large provider responses are retained only after the bounded transport has
   finished, but walking them is still device work. Keep every subsequent
   lexical search resumable too: one search step examines at most 16 KiB of
   candidate positions.
   The helper deliberately matches youtube_lite_json_key's quoted-key contract while
   accepting only bounded string values, so a hostile megabyte string cannot
   turn a successful key match into another unbounded unit. */
YoutubeLiteScanStatus youtube_lite_json_key_string_scan_pump(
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
        if (!youtube_lite_json_key_string_at(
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

YoutubeLiteScanStatus youtube_lite_bytes_scan_pump(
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

bool youtube_lite_text_runs(const YoutubeLiteSpan *scope, const char *key,
                           char *output, size_t output_size)
{
    YoutubeLiteSpan text;
    if (!youtube_lite_json_key(scope, key, NULL, &text) || output_size == 0)
        return false;
    if (youtube_lite_json_key_string_truncated(
            &text, "simpleText", output, output_size)) return true;
    YoutubeLiteSpan runs;
    if (!youtube_lite_json_key(&text, "runs", NULL, &runs)) return false;
    size_t used = 0;
    const char *after = runs.start;
    bool found = false;
    while (after < runs.end && used < output_size - 1u) {
        YoutubeLiteSpan value;
        if (!youtube_lite_json_key(&runs, "text", after, &value)) break;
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
    if (!youtube_lite_json_key(scope, key, NULL, &text)) return false;
    return youtube_lite_json_key_string_truncated(&text, "text", output, output_size)
        || youtube_lite_json_key_string_truncated(
               &text, "simpleText", output, output_size);
}

bool youtube_lite_valid_video_id(const char *id)
{
    size_t length = strnlen(id, YOUTUBE_VIDEO_ID_CAPACITY);
    if (length == 0 || length >= YOUTUBE_VIDEO_ID_CAPACITY) return false;
    for (size_t i = 0; i < length; i++) {
        unsigned char byte = (unsigned char) id[i];
        if (!isalnum(byte) && byte != '-' && byte != '_') return false;
    }
    return true;
}

bool youtube_lite_valid_account_id(const char *id, bool channel)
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

bool youtube_lite_video_duplicate(const YoutubeLiteVideo *videos,
                                 size_t count, const char *id)
{
    for (size_t i = 0; i < count; i++) {
        if (strcmp(videos[i].id, id) == 0) return true;
    }
    return false;
}

/* A JSON key made of ASCII letters can only be spelled literally or
   with at least one \u0040..\u007f escape. Common URL escapes such as
   \u0026 do not qualify. A possible match still needs the ordinary
   member lookup to check its name, depth and value. */
static bool lite_card_key_possible(const YoutubeLiteSpan *renderer,
                                   const char *key)
{
    size_t length = strlen(key);
    /* Keep the prefilter cheaper than a full lookup on escape-heavy
       values. Fall back to the parser when the probe limit is reached. */
    size_t probes = 2u + (size_t) (renderer->end - renderer->start) / 64u;
    if (probes > 128u) probes = 128u;
    const char *at = renderer->start, *end = renderer->end;
    if ((size_t) (end - at) < length) return false;
    size_t anchor = 0;
    while (anchor < length && key[anchor] >= 'a' && key[anchor] <= 'z') anchor++;
    if (anchor == length) return true;
    while ((size_t) (end - at) >= length) {
        const char *hit = memchr(at + anchor, key[anchor],
                                  (size_t) (end - at) - length + 1u);
        if (hit == NULL) break;
        if (!probes || memcmp(hit - anchor, key, length) == 0) return true;
        probes--;
        at = hit - anchor + 1;
    }
    at = renderer->start;
    while (end - at >= 6) {
        at = memchr(at, '\\', (size_t) (end - at) - 5u);
        if (at == NULL) return false;
        if (!probes || (at[1] == 'u' && at[2] == '0' && at[3] == '0'
            && at[4] >= '4' && at[4] <= '7')) return true;
        at++;
        probes--;
    }
    return false;
}

static bool lite_parse_video(const YoutubeLiteSpan *renderer,
                             bool modern, YoutubeLiteVideo *video)
{
    YoutubeLiteVideo parsed = {0};
    if (!youtube_lite_json_key_string(
            renderer, "videoId", parsed.id, sizeof(parsed.id))
        || !youtube_lite_valid_video_id(parsed.id)) return false;
    /* A private or deleted playlist entry still names its video but says
       it cannot be played. Only a playlist page keeps it, as a row its
       owner can remove (youtube_lite_parse_video_renderer). */
    YoutubeLiteSpan playable;
    parsed.unplayable = lite_card_key_possible(renderer, "isPlayable")
        && youtube_lite_json_member(renderer, "isPlayable", &playable)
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
        (void) youtube_lite_text_runs(
            renderer, "thumbnailOverlayTimeStatusRenderer",
            parsed.duration, sizeof(parsed.duration));
    }
    (void) youtube_lite_text_runs(
        renderer, "shortViewCountText",
        parsed.views, sizeof(parsed.views));
    if (!lite_text_object(
            renderer, "publishedTimeText",
            parsed.published, sizeof(parsed.published)))
        (void) youtube_lite_text_runs(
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
    if (!youtube_lite_text_runs(
            renderer, "descriptionSnippet",
            parsed.snippet, sizeof(parsed.snippet))
        && youtube_lite_json_key(
               renderer, "detailedMetadataSnippets", NULL, &snippets)) {
        (void) youtube_lite_text_runs(
            &snippets, "snippetText",
            parsed.snippet, sizeof(parsed.snippet));
    }
    youtube_lite_clamp_snippet(
        parsed.snippet, sizeof(parsed.snippet),
        YOUTUBE_LITE_SNIPPET_BUDGET);
    *video = parsed;
    return true;
}

/* Read an immediate member, not a similarly named field in an endpoint or
   another nested card. Values are skipped with the existing depth-bounded
   scanner; no DOM or general-purpose JSON allocation is needed. */
bool youtube_lite_json_member(const YoutubeLiteSpan *object, const char *name,
                             YoutubeLiteSpan *value)
{
    if (object == NULL || object->start == object->end
        || *object->start != '{') return false;
    JsonCursor at;
    return json_scan_member((JsonCursor) {object->start, object->end},
                            name, LITE_JSON_DEPTH, 256u, &at)
        && youtube_lite_json_span(at.at, at.end, value);
}

bool youtube_lite_member_string(const YoutubeLiteSpan *object, const char *name,
                               char *output, size_t capacity, bool truncate)
{
    YoutubeLiteSpan value;
    return youtube_lite_json_member(object, name, &value)
        && lite_json_string_bounded(
               value.start, value.end, output, capacity, truncate);
}

bool youtube_lite_array_next(const YoutubeLiteSpan *array, const char **cursor,
                            YoutubeLiteSpan *value)
{
    if (array->start == array->end || *array->start != '[') return false;
    const char *at = youtube_lite_json_space(
        *cursor == NULL ? array->start + 1 : *cursor, array->end);
    if (at < array->end && *at == ',') at++;
    at = youtube_lite_json_space(at, array->end);
    if (at == array->end || *at == ']'
        || !youtube_lite_json_span(at, array->end, value)) return false;
    *cursor = value->end;
    return true;
}

static bool lite_parse_lockup(const YoutubeLiteSpan *renderer,
                              YoutubeLiteVideo *video)
{
    YoutubeLiteVideo parsed = {0};
    char type[48];
    if (!youtube_lite_member_string(renderer, "contentType", type, sizeof(type), false)
        || strcmp(type, "LOCKUP_CONTENT_TYPE_VIDEO") != 0
        || !youtube_lite_member_string(renderer, "contentId", parsed.id,
                               sizeof(parsed.id), false)
        || !youtube_lite_valid_video_id(parsed.id)) return false;

    YoutubeLiteSpan metadata, model, title, content, rows;
    if (youtube_lite_json_member(renderer, "metadata", &metadata)
        && youtube_lite_json_member(&metadata, "lockupMetadataViewModel", &model)) {
        if (youtube_lite_json_member(&model, "title", &title))
            (void) youtube_lite_member_string(&title, "content", parsed.title,
                                      sizeof(parsed.title), true);
        if (youtube_lite_json_member(&model, "metadata", &metadata)
            && youtube_lite_json_member(&metadata, "contentMetadataViewModel", &content)
            && youtube_lite_json_member(&content, "metadataRows", &rows)) {
            const char *row_cursor = NULL;
            YoutubeLiteSpan row, parts, part, text;
            /* Rows are channel, then views and age, then a snippet. A
               channel's own tab omits the channel row: its one row holds
               views and age, two parts where a channel row has one. */
            unsigned row_count = 0, single_parts = 0;
            while (row_count < 2u
                   && youtube_lite_array_next(&rows, &row_cursor, &row)) row_count++;
            if (row_count == 1u && youtube_lite_json_member(&row, "metadataParts", &parts)) {
                const char *part_cursor = NULL;
                while (single_parts < 2u
                       && youtube_lite_array_next(&parts, &part_cursor, &part)) single_parts++;
            }
            row_cursor = NULL;
            for (unsigned row_at = 0; row_at < 8u
                 && youtube_lite_array_next(&rows, &row_cursor, &row); row_at++) {
                if (!youtube_lite_json_member(&row, "metadataParts", &parts)) continue;
                unsigned slot = single_parts == 2u ? 1u : row_at;
                const char *part_cursor = NULL;
                for (unsigned part_at = 0; part_at < 8u
                     && youtube_lite_array_next(&parts, &part_cursor, &part); part_at++) {
                    if (!youtube_lite_json_member(&part, "text", &text)) continue;
                    char *output = slot == 0 ? parsed.channel
                        : slot == 1 && part_at == 0 ? parsed.views
                        : slot == 1 && part_at == 1 ? parsed.published
                        : slot == 2 && part_at == 0 ? parsed.snippet : NULL;
                    size_t capacity = slot == 0 ? sizeof(parsed.channel)
                        : slot == 2 ? sizeof(parsed.snippet)
                        : sizeof(parsed.views);
                    if (output != NULL && output[0] == '\0')
                        (void) youtube_lite_member_string(
                            &text, "content", output, capacity, true);
                }
            }
        }
    }
    if (parsed.title[0] == '\0')
        snprintf(parsed.title, sizeof(parsed.title), "YouTube video");
    YoutubeLiteSpan image, badge;
    if (youtube_lite_json_member(renderer, "contentImage", &image)) {
        const char *after = image.start;
        for (unsigned badges = 0; badges < 16u
             && youtube_lite_json_key(&image, "thumbnailBadgeViewModel", after, &badge);
             badges++) {
            char duration[YOUTUBE_LITE_METADATA_LIMIT] = {0};
            char style[48];
            if (youtube_lite_member_string(&badge, "badgeStyle", style,
                                   sizeof(style), false)
                && strstr(style, "BADGE_STYLE_LIVE") != NULL) {
                parsed.broadcast = YOUTUBE_LITE_BROADCAST_LIVE;
                (void) youtube_lite_member_string(&badge, "text", parsed.duration,
                                          sizeof(parsed.duration), true);
                break;
            }
            if (youtube_lite_member_string(&badge, "text", duration,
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
    youtube_lite_clamp_snippet(parsed.snippet, sizeof(parsed.snippet),
                       YOUTUBE_LITE_SNIPPET_BUDGET);
    *video = parsed;
    return true;
}

/* A calendar date in the device's preferred order. */
bool youtube_lite_format_date(unsigned year, unsigned month, unsigned day,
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
    return youtube_lite_format_date(year, month, day, output, output_size);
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
        && youtube_lite_member_string(upcoming, "startTime", seconds, sizeof(seconds),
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
    if (youtube_lite_json_key(renderer, "thumbnailOverlayTimeStatusRenderer",
                      NULL, &status)
        && youtube_lite_member_string(&status, "style", style, sizeof(style),
                              false)) {
        uint8_t broadcast = strcmp(style, "LIVE") == 0
            ? YOUTUBE_LITE_BROADCAST_LIVE
            : strcmp(style, "UPCOMING") == 0
            ? YOUTUBE_LITE_BROADCAST_UPCOMING : YOUTUBE_LITE_BROADCAST_NONE;
        if (broadcast != YOUTUBE_LITE_BROADCAST_NONE) {
            video->broadcast = broadcast;
            video->duration[0] = '\0';
            (void) youtube_lite_text_runs(&status, "text", video->duration,
                                  sizeof(video->duration));
        }
    }
    const char *after = renderer->start;
    YoutubeLiteSpan badge;
    for (unsigned badges = 0; badges < 8u
         && video->broadcast == YOUTUBE_LITE_BROADCAST_NONE
         && youtube_lite_json_key(renderer, "metadataBadgeRenderer", after, &badge);
         badges++) {
        if (youtube_lite_member_string(&badge, "style", style, sizeof(style), false)
            && strcmp(style, "BADGE_STYLE_TYPE_LIVE_NOW") == 0) {
            video->broadcast = YOUTUBE_LITE_BROADCAST_LIVE;
            video->duration[0] = '\0';
            (void) youtube_lite_member_string(&badge, "label", video->duration,
                                      sizeof(video->duration), true);
        }
        after = badge.end;
    }
    bool scheduled = youtube_lite_json_key(renderer, "upcomingEventData", NULL,
                                   &upcoming);
    if (scheduled) video->broadcast = YOUTUBE_LITE_BROADCAST_UPCOMING;
    lite_upcoming_date(scheduled ? &upcoming : NULL, video->published);
}

/* A card, or with `keep_unplayable` also a row for an entry that cannot be
   played. */
bool youtube_lite_parse_video_entry(const YoutubeLiteSpan *renderer,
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
    bool progress = lite_card_key_possible(renderer, "percentDurationWatched")
        && ((youtube_lite_json_key(renderer,
                "thumbnailOverlayResumePlaybackProgressRenderer", NULL, &overlay)
                && youtube_lite_json_member(&overlay, "percentDurationWatched", &value))
            || youtube_lite_json_member(renderer, "percentDurationWatched", &value)
            || (youtube_lite_json_member(renderer, "thumbnailOverlays", &overlay)
                && youtube_lite_json_key(&overlay, "percentDurationWatched", NULL, &value)));
    if (progress
        || (youtube_lite_json_key(renderer, "thumbnailOverlayProgressBarViewModel", NULL, &overlay)
            && youtube_lite_json_member(&overlay, "startPercent", &value))) {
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
    if (youtube_lite_json_key(renderer, "watchEndpoint", NULL, &endpoint)) {
        char id[YOUTUBE_VIDEO_ID_CAPACITY];
        char seconds[32] = {0};
        if (youtube_lite_member_string(&endpoint, "videoId", id, sizeof(id), false)
            && strcmp(id, video->id) == 0
            && youtube_lite_json_member(&endpoint, "startTimeSeconds", &value)) {
            /* A JSON number, or the same text quoted. */
            const char *start = value.start, *end = value.end;
            if (start < end && *start == '"') {
                start = seconds;
                end = youtube_lite_json_string(value.start, value.end, seconds, sizeof(seconds))
                    ? seconds + strlen(seconds) : seconds;
            }
            video->has_resume = youtube_start_seconds_parse(
                start, end, &video->resume_seconds);
        }
    }
    return true;
}

bool youtube_lite_parse_video_renderer(const YoutubeLiteSpan *renderer,
                                      size_t kind, YoutubeLiteVideo *video)
{
    return youtube_lite_parse_video_entry(renderer, kind, false, video);
}

/* New playlist cards share the recommendation renderer. Admit only the
   card's direct playback command, bound to this playlist and this video;
   nested menu actions or unrelated recommendations are not membership. */
bool youtube_lite_playlist_lockup_matches(const YoutubeLiteSpan *renderer,
                                         const char *playlist_id,
                                         const char *video_id)
{
    static const char *const path[] = {
        "rendererContext", "commandContext", "onTap", "innertubeCommand",
        "watchEndpoint"
    };
    YoutubeLiteSpan endpoint = *renderer, next;
    for (size_t at = 0; at < sizeof(path) / sizeof(path[0]); at++) {
        if (!youtube_lite_json_member(&endpoint, path[at], &next)) return false;
        endpoint = next;
    }
    char playlist[YOUTUBE_ACCOUNT_ID_CAPACITY], video[YOUTUBE_VIDEO_ID_CAPACITY];
    return youtube_lite_member_string(&endpoint, "playlistId", playlist, sizeof(playlist), false)
        && strcmp(playlist, playlist_id) == 0
        && youtube_lite_member_string(&endpoint, "videoId", video, sizeof(video), false)
        && strcmp(video, video_id) == 0;
}

/* The opening quote of the first listed key in scope at or after `at`, with
   its value's first byte. Keys are matched whole and outside strings. */
const char *youtube_lite_next_key(const YoutubeLiteSpan *scope, const char *at,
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
            *value = youtube_lite_json_space(scan, scope->end);
            return quote;
        }
    }
    return NULL;
}

bool youtube_lite_next_video_renderer(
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
    while ((key = youtube_lite_next_key(scope, at, keys, key_count, kind, &value)) != NULL) {
        if ((*kind != YOUTUBE_LITE_RENDERER_DESCRIPTION_HEADER
                || (extra_keys & LITE_RENDERER_KEYS_DESCRIPTION))
            && youtube_lite_json_span(value, scope->end, renderer)) return true;
        at = key + 1;
    }
    return false;
}

/* A query parameter, percent-decoded. One that does not fit leaves an empty
   string, unless `truncate` keeps its longest prefix that ends on a UTF-8
   boundary. */
bool youtube_lite_query_value_bounded(const char *url, const char *name,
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
                    if (youtube_lite_hex(value[1], &high)
                        && youtube_lite_hex(value[2], &low)) {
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

bool youtube_lite_query_value(const char *url, const char *name,
                             char *output, size_t output_size)
{
    return youtube_lite_query_value_bounded(url, name, output, output_size, false);
}

/* The search box's text. A query longer than the box holds is cut on a
   UTF-8 boundary; the heading, the request and the next-page link all use
   this same text, so the page shows what was searched. */
void youtube_lite_search_query(const char *url,
                              char output[YOUTUBE_LITE_QUERY_LIMIT])
{
    (void) youtube_lite_query_value_bounded(
        url, "search_query", output, YOUTUBE_LITE_QUERY_LIMIT, true);
}

bool youtube_lite_url_encode(const char *input, char *output,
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

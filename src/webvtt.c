#include "tilefinch/webvtt.h"
#include "tilefinch/utf8_encode.h"

#include <stdbool.h>
#include <string.h>

/* One wire line with its markup removed (tags are stripped as it is read,
   so per-word timing tags do not count). A longer line keeps its first
   bytes, cut on a character boundary. */
#define WEBVTT_LINE_CAPACITY 512u
#define WEBVTT_TEXT_BLOCK_BYTES 4096u
#define WEBVTT_TEXT_BLOCK_LIMIT \
    (WEBVTT_TEXT_POOL_LIMIT / WEBVTT_TEXT_BLOCK_BYTES)

bool webvtt_retry_extension(WebVttRetry *retry,
    uint64_t window_end_us, uint64_t monotonic_us)
{
    if (retry == NULL) return false;
    if (retry->window_end_us != window_end_us) {
        retry->window_end_us = window_end_us;
        retry->attempts = 0;
    }
    if (retry->attempts >= 3u
        || (retry->attempts != 0
            && (monotonic_us < retry->attempted_us
                || monotonic_us - retry->attempted_us < UINT64_C(5000000))))
        return false;
    retry->attempted_us = monotonic_us;
    retry->attempts++;
    return true;
}

typedef struct {
    uint32_t start_ms;
    uint32_t end_ms;
    uint16_t text_offset;
    uint8_t text_block;
    uint8_t text_length;
} WebVttCue;

struct WebVttDocument {
    Budget *budget;
    uint64_t minimum_time_us;
    bool truncated;
    uint16_t bridge_ms;
    size_t count;
    WebVttCue cues[WEBVTT_CUE_LIMIT];
    char *text_blocks[WEBVTT_TEXT_BLOCK_LIMIT];
    uint16_t text_block_used;
    uint8_t text_block_count;
};

struct WebVttBuilder {
    Budget *budget;
    WebVttDocument *document;
    uint64_t start_us;
    uint64_t end_us;
    size_t wire_bytes;
    size_t line_length;
    size_t cue_text_length;
    bool have_timing;
    bool line_overflow;
    bool line_in_tag;
    bool line_had_markup;
    bool previous_was_cr;
    bool authored;
    bool need_signature;
    bool invalid;
    bool skip_block;
    bool truncated;
    unsigned char line[WEBVTT_LINE_CAPACITY];
    char cue_text[WEBVTT_TEXT_CAPACITY];
};

_Static_assert(sizeof(WebVttDocument) < 32u * 1024u,
               "subtitle document exceeded its PSP bound");
_Static_assert(WEBVTT_TEXT_BLOCK_LIMIT <= UINT8_MAX,
               "subtitle text block index overflow");
_Static_assert(WEBVTT_TEXT_BLOCK_LIMIT - 1u <= UINT8_MAX
                   && WEBVTT_TEXT_BLOCK_BYTES - 1u <= UINT16_MAX
                   && WEBVTT_TEXT_CAPACITY - 1u <= UINT8_MAX,
               "subtitle cue text location exceeds its fields");
_Static_assert(sizeof(WebVttCue) == 12u,
               "subtitle cue outgrew its 12-byte record");

static unsigned subtitle_cue_block(const WebVttCue *cue)
{
    return cue == NULL ? 0u : cue->text_block;
}

static size_t subtitle_cue_offset(const WebVttCue *cue)
{
    return cue == NULL ? 0u : cue->text_offset;
}

static bool subtitle_digits(
    const unsigned char *text, size_t length, size_t *cursor,
    unsigned digits, unsigned *value)
{
    if (text == NULL || cursor == NULL || value == NULL
        || digits == 0 || *cursor > length || digits > length - *cursor)
        return false;
    unsigned result = 0;
    for (unsigned at = 0; at < digits; at++) {
        unsigned char byte = text[*cursor + at];
        if (byte < '0' || byte > '9') return false;
        result = result * 10u + (unsigned) (byte - '0');
    }
    *cursor += digits;
    *value = result;
    return true;
}

static bool subtitle_timestamp(
    const unsigned char *text, size_t length, uint64_t *time_us)
{
    if (text == NULL || time_us == NULL || length < 9u) return false;
    size_t cursor = 0;
    unsigned first = 0, minutes = 0, seconds = 0, millis = 0;
    unsigned first_digits = 0;
    while (cursor + first_digits < length
           && text[cursor + first_digits] >= '0'
           && text[cursor + first_digits] <= '9'
           && first_digits < 3u) first_digits++;
    if (first_digits == 0
        || !subtitle_digits(text, length, &cursor, first_digits, &first)
        || cursor >= length || text[cursor++] != ':') return false;
    if (cursor + 3u < length && text[cursor + 2u] == ':') {
        if (!subtitle_digits(text, length, &cursor, 2u, &minutes)
            || cursor >= length || text[cursor++] != ':') return false;
    } else {
        minutes = first;
        first = 0;
    }
    if (!subtitle_digits(text, length, &cursor, 2u, &seconds)
        || cursor >= length
        || (text[cursor] != '.' && text[cursor] != ',')) return false;
    cursor++;
    if (!subtitle_digits(text, length, &cursor, 3u, &millis)
        || cursor != length || minutes >= 60u || seconds >= 60u) return false;
    uint64_t total_seconds = (uint64_t) first * 3600u
        + (uint64_t) minutes * 60u + seconds;
    *time_us = total_seconds * UINT64_C(1000000)
        + (uint64_t) millis * 1000u;
    return true;
}

static bool subtitle_space(unsigned char c)
{
    return c == ' ' || c == '\t';
}

static bool subtitle_timing(
    const unsigned char *line, size_t length,
    uint64_t *start_us, uint64_t *end_us)
{
    size_t at = 0;
    while (at < length && subtitle_space(line[at])) at++;
    size_t start = at;
    while (at < length && !subtitle_space(line[at])) at++;
    size_t first_length = at - start;
    while (at < length && subtitle_space(line[at])) at++;
    if (length - at < 4u || memcmp(line + at, "-->", 3u) != 0
        || !subtitle_space(line[at + 3u])) return false;
    at += 4u;
    while (at < length && subtitle_space(line[at])) at++;
    size_t end_start = at;
    size_t end_length = 0;
    while (end_start + end_length < length
           && !subtitle_space(line[end_start + end_length])) end_length++;
    return subtitle_timestamp(line + start, first_length, start_us)
        && subtitle_timestamp(line + end_start, end_length, end_us)
        && *end_us > *start_us;
}

static void subtitle_append_text(
    char output[WEBVTT_TEXT_CAPACITY], size_t *used,
    const unsigned char *line, size_t length)
{
    if (output == NULL || used == NULL || line == NULL) return;
    bool in_tag = false;
    if (*used != 0 && *used + 1u < WEBVTT_TEXT_CAPACITY)
        output[(*used)++] = ' ';
    for (size_t at = 0; at < length
         && *used + 1u < WEBVTT_TEXT_CAPACITY; at++) {
        unsigned char byte = line[at];
        if (byte == '<') { in_tag = true; continue; }
        if (byte == '>' && in_tag) { in_tag = false; continue; }
        if (in_tag) continue;
        /* Timed-text uses zero-width spaces around styled fragments. They
           are presentation metadata, not caption glyphs. */
        if (at + 2u < length && byte == 0xe2u
            && line[at + 1u] == 0x80u && line[at + 2u] == 0x8bu) {
            at += 2u;
            continue;
        }
        if (byte != '&') {
            output[(*used)++] = (char) byte;
            continue;
        }
        static const struct { const char *entity, *text; } entities[] = {
            {"&amp;", "&"}, {"&lt;", "<"}, {"&gt;", ">"},
            {"&quot;", "\""}, {"&#39;", "'"}, {"&apos;", "'"},
            {"&nbsp;", "\xc2\xa0"}, {"&lrm;", "\xe2\x80\x8e"},
            {"&rlm;", "\xe2\x80\x8f"}
        };
        bool decoded = false;
        for (size_t entity = 0;
             entity < sizeof(entities) / sizeof(entities[0]); entity++) {
            size_t entity_length = strlen(entities[entity].entity);
            if (entity_length <= length - at
                && memcmp(line + at, entities[entity].entity,
                          entity_length) == 0) {
                size_t bytes = strlen(entities[entity].text);
                if (bytes >= WEBVTT_TEXT_CAPACITY - *used) {
                    output[*used] = '\0';
                    return;
                }
                memcpy(output + *used, entities[entity].text, bytes);
                *used += bytes;
                at += entity_length - 1u;
                decoded = true;
                break;
            }
        }
        if (!decoded) output[(*used)++] = (char) byte;
    }
    output[*used] = '\0';
}

static void subtitle_builder_reset_cue(WebVttBuilder *builder)
{
    if (builder == NULL) return;
    builder->have_timing = false;
    builder->start_us = 0;
    builder->end_us = 0;
    builder->cue_text_length = 0;
    builder->cue_text[0] = '\0';
}

static void subtitle_builder_finish_cue(WebVttBuilder *builder)
{
    if (builder == NULL || !builder->have_timing) return;
    /* Once a cue was refused, a later (shorter) one must not be kept: the
       window would end after a cue it does not hold. */
    if (builder->truncated) {
        subtitle_builder_reset_cue(builder);
        return;
    }
    WebVttDocument *document = builder->document;
    size_t first = 0;
    size_t last = builder->cue_text_length;
    while (first < last
           && (builder->cue_text[first] == ' '
               || builder->cue_text[first] == '\t')) first++;
    while (last > first
           && (builder->cue_text[last - 1u] == ' '
               || builder->cue_text[last - 1u] == '\t')) last--;
    /* Text cut at the capacity can end inside a character. */
    last = first + tilefinch_utf8_complete_prefix(
        builder->cue_text + first, last - first);
    size_t length = last - first;
    if (length == 0 || builder->end_us <= builder->document->minimum_time_us) {
        subtitle_builder_reset_cue(builder);
        return;
    }
    uint64_t start_ms64 = builder->start_us / 1000u;
    uint64_t end_ms64 = (builder->end_us + 999u) / 1000u;
    if (start_ms64 > UINT32_MAX || end_ms64 > UINT32_MAX) {
        builder->truncated = true;
        subtitle_builder_reset_cue(builder);
        return;
    }
    uint32_t start_ms = (uint32_t) start_ms64;
    uint32_t end_ms = (uint32_t) end_ms64;
    if (document->count != 0) {
        const WebVttCue *previous =
            &document->cues[document->count - 1u];
        unsigned previous_block = subtitle_cue_block(previous);
        if (previous->start_ms == start_ms && previous->end_ms == end_ms
            && previous->text_length == length
            && previous_block < document->text_block_count
            && memcmp(document->text_blocks[previous_block]
                          + subtitle_cue_offset(previous),
                      builder->cue_text + first, length) == 0) {
            subtitle_builder_reset_cue(builder);
            return;
        }
    }
    if (document->count >= WEBVTT_CUE_LIMIT) {
        builder->truncated = true;
        subtitle_builder_reset_cue(builder);
        return;
    }
    if (document->text_block_count == 0u
        || length + 1u > WEBVTT_TEXT_BLOCK_BYTES
                              - document->text_block_used) {
        if (document->text_block_count
                >= WEBVTT_TEXT_BLOCK_LIMIT) {
            builder->truncated = true;
            subtitle_builder_reset_cue(builder);
            return;
        }
        char *block = budget_malloc_category(
            document->budget, BUDGET_CATEGORY_SESSION,
            WEBVTT_TEXT_BLOCK_BYTES);
        if (block == NULL) {
            builder->truncated = true;
            subtitle_builder_reset_cue(builder);
            return;
        }
        document->text_blocks[document->text_block_count++] = block;
        document->text_block_used = 0u;
    }
    WebVttCue *cue = &document->cues[document->count++];
    cue->start_ms = start_ms;
    cue->end_ms = end_ms;
    unsigned text_block = (unsigned) document->text_block_count - 1u;
    cue->text_block = (uint8_t) text_block;
    cue->text_offset = document->text_block_used;
    cue->text_length = (uint8_t) length;
    char *destination = document->text_blocks[text_block]
        + document->text_block_used;
    memcpy(destination,
           builder->cue_text + first, length);
    destination[length] = '\0';
    document->text_block_used += (uint16_t) (length + 1u);
    subtitle_builder_reset_cue(builder);
}

static void subtitle_builder_line(
    WebVttBuilder *builder,
    const unsigned char *line, size_t length)
{
    if (builder == NULL) return;
    if (builder->need_signature) {
        builder->need_signature = false;
        if (length >= 3u && !memcmp(line, "\xef\xbb\xbf", 3u)) {
            line += 3u;
            length -= 3u;
        }
        builder->invalid = length < 6u || memcmp(line, "WEBVTT", 6u)
            || (length > 6u && !subtitle_space(line[6]));
        builder->skip_block = true;
        return;
    }
    if (length == 0) {
        builder->skip_block = false;
        subtitle_builder_finish_cue(builder);
        return;
    }
    if (builder->skip_block) return;
    if (builder->authored && !builder->have_timing
        && ((length >= 4u && !memcmp(line, "NOTE", 4u)
             && (length == 4u || subtitle_space(line[4])))
            || (length == 5u && !memcmp(line, "STYLE", 5u))
            || (length == 6u && !memcmp(line, "REGION", 6u)))) {
        builder->skip_block = true;
        return;
    }
    uint64_t start_us = 0, end_us = 0;
    if (subtitle_timing(line, length, &start_us, &end_us)) {
        subtitle_builder_finish_cue(builder);
        builder->have_timing = true;
        builder->start_us = start_us;
        builder->end_us = end_us;
        return;
    }
    if (builder->have_timing)
        subtitle_append_text(
            builder->cue_text, &builder->cue_text_length, line, length);
}

static void subtitle_builder_end_line(WebVttBuilder *builder)
{
    size_t length = builder->line_length;
    if (builder->line_overflow)
        length = tilefinch_utf8_complete_prefix(
            (const char *) builder->line, length);
    /* A line of markup alone is a text line with no text, not the blank
       line that ends a cue. */
    if (length != 0 || !builder->line_had_markup)
        subtitle_builder_line(builder, builder->line, length);
    builder->line_length = 0;
    builder->line_overflow = false;
    builder->line_in_tag = false;
    builder->line_had_markup = false;
}

static WebVttBuilder *builder_create(
    Budget *budget, uint64_t minimum_time_us, bool authored, uint16_t bridge_ms)
{
    if (budget == NULL) return NULL;
    WebVttBuilder *builder = budget_malloc_category(
        budget, BUDGET_CATEGORY_SESSION, sizeof(*builder));
    if (builder == NULL) return NULL;
    memset(builder, 0, sizeof(*builder));
    builder->document = budget_malloc_category(
        budget, BUDGET_CATEGORY_SESSION, sizeof(*builder->document));
    if (builder->document == NULL) {
        budget_free(budget, builder);
        return NULL;
    }
    builder->budget = budget;
    builder->document->budget = budget;
    builder->document->count = 0;
    builder->document->text_block_count = 0u;
    builder->document->text_block_used = 0u;
    builder->document->minimum_time_us = minimum_time_us;
    builder->document->truncated = false;
    builder->document->bridge_ms = bridge_ms;
    builder->authored = authored;
    builder->need_signature = authored;
    return builder;
}

WebVttBuilder *webvtt_builder_create(
    Budget *budget, uint64_t minimum_time_us)
{
    return builder_create(budget, minimum_time_us, true, 0);
}

WebVttBuilder *webvtt_builder_create_generated(
    Budget *budget, uint64_t minimum_time_us, uint16_t bridge_ms)
{
    return builder_create(budget, minimum_time_us, false, bridge_ms);
}

bool webvtt_builder_feed(
    WebVttBuilder *builder, const unsigned char *bytes,
    size_t length)
{
    if (builder == NULL || builder->invalid || (bytes == NULL && length != 0)
        || length > WEBVTT_WIRE_LIMIT - builder->wire_bytes)
        return false;
    builder->wire_bytes += length;
    /* Nothing after a refused cue is retained; do not parse it. */
    if (builder->truncated) return true;
    for (size_t at = 0; at < length; at++) {
        unsigned char byte = bytes[at];
        if (byte == '\n' && builder->previous_was_cr) {
            builder->previous_was_cr = false;
            continue;
        }
        if (byte == '\r' || byte == '\n') {
            subtitle_builder_end_line(builder);
            if (builder->invalid) return false;
            builder->previous_was_cr = byte == '\r';
            continue;
        }
        builder->previous_was_cr = false;
        /* WebVTT markup (<c>, <b>, per-word <00:00:01.120> timing) is not
           caption text; a literal '<' in text is written &lt;. Timing lines
           hold no '<', so their "-->" is kept. */
        if (byte == '<' && !builder->need_signature) {
            builder->line_in_tag = true;
            builder->line_had_markup = true;
        }
        if (builder->line_in_tag) {
            if (byte == '>') builder->line_in_tag = false;
            continue;
        }
        if (builder->line_length < sizeof(builder->line))
            builder->line[builder->line_length++] = byte;
        else
            builder->line_overflow = true;
    }
    return true;
}

bool webvtt_builder_full(const WebVttBuilder *builder)
{
    return builder != NULL && builder->truncated;
}

WebVttDocument *webvtt_builder_finish(
    WebVttBuilder *builder)
{
    if (builder == NULL) return NULL;
    if (builder->line_length != 0 || builder->line_had_markup)
        subtitle_builder_end_line(builder);
    subtitle_builder_finish_cue(builder);
    WebVttDocument *document = builder->document;
    document->truncated = builder->truncated;
    builder->document = NULL;
    Budget *budget = builder->budget;
    budget_free(budget, builder);
    if (document->count == 0) {
        webvtt_destroy(document);
        return NULL;
    }
    return document;
}

void webvtt_builder_destroy(WebVttBuilder *builder)
{
    if (builder == NULL) return;
    Budget *budget = builder->budget;
    webvtt_destroy(builder->document);
    budget_free(budget, builder);
}

void webvtt_destroy(WebVttDocument *document)
{
    if (document == NULL) return;
    Budget *budget = document->budget;
    size_t count = document->text_block_count;
    if (count > WEBVTT_TEXT_BLOCK_LIMIT)
        count = WEBVTT_TEXT_BLOCK_LIMIT;
    for (size_t at = 0; at < count; at++)
        budget_free(budget, document->text_blocks[at]);
    budget_free(budget, document);
}

const char *webvtt_text_at(
    const WebVttDocument *document, uint64_t time_us,
    size_t *cursor)
{
    if (document == NULL || cursor == NULL || document->count == 0)
        return NULL;
    uint64_t time_ms64 = time_us / 1000u;
    if (time_ms64 > UINT32_MAX) return NULL;
    uint32_t time_ms = (uint32_t) time_ms64;
    size_t at = *cursor <= document->count ? *cursor : 0;
    /* `cursor` names either the active cue or the next cue during a gap. Only
       restart the bounded search after a genuine backward seek; treating a
       normal inter-cue gap as a seek made every gap rescan the document. */
    if (at != 0 && time_ms < document->cues[at - 1u].end_ms) at = 0;
    while (at < document->count && time_ms >= document->cues[at].end_ms)
        at++;
    *cursor = at;
    if (at >= document->count) return NULL;
    if (time_ms < document->cues[at].start_ms) {
        /* Hold a generated caption for the whole gap or not at all, so
           the caption background cannot blink midway through a pause. */
        if (at == 0u || !document->bridge_ms)
            return NULL;
        const WebVttCue *previous = &document->cues[at - 1u];
        const WebVttCue *next = &document->cues[at];
        if (time_ms < previous->end_ms
            || next->start_ms < previous->end_ms
            || next->start_ms - previous->end_ms > document->bridge_ms)
            return NULL;
        unsigned previous_block = subtitle_cue_block(previous);
        if (previous_block >= document->text_block_count) return NULL;
        return document->text_blocks[previous_block]
            + subtitle_cue_offset(previous);
    }
    const WebVttCue *cue = &document->cues[at];
    unsigned block = subtitle_cue_block(cue);
    if (block >= document->text_block_count) return NULL;
    return document->text_blocks[block] + subtitle_cue_offset(cue);
}

size_t webvtt_cue_count(
    const WebVttDocument *document)
{
    return document == NULL ? 0u : document->count;
}

bool webvtt_window(const WebVttDocument *document, WebVttWindow *window)
{
    if (document == NULL || window == NULL || document->count == 0)
        return false;
    *window = (WebVttWindow) {
        .start_us = document->minimum_time_us,
        .end_us = (uint64_t) document->cues[document->count - 1u].end_ms
            * 1000u,
        .truncated = document->truncated
    };
    return true;
}

WebVttWindowAction webvtt_window_action(
    const WebVttDocument *document, uint64_t time_us,
    uint64_t lead_us)
{
    WebVttWindow window;
    if (!webvtt_window(document, &window))
        return WEBVTT_WINDOW_KEEP;
    /* The builder discarded every cue that ended before the window start,
       so a seek back past it has nothing to show from this document. */
    if (time_us < window.start_us) return WEBVTT_WINDOW_RELOAD;
    if (window.truncated
        && (time_us >= window.end_us || window.end_us - time_us <= lead_us))
        return WEBVTT_WINDOW_EXTEND;
    return WEBVTT_WINDOW_KEEP;
}

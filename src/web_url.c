#include "web_url.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* libunicode.h needs cutils.h first. */
#include "cutils.h"
#include "libunicode.h"

#include "tilefinch/url.h"

typedef struct {
    const char *at, *end;
} Span;

static bool text_room(WebUrlText *text, size_t extra)
{
    if (text->failed) return false;
    if (extra < text->capacity - text->length) return true;
    size_t need = text->length + extra + 1u;
    if (text->budget == NULL || need <= extra) {
        text->failed = true;
        return false;
    }
    size_t capacity = text->capacity < 64u ? 64u : text->capacity;
    while (capacity < need)
        capacity = capacity > SIZE_MAX / 2u ? need : capacity * 2u;
    char *data = budget_realloc(text->budget, text->data, capacity);
    if (data == NULL) {
        text->failed = true;
        return false;
    }
    text->data = data;
    text->capacity = capacity;
    return true;
}

static void put(WebUrlText *text, const char *value, size_t length)
{
    if (!text_room(text, length)) return;
    memcpy(text->data + text->length, value, length);
    text->length += length;
    text->data[text->length] = '\0';
}

static void put_byte(WebUrlText *text, char value)
{
    put(text, &value, 1u);
}

static void put_span(WebUrlText *text, Span span)
{
    if (span.at < span.end) put(text, span.at, (size_t) (span.end - span.at));
}

static void text_cut(WebUrlText *text, size_t length)
{
    if (text->failed || text->data == NULL) return;
    text->length = length;
    text->data[length] = '\0';
}

void web_url_text_free(WebUrlText *text)
{
    if (text->budget != NULL) budget_free(text->budget, text->data);
    text->data = NULL;
    text->length = text->capacity = 0;
}

static bool one_of(char value, const char *set)
{
    return value != '\0' && strchr(set, value) != NULL;
}

/* The percent-encode sets, beyond C0 controls and everything past '~'. */
static const char set_opaque[] = "";
static const char set_fragment[] = " \"<>`";
static const char set_query[] = " \"#<>";
static const char set_special_query[] = " \"#<>'";
static const char set_path[] = " \"#<>?^`{}";
static const char set_userinfo[] = " \"#<>?^`{}/:;=@[\\]|";

static void put_encoded(WebUrlText *text, Span span, const char *set)
{
    static const char hex[] = "0123456789ABCDEF";
    while (span.at < span.end && !text->failed) {
        Span plain = {span.at, span.at};
        while (plain.end < span.end && (unsigned char) *plain.end >= 0x20u
               && (unsigned char) *plain.end < 0x7fu
               && !one_of(*plain.end, set)) plain.end++;
        put_span(text, plain);
        span.at = plain.end;
        if (span.at < span.end) {
            unsigned char byte = (unsigned char) *span.at++;
            char escape[3] = {'%', hex[byte >> 4], hex[byte & 15u]};
            put(text, escape, sizeof(escape));
        }
    }
}

static bool ascii_digit(char value)
{
    return value >= '0' && value <= '9';
}

static char ascii_lower(char value)
{
    return value >= 'A' && value <= 'Z' ? (char) (value + 32) : value;
}

static bool ascii_alpha(char value)
{
    return ascii_lower(value) >= 'a' && ascii_lower(value) <= 'z';
}

/* `word` is lower case. */
static bool span_is(Span span, const char *word, size_t length)
{
    if ((size_t) (span.end - span.at) != length) return false;
    for (size_t i = 0; i < length; i++)
        if (ascii_lower(span.at[i]) != word[i]) return false;
    return true;
}

/* The scheme's default port, 0 for file, or -1 when it is not special. */
static long special_port(Span scheme)
{
    if (span_is(scheme, "https", 5) || span_is(scheme, "wss", 3)) return 443;
    if (span_is(scheme, "http", 4) || span_is(scheme, "ws", 2)) return 80;
    if (span_is(scheme, "ftp", 3)) return 21;
    return span_is(scheme, "file", 4) ? 0 : -1;
}

/* The scheme's characters at the start of `input`; empty when it starts
   with something else. */
static Span scheme_characters(Span input)
{
    Span scheme = {input.at, input.at};
    if (input.at < input.end && ascii_alpha(*input.at))
        do scheme.end++;
        while (scheme.end < input.end
               && (ascii_alpha(*scheme.end) || ascii_digit(*scheme.end)
                   || one_of(*scheme.end, "+-.")));
    return scheme;
}

static void put_scheme(WebUrlText *text, Span scheme, WebUrlParts *parts)
{
    while (scheme.at < scheme.end) put_byte(text, ascii_lower(*scheme.at++));
    put_byte(text, ':');
    parts->protocol_end = text->length;
}

static bool slash(char value, bool special)
{
    return value == '/' || (special && value == '\\');
}

/* A file path's "c:" or "c|", followed by a delimiter or nothing. */
static bool drive_letter(Span span)
{
    return span.end - span.at >= 2 && ascii_alpha(span.at[0])
        && (span.at[1] == ':' || span.at[1] == '|')
        && (span.end - span.at == 2 || one_of(span.at[2], "/\\?#"));
}

/* Removes the last segment of the path that starts at `start`; a drive
   letter stays. */
static void path_shorten(WebUrlText *text, size_t start, bool file)
{
    if (text->failed) return;
    size_t end = text->length;
    if (file && end == start + 3u
        && drive_letter((Span) {text->data + start + 1u, text->data + end}))
        return;
    while (end > start && text->data[end - 1u] != '/') end--;
    if (end > start) text_cut(text, end - 1u);
}

/* 1 for the segment ".", 2 for "..", where %2e is a dot; otherwise 0. */
static unsigned dot_segment(Span span)
{
    unsigned dots = 0;
    while (span.at < span.end) {
        if (*span.at == '.') span.at++;
        else if (span.end - span.at >= 3 && span.at[0] == '%'
                 && span.at[1] == '2' && ascii_lower(span.at[2]) == 'e')
            span.at += 3;
        else return 0;
        if (++dots > 2u) return 0;
    }
    return dots;
}

/* Appends input's segments to the path that starts at `start`. */
static void path_append(WebUrlText *text, size_t start, Span input,
                        bool special, bool file)
{
    if (input.at == input.end && !special) return;
    if (input.at < input.end && slash(*input.at, special)) input.at++;
    for (;;) {
        Span segment = {input.at, input.at};
        while (segment.end < input.end && !slash(*segment.end, special))
            segment.end++;
        bool last = segment.end == input.end;
        unsigned dots = dot_segment(segment);
        if (dots == 2u) path_shorten(text, start, file);
        if (dots == 0) {
            bool drive = file && text->length == start
                && segment.end - segment.at == 2 && drive_letter(segment);
            put_byte(text, '/');
            put_encoded(text, segment, set_path);
            if (drive && !text->failed) text->data[text->length - 1u] = ':';
        } else if (last) {
            put_byte(text, '/');
        }
        if (last) return;
        input.at = segment.end + 1;
    }
}

static bool ipv6_parse(Span span, uint16_t groups[8])
{
    unsigned count = 0, gap = 8;
    const char *at = span.at;
    if (at < span.end && *at == ':') {
        if (span.end - at < 2 || at[1] != ':') return false;
        at++;
    }
    while (at < span.end) {
        if (count == 8u) return false;
        if (*at == ':') {
            if (gap != 8u) return false;
            gap = count;
            at++;
            continue;
        }
        const char *start = at;
        unsigned value = 0;
        int digit;
        while (at < span.end && at - start < 4
               && (digit = tilefinch_hex_digit((unsigned char) *at)) >= 0) {
            value = value * 16u + (unsigned) digit;
            at++;
        }
        if (at == start) return false;
        if (at < span.end && *at == '.') {
            /* The last 32 bits as four decimal numbers. */
            if (count > 6u) return false;
            at = start;
            for (unsigned part = 0; part < 4u; part++) {
                if (part != 0 && (at == span.end || *at++ != '.'))
                    return false;
                const char *first = at;
                unsigned number = 0;
                while (at < span.end && ascii_digit(*at)) {
                    if (at > first && *first == '0') return false;
                    number = number * 10u + (unsigned) (*at++ - '0');
                    if (number > 255u) return false;
                }
                if (at == first) return false;
                if (part % 2u == 0) groups[count] = (uint16_t) (number << 8);
                else groups[count++] |= (uint16_t) number;
            }
            if (at != span.end) return false;
            break;
        }
        groups[count++] = (uint16_t) value;
        if (at == span.end) break;
        if (*at++ != ':' || at == span.end) return false;
    }
    if (gap == 8u) return count == 8u;
    if (count == 8u) return false;
    unsigned moved = count - gap;
    memmove(groups + 8u - moved, groups + gap, moved * sizeof(groups[0]));
    memset(groups + gap, 0, (8u - count) * sizeof(groups[0]));
    return true;
}

static void put_ipv6(WebUrlText *text, const uint16_t groups[8])
{
    /* The longest run of zeros, if it is longer than one, is "::". */
    unsigned best = 8, best_length = 1;
    for (unsigned i = 0; i < 8u; i++) {
        unsigned run = 0;
        while (i + run < 8u && groups[i + run] == 0) run++;
        if (run > best_length) {
            best = i;
            best_length = run;
        }
    }
    put_byte(text, '[');
    for (unsigned i = 0; i < 8u; i++) {
        if (i == best) {
            put(text, "::", 2u);
            i += best_length - 1u;
            continue;
        }
        char group[8];
        int length = snprintf(group, sizeof(group), "%x%s",
                              (unsigned) groups[i],
                              i == 7u || i + 1u == best ? "" : ":");
        put(text, group, (size_t) length);
    }
    put_byte(text, ']');
}

/* A name outside ASCII is held as code points; no resolver takes one near
   this long. */
#define IDNA_POINTS 256u

typedef struct {
    uint32_t points[IDNA_POINTS];
} IdnaPoints;

/* unicode_normalize's one growing buffer. */
static void *idna_realloc(void *opaque, void *pointer, size_t size)
{
    (void) pointer;
    IdnaPoints *arena = opaque;
    return size == 0 || size > sizeof(arena->points) ? NULL : arena->points;
}

/* RFC 3492: one label's ASCII form, after "xn--". */
static void put_punycode(WebUrlText *text, const uint32_t *points,
                         size_t count)
{
    uint32_t next = 128, delta = 0, basic = 0;
    unsigned bias = 72;
    for (size_t i = 0; i < count; i++)
        if (points[i] < 128u) {
            put_byte(text, (char) points[i]);
            basic++;
        }
    if (basic != 0) put_byte(text, '-');
    for (uint32_t done = basic; done < count;) {
        uint32_t lowest = UINT32_MAX;
        for (size_t i = 0; i < count; i++)
            if (points[i] >= next && points[i] < lowest) lowest = points[i];
        delta += (lowest - next) * (done + 1u);
        next = lowest;
        for (size_t i = 0; i < count; i++) {
            if (points[i] < next) delta++;
            if (points[i] != next) continue;
            uint32_t rest = delta;
            for (unsigned k = 36;; k += 36u) {
                unsigned limit = k <= bias ? 1u
                    : k >= bias + 26u ? 26u : k - bias;
                unsigned digit = rest < limit ? (unsigned) rest
                    : limit + (unsigned) (rest - limit) % (36u - limit);
                put_byte(text, (char) (digit < 26u ? 'a' + (int) digit
                                       : '0' + (int) digit - 26));
                if (rest < limit) break;
                rest = (rest - limit) / (36u - limit);
            }
            delta = done == basic ? delta / 700u : delta / 2u;
            done++;
            delta += delta / done;
            bias = 0;
            while (delta > 455u) {
                delta /= 35u;
                bias += 36u;
            }
            bias += (unsigned) (36u * delta / (delta + 38u));
            delta = 0;
        }
        delta++;
        next++;
    }
}

/* What UTS 46's mapping leaves out of a name. */
static bool idna_ignored(uint32_t c)
{
    return c == 0xadu || c == 0x34fu || c == 0x200bu || c == 0x2060u
        || c == 0x2064u || c == 0xfeffu || (c >= 0x180bu && c <= 0x180fu)
        || (c >= 0xfe00u && c <= 0xfe0fu);
}

/* What no name may hold. A joiner is refused too: whether it is allowed
   depends on its neighbours. */
static bool idna_refused(uint32_t c)
{
    return (c >= 0x80u && c < 0xa0u) || (c >= 0x2000u && c <= 0x206fu)
        || (c >= 0x2ff0u && c <= 0x2fffu) || (c >= 0xd800u && c <= 0xf8ffu)
        || (c >= 0xfff0u && c <= 0xffffu) || (c & 0xfffeu) == 0xfffeu
        || c >= 0xe0000u;
}

static uint32_t lower_point(uint32_t c)
{
    uint32_t lower[LRE_CC_RES_LEN_MAX];
    return lre_case_conv(lower, c, 1) == 1 ? lower[0] : c;
}

/* Rewrites the UTF-8 host at `start` as its ASCII form: UTS 46's mapping,
   by lower case and NFKC, then Punycode for each label that needs it.
   Out of line: only such a name pays for the frame. */
#if defined(__GNUC__)
__attribute__((noinline))
#endif
static bool host_to_ascii(WebUrlText *text, size_t start)
{
    uint32_t points[IDNA_POINTS];
    IdnaPoints arena;
    size_t count = 0;
    const uint8_t *at = (const uint8_t *) text->data + start,
        *end = (const uint8_t *) text->data + text->length;
    while (at < end) {
        const uint8_t *next;
        int c = unicode_from_utf8(at, (int) (end - at), &next);
        if (c < 0) return false;
        at = next;
        if (idna_ignored((uint32_t) c)) continue;
        if (count == IDNA_POINTS) return false;
        points[count++] = lower_point((uint32_t) c);
    }
    uint32_t *normal = NULL;
    int length = count == 0 ? 0 : unicode_normalize(
        &normal, points, (int) count, UNICODE_NFKC, &arena, idna_realloc);
    if (length <= 0) return false;
    text_cut(text, start);
    size_t label = 0;
    bool ascii = true;
    for (size_t i = 0; i <= (size_t) length; i++) {
        uint32_t c = i == (size_t) length ? '.' : lower_point(normal[i]);
        if (c == 0x3002u) c = '.';
        if (c != '.') {
            if (idna_refused(c)) return false;
            if (c >= 0x80u) ascii = false;
            normal[i] = c;
            continue;
        }
        if (ascii) {
            for (; label < i; label++) put_byte(text, (char) normal[label]);
        } else {
            put(text, "xn--", 4u);
            put_punycode(text, normal + label, i - label);
        }
        if (i < (size_t) length) put_byte(text, '.');
        label = i + 1u;
        ascii = true;
    }
    return !text->failed;
}

static bool put_host(WebUrlText *text, Span host, bool special)
{
    size_t start = text->length;
    if (host.at < host.end && *host.at == '[') {
        uint16_t groups[8];
        if (host.end[-1] != ']'
            || !ipv6_parse((Span) {host.at + 1, host.end - 1}, groups))
            return false;
        put_ipv6(text, groups);
        return !text->failed;
    }
    if (!special) {
        for (const char *at = host.at; at < host.end; at++)
            if (*at == '\0' || one_of(*at, "\t\n\r #/:<>?@[\\]^|"))
                return false;
        put_encoded(text, host, set_opaque);
        return !text->failed;
    }
    bool ascii = true;
    while (host.at < host.end) {
        char byte = *host.at++;
        int high = -1, low = -1;
        if (byte == '%' && host.end - host.at >= 2) {
            high = tilefinch_hex_digit((unsigned char) host.at[0]);
            low = tilefinch_hex_digit((unsigned char) host.at[1]);
        }
        if (high >= 0 && low >= 0) {
            byte = (char) (high * 16 + low);
            host.at += 2;
        }
        if ((unsigned char) byte >= 0x80u) ascii = false;
        put_byte(text, ascii_lower(byte));
    }
    if (text->failed || (!ascii && !host_to_ascii(text, start))) return false;
    for (size_t i = start; i < text->length; i++) {
        unsigned char byte = (unsigned char) text->data[i];
        if (byte <= 0x20u || byte >= 0x7fu
            || one_of((char) byte, "#%/:<>?@[\\]^|")) return false;
    }
    unsigned char address[4];
    TilefinchHostIpv4 kind = tilefinch_host_ipv4(
        text->data + start, text->length - start, address);
    if (kind == TILEFINCH_HOST_IPV4_ADDRESS) {
        char quad[16];
        int length = snprintf(quad, sizeof(quad), "%u.%u.%u.%u",
                              (unsigned) address[0], (unsigned) address[1],
                              (unsigned) address[2], (unsigned) address[3]);
        text_cut(text, start);
        put(text, quad, (size_t) length);
    }
    return kind != TILEFINCH_HOST_IPV4_INVALID && !text->failed;
}

/* A file URL's host: it may be empty, which is what localhost becomes. */
static bool put_file_host(WebUrlText *text, Span host)
{
    size_t start = text->length;
    if (host.at == host.end) return true;
    if (!put_host(text, host, true)) return false;
    if (span_is((Span) {text->data + start, text->data + text->length},
                "localhost", 9)) text_cut(text, start);
    return true;
}

/* Takes the digits at the span's start, -1 for none; false past 65535. */
static bool read_port(Span *span, long *port)
{
    *port = -1;
    while (span->at < span->end && ascii_digit(*span->at)) {
        *port = (*port < 0 ? 0 : *port * 10) + (*span->at++ - '0');
        if (*port > 65535) return false;
    }
    return true;
}

static void put_port(WebUrlText *text, long port, long standard)
{
    char digits[8];
    if (port < 0 || port == standard) return;
    int length = snprintf(digits, sizeof(digits), ":%ld", port);
    put(text, digits, (size_t) length);
}

/* The ':' before a port, outside an IPv6 host's brackets, or the end. */
static const char *port_colon(Span authority)
{
    bool bracket = false;
    for (; authority.at < authority.end; authority.at++) {
        if (*authority.at == '[') bracket = true;
        else if (*authority.at == ']') bracket = false;
        else if (*authority.at == ':' && !bracket) break;
    }
    return authority.at;
}

/* user:password@, given already encoded, or encoded here. */
static void put_credentials(WebUrlText *text, Span username, bool raw_username,
                            Span password, bool raw_password,
                            WebUrlParts *parts)
{
    if (raw_username) put_encoded(text, username, set_userinfo);
    else put_span(text, username);
    parts->username_end = text->length;
    if (password.at < password.end) put_byte(text, ':');
    if (raw_password) put_encoded(text, password, set_userinfo);
    else put_span(text, password);
    if (username.at < username.end || password.at < password.end)
        put_byte(text, '@');
    parts->host_start = text->length;
}

static bool put_authority(WebUrlText *text, Span authority, bool special,
                          long standard, WebUrlParts *parts)
{
    Span username = {authority.at, authority.at}, password = username;
    const char *at_sign = NULL;
    for (const char *at = authority.at; at < authority.end; at++)
        if (*at == '@') at_sign = at;
    if (at_sign != NULL) {
        while (username.end < at_sign && *username.end != ':') username.end++;
        if (username.end < at_sign)
            password = (Span) {username.end + 1, at_sign};
        authority.at = at_sign + 1;
    }
    put_credentials(text, username, true, password, true, parts);
    Span port_text = {port_colon(authority), authority.end};
    if (port_text.at == authority.at
        && (special || at_sign != NULL || port_text.at < port_text.end))
        return false;
    if (!put_host(text, (Span) {authority.at, port_text.at}, special))
        return false;
    parts->host_end = text->length;
    long port = -1;
    if (port_text.at < port_text.end) {
        port_text.at++;
        if (!read_port(&port_text, &port) || port_text.at < port_text.end)
            return false;
    }
    put_port(text, port, standard);
    return !text->failed;
}

/* Without a host, a path of two leading slashes would read as one. */
static void path_guard(WebUrlText *text, WebUrlParts *parts)
{
    size_t start = parts->path_start;
    if (parts->has_host || parts->opaque || text->failed
        || text->length < start + 2u || text->data[start] != '/'
        || text->data[start + 1u] != '/' || !text_room(text, 2u)) return;
    memmove(text->data + start + 2u, text->data + start,
            text->length - start + 1u);
    memcpy(text->data + start, "/.", 2u);
    text->length += 2u;
    parts->path_start += 2u;
}

static const char *find_byte(Span span, const char *set)
{
    while (span.at < span.end && !one_of(*span.at, set)) span.at++;
    return span.at;
}

/* `input` has no surrounding space, tab or newline. */
static bool parse_clean(WebUrlText *out, Span input, const char *base,
                        const WebUrlParts *from, WebUrlParts *parts)
{
    memset(parts, 0, sizeof(*parts));
    Span scheme = scheme_characters(input);
    bool own_scheme = scheme.at < scheme.end && scheme.end < input.end
        && *scheme.end == ':';
    if (own_scheme) {
        input.at = scheme.end + 1;
    } else {
        if (base == NULL) return false;
        scheme = (Span) {base, base + from->protocol_end - 1u};
    }
    long standard = special_port(scheme);
    bool special = standard >= 0, file = standard == 0;
    /* "https:x" is relative to a base of the same special scheme. */
    bool based = base != NULL && (!own_scheme || (special
        && span_is(scheme, base, from->protocol_end - 1u)));
    put_scheme(out, scheme, parts);
    parts->special = special;
    if (!own_scheme && from->opaque) {
        if (input.at == input.end || *input.at != '#') return false;
        *parts = *from;
        put(out, base + from->protocol_end,
            from->hash_start - from->protocol_end);
        put_byte(out, '#');
        put_encoded(out, (Span) {input.at + 1, input.end}, set_fragment);
        return !out->failed;
    }

    unsigned slashes = 0;
    while (slashes < 2u && input.at + slashes < input.end
           && slash(input.at[slashes], special)) slashes++;
    bool new_host = slashes == 2u || (special && !file && !based);
    bool keep = based && !new_host;
    parts->has_host = new_host || file || (keep && from->has_host);
    if (parts->has_host && !keep) put(out, "//", 2u);
    parts->username_end = parts->host_start = parts->host_end = out->length;
    if (new_host) {
        input.at += slashes;
        while (special && !file && input.at < input.end
               && slash(*input.at, true)) input.at++;
        Span host = {input.at,
                     find_byte(input, special ? "/\\?#" : "/?#")};
        if (!file) {
            if (!put_authority(out, host, special, standard, parts))
                return false;
            input.at = host.end;
        } else if (!(host.end - host.at == 2 && drive_letter(host))) {
            if (!put_file_host(out, host)) return false;
            parts->host_end = out->length;
            input.at = host.end;
        }
    } else if (keep && from->has_host) {
        put(out, base + from->protocol_end,
            from->path_start - from->protocol_end);
        parts->username_end = from->username_end;
        parts->host_start = from->host_start;
        parts->host_end = from->host_end;
    }

    parts->path_start = out->length;
    Span path = {input.at, find_byte(input, "?#")};
    input.at = path.end;
    bool base_query = false;
    if (keep && slashes == 0 && !(file && drive_letter(
            (Span) {path.at, input.end}))) {
        put(out, base + from->path_start, from->search_start - from->path_start);
        if (path.at < path.end)
            path_shorten(out, parts->path_start, file);
        else
            base_query = input.at == input.end || *input.at == '#';
    } else if (keep && file && slashes == 1u
               && !drive_letter((Span) {path.at + 1, input.end})
               && drive_letter((Span) {base + from->path_start + 1u,
                                       base + from->search_start})) {
        put(out, base + from->path_start, 3u);
    }
    if (!parts->has_host && !keep && slashes == 0) {
        /* A space just before the query or fragment would be lost. */
        parts->opaque = true;
        bool space = input.at < input.end && path.at < path.end
            && path.end[-1] == ' ';
        if (space) path.end--;
        put_encoded(out, path, set_opaque);
        if (space) put(out, "%20", 3u);
    } else if (path.at < path.end || !keep) {
        path_append(out, parts->path_start, path, special, file);
    }
    path_guard(out, parts);

    parts->search_start = out->length;
    if (base_query)
        put(out, base + from->search_start,
            from->hash_start - from->search_start);
    if (input.at < input.end && *input.at == '?') {
        Span query = {input.at + 1, find_byte(input, "#")};
        put_byte(out, '?');
        put_encoded(out, query, special ? set_special_query : set_query);
        input.at = query.end;
    }
    parts->hash_start = out->length;
    if (input.at < input.end) {
        put_byte(out, '#');
        put_encoded(out, (Span) {input.at + 1, input.end}, set_fragment);
    }
    return !out->failed;
}

static size_t copy_without_breaks(char *copy, Span input)
{
    size_t length = 0;
    for (; input.at < input.end; input.at++)
        if (!one_of(*input.at, "\t\n\r")) copy[length++] = *input.at;
    return length;
}

/* Out of line: only an address broken over lines pays for the frame. */
#if defined(__GNUC__)
__attribute__((noinline))
#endif
static bool parse_broken(WebUrlText *out, Span input, const char *base,
                         const WebUrlParts *from, WebUrlParts *parts)
{
    char fixed[TILEFINCH_URL_SERIALIZED_LIMIT], *copy = fixed;
    size_t length = (size_t) (input.end - input.at);
    if (length > sizeof(fixed)) {
        copy = out->budget == NULL ? NULL : budget_malloc(out->budget, length);
        if (copy == NULL) {
            out->failed = true;
            return false;
        }
    }
    length = copy_without_breaks(copy, input);
    bool okay = parse_clean(out, (Span) {copy, copy + length}, base, from,
                            parts);
    if (copy != fixed) budget_free(out->budget, copy);
    return okay;
}

bool web_url_parse(WebUrlText *out, const char *input, size_t length,
                   const char *base, const WebUrlParts *base_parts,
                   WebUrlParts *parts)
{
    Span span = {input, input + length};
    while (span.at < span.end && (unsigned char) *span.at <= 0x20u) span.at++;
    while (span.end > span.at && (unsigned char) span.end[-1] <= 0x20u)
        span.end--;
    return find_byte(span, "\t\n\r") < span.end
        ? parse_broken(out, span, base, base_parts, parts)
        : parse_clean(out, span, base, base_parts, parts);
}

bool web_url_replace(WebUrlText *out, const char *url,
                     const WebUrlParts *from, WebUrlPart part,
                     const char *value, size_t length, WebUrlParts *parts)
{
    Span input = {value, value + length},
        scheme = {url, url + from->protocol_end - 1u},
        username = {url, url}, password = {url, url},
        host = {url + from->host_start, url + from->host_end},
        port_text = {host.end, url + from->path_start};
    bool special = from->special,
        file = special && special_port(scheme) == 0,
        credentials = from->has_host
            && from->host_start > from->protocol_end + 2u;
    long port = -1;
    if (credentials) {
        username = (Span) {url + from->protocol_end + 2u,
                           url + from->username_end};
        if (from->username_end + 1u < from->host_start)
            password = (Span) {username.end + 1, host.at - 1};
    }
    if (from->has_host && port_text.at < port_text.end) {
        port_text.at++;
        (void) read_port(&port_text, &port);
    }

    switch (part) {
    case WEB_URL_PROTOCOL: {
        Span next = scheme_characters(input);
        if (next.at == next.end || (next.end < input.end && *next.end != ':'))
            return false;
        long standard = special_port(next);
        if ((standard >= 0) != special
            || (standard == 0 && (credentials || port >= 0))
            || (file && host.at == host.end)) return false;
        scheme = next;
        break;
    }
    case WEB_URL_USERNAME:
    case WEB_URL_PASSWORD:
    case WEB_URL_PORT:
        if (!from->has_host || host.at == host.end || file) return false;
        if (part == WEB_URL_USERNAME) username = input;
        if (part == WEB_URL_PASSWORD) password = input;
        if (part == WEB_URL_PORT
            && (!read_port(&input, &port) || (length != 0 && port < 0)))
            return false;
        break;
    case WEB_URL_HOST:
    case WEB_URL_HOSTNAME: {
        if (from->opaque) return false;
        input.end = find_byte(input, special ? "/\\?#" : "/?#");
        Span next = {port_colon(input), input.end};
        if (next.at < next.end) {
            if (part == WEB_URL_HOSTNAME || file || next.at == input.at)
                return false;
            input.end = next.at++;
            long given;
            if (read_port(&next, &given) && given >= 0) port = given;
        }
        if (input.at == input.end
            && ((special && !file) || credentials || port >= 0)) return false;
        break;
    }
    case WEB_URL_PATHNAME:
        if (from->opaque) return false;
        break;
    default:
        break;
    }

    bool host_part = part == WEB_URL_HOST || part == WEB_URL_HOSTNAME;
    *parts = *from;
    put_scheme(out, scheme, parts);
    parts->has_host = from->has_host || host_part;
    if (parts->has_host) put(out, "//", 2u);
    put_credentials(out, username, part == WEB_URL_USERNAME, password,
                    part == WEB_URL_PASSWORD, parts);
    if (!host_part) put_span(out, host);
    else if (!(file ? put_file_host(out, input)
                    : put_host(out, input, special))) return false;
    parts->host_end = out->length;
    put_port(out, port, special ? special_port(scheme) : -1);

    parts->path_start = out->length;
    if (part != WEB_URL_PATHNAME) {
        put(out, url + from->path_start,
            from->search_start - from->path_start);
    } else {
        path_append(out, parts->path_start, input, special, file);
        if (out->length == parts->path_start && !parts->has_host)
            put_byte(out, '/');
    }
    path_guard(out, parts);

    parts->search_start = out->length;
    if (part != WEB_URL_SEARCH) {
        put(out, url + from->search_start,
            from->hash_start - from->search_start);
    } else if (input.at < input.end) {
        if (*input.at == '?') input.at++;
        put_byte(out, '?');
        put_encoded(out, input, special ? set_special_query : set_query);
    }
    parts->hash_start = out->length;
    if (part != WEB_URL_HASH) {
        put(out, url + from->hash_start, strlen(url + from->hash_start));
    } else if (input.at < input.end) {
        if (*input.at == '#') input.at++;
        put_byte(out, '#');
        put_encoded(out, input, set_fragment);
    }
    return !out->failed;
}

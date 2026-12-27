#ifndef TILEFINCH_WEB_URL_H
#define TILEFINCH_WEB_URL_H

#include <stdbool.h>
#include <stddef.h>

#include "tilefinch/budget.h"

/* The URL Standard's parser, for what script and markup may write: any
   scheme and length, credentials, and characters outside ASCII, which become
   percent escapes and, in a host, Punycode. It decides nothing about what
   may be requested: tilefinch_url_parse stays the rule for every address
   the network, history and storage use. */

/* Growing text of `budget`, or with a NULL budget the caller's fixed
   buffer. Always NUL-terminated; `failed` once something did not fit. */
typedef struct {
    Budget *budget;
    char *data;
    size_t length, capacity;
    bool failed;
} WebUrlText;

/* Offsets into a serialized URL,
   https://user:pass@host:port/path?query#fragment. */
typedef struct {
    size_t protocol_end;   /* after ':' */
    size_t username_end;
    size_t host_start;     /* after '@' when there are credentials */
    size_t host_end;
    size_t path_start;     /* a port is host_end + 1 to here */
    size_t search_start;   /* '?', or where it would be */
    size_t hash_start;     /* '#', or the length */
    bool has_host, opaque, special;
} WebUrlParts;

typedef enum {
    WEB_URL_PROTOCOL, WEB_URL_USERNAME, WEB_URL_PASSWORD, WEB_URL_HOST,
    WEB_URL_HOSTNAME, WEB_URL_PORT, WEB_URL_PATHNAME, WEB_URL_SEARCH,
    WEB_URL_HASH, WEB_URL_PART_COUNT
} WebUrlPart;

/* Parses input into the empty `out`, against a base this parser serialized
   (NULL: none). */
bool web_url_parse(WebUrlText *out, const char *input, size_t length,
                   const char *base, const WebUrlParts *base_parts,
                   WebUrlParts *parts);
/* The URL interface's setters: `out` receives `url` with one part replaced.
   False when the standard leaves the URL unchanged, or when memory ran out
   (out->failed). */
bool web_url_replace(WebUrlText *out, const char *url,
                     const WebUrlParts *url_parts, WebUrlPart part,
                     const char *value, size_t length, WebUrlParts *parts);
void web_url_text_free(WebUrlText *text);

#endif

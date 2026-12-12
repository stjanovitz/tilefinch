#ifndef TILEFINCH_INTERNAL_URL_H
#define TILEFINCH_INTERNAL_URL_H

#include <stdbool.h>
#include <string.h>

static inline bool browser_internal_url(const char *url)
{
    if (url == NULL) return false;
    static const char origin[] = "https://tilefinch.local";
    size_t length = sizeof(origin) - 1u;
    if (strncmp(url, origin, length) != 0) return false;
    char boundary = url[length];
    if (boundary == '\0' || boundary == '/'
        || boundary == '?' || boundary == '#') return true;
    /* A URL parser is intentionally not pulled into the lightweight chrome
       library just for its own fixed origin.  Accept only the canonical
       default-port spelling; :444 and hostname-prefix lookalikes remain
       ordinary remote origins. */
    static const char default_port[] = ":443";
    if (strncmp(url + length, default_port, sizeof(default_port) - 1u) != 0)
        return false;
    boundary = url[length + sizeof(default_port) - 1u];
    return boundary == '\0' || boundary == '/'
        || boundary == '?' || boundary == '#';
}

#endif

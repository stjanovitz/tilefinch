#include "tilefinch/omnibox.h"

#include <ctype.h>
#include <string.h>
#include <strings.h>

#include "tilefinch/url.h"
#ifdef TILEFINCH_APP_PROVIDER
#include "site_preferences.h"
#endif

static const char *search_prefix(BrowserSearchEngine engine)
{
    switch (engine) {
        case BROWSER_SEARCH_CUSTOM: return NULL;
        case BROWSER_SEARCH_BING:
            return "https://www.bing.com/search?q=";
        case BROWSER_SEARCH_DUCKDUCKGO:
            return "https://lite.duckduckgo.com/lite/?q=";
        case BROWSER_SEARCH_GOOGLE:
        default:
            return "https://www.google.com/search?q=";
    }
}

const char *browser_search_engine_name(BrowserSearchEngine engine)
{
    switch (engine) {
        case BROWSER_SEARCH_GOOGLE: return "GOOGLE";
        case BROWSER_SEARCH_BING: return "BING";
        case BROWSER_SEARCH_DUCKDUCKGO: return "DUCKDUCKGO LITE";
        case BROWSER_SEARCH_CUSTOM: return "CUSTOM";
        default: return "GOOGLE";
    }
}

bool browser_search_engine_valid(BrowserSearchEngine engine)
{
    return engine >= BROWSER_SEARCH_GOOGLE
        && engine <= BROWSER_SEARCH_CUSTOM;
}

static bool ascii_prefix(const char *text, size_t length, const char *prefix)
{
    size_t prefix_length = strlen(prefix);
    if (length < prefix_length) return false;
    for (size_t i = 0; i < prefix_length; i++) {
        if (tolower((unsigned char) text[i])
            != tolower((unsigned char) prefix[i])) return false;
    }
    return true;
}

static bool address_candidate(const char *text, size_t length)
{
    if (length == 0) return false;
    size_t host_end = strcspn(text, "/?#");
    if (host_end > length) host_end = length;
    if (host_end == 0) return false;
    if (text[0] == '[') return true;
    if (host_end >= 9 && strncasecmp(text, "localhost", 9) == 0
        && (host_end == 9 || text[9] == ':')) return true;
    return memchr(text, '.', host_end) != NULL;
}

static bool copy_span(
    char *output, size_t capacity, const char *prefix,
    const char *text, size_t length)
{
    size_t prefix_length = strlen(prefix);
    if (prefix_length >= capacity || length >= capacity - prefix_length) return false;
    memcpy(output, prefix, prefix_length);
    memcpy(output + prefix_length, text, length);
    output[prefix_length + length] = '\0';
    return true;
}

/* Return the insertion point, not a printf format. Keep existing URL
   escapes and any parameters after the search term exactly as entered. */
static const char *search_marker(const char *url)
{
    TilefinchUrl parsed;
    if (!url || strlen(url) > BROWSER_SEARCH_URL_MAX
        || !tilefinch_url_parse(url, &parsed)
        || parsed.scheme != TILEFINCH_URL_SCHEME_HTTPS || strchr(url, '\\')) return NULL;
    const char *marker = NULL;
    for (const char *p = url; *p; p++) {
        if (*p != '%') continue;
        if (p[1] == 's') {
            if (marker || p < url + parsed.path_offset
                || p >= url + parsed.fragment_offset) return NULL;
            marker = p++;
        } else {
            if (!isxdigit((unsigned char)p[1]) || !isxdigit((unsigned char)p[2]))
                return NULL;
            p += 2;
        }
    }
    if (!marker && parsed.has_query && !parsed.has_fragment && url[parsed.length - 1u] == '=')
        marker = url + parsed.length;
    return marker;
}

bool browser_search_url_valid(const char *url)
{
    return search_marker(url) != NULL;
}

static bool append_encoded_query(
    char *output, size_t capacity, const char *prefix, const char *custom_url,
    const char *text, size_t length)
{
    static const char hex[] = "0123456789ABCDEF";
    const char *suffix = "";
    size_t used;
    if (prefix) {
        used = strlen(prefix);
    } else {
        const char *marker = search_marker(custom_url);
        if (!marker) return false;
        prefix = custom_url;
        used = (size_t)(marker - custom_url);
        if (*marker) suffix = marker + 2;
    }
    if (used >= capacity) return false;
    memcpy(output, prefix, used);
    for (size_t i = 0; i < length; i++) {
        unsigned char byte = (unsigned char) text[i];
        bool unreserved = isalnum(byte) || byte == '-'
            || byte == '_' || byte == '.' || byte == '~';
        if (unreserved) {
            if (used + 1 >= capacity) return false;
            output[used++] = (char) byte;
        } else {
            if (used + 3 >= capacity) return false;
            output[used++] = '%';
            output[used++] = hex[byte >> 4];
            output[used++] = hex[byte & 15u];
        }
    }
    size_t tail = strlen(suffix);
    if (tail >= capacity - used) return false;
    memcpy(output + used, suffix, tail + 1u);
    return true;
}

const char *browser_quick_search_name(BrowserQuickSearch target)
{
    static const char *const names[QUICK_SEARCH_COUNT] = {
        "Off",
#ifdef TILEFINCH_APP_PROVIDER
        provider_search_name,
#else
        "Provider",
#endif
        "Wikipedia", "Default", "Google", "Bing", "DuckDuckGo Lite"
    };
    return (unsigned)target < QUICK_SEARCH_COUNT ? names[target] : names[0];
}

typedef enum { OMNIBOX_PROFILE, OMNIBOX_WEB, OMNIBOX_ADDRESS_ONLY } OmniboxMode;

static bool resolve_entry(OmniboxMode mode,
    const char *input, BrowserQuickSearch target,
    BrowserSearchEngine engine, const char *custom_url,
    char *output, size_t output_capacity, BrowserOmniboxResolutionKind *kind)
{
    if (output == NULL || output_capacity == 0) return false;
    output[0] = '\0';
    if (input == NULL || !browser_search_engine_valid(engine)) return false;

    while (isspace((unsigned char) *input)) input++;
    size_t length = strlen(input);
    while (length > 0
           && isspace((unsigned char) input[length - 1])) length--;
    if (length == 0) return false;

    if (target != QUICK_SEARCH_OFF) {
        const char *prefix;
        switch (target) {
            case QUICK_SEARCH_PROVIDER:
#ifdef TILEFINCH_APP_PROVIDER
                prefix = provider_search_prefix; break;
#else
                return false;
#endif
            case QUICK_SEARCH_WIKIPEDIA: prefix = "https://en.wikipedia.org/w/index.php?search="; break;
            case QUICK_SEARCH_DEFAULT: prefix = search_prefix(engine); break;
            case QUICK_SEARCH_BING: prefix = search_prefix(BROWSER_SEARCH_BING); break;
            case QUICK_SEARCH_GOOGLE: prefix = search_prefix(BROWSER_SEARCH_GOOGLE); break;
            case QUICK_SEARCH_DUCKDUCKGO: prefix = search_prefix(BROWSER_SEARCH_DUCKDUCKGO); break;
            default: return false;
        }
        if (append_encoded_query(output, output_capacity, prefix, custom_url, input, length))
            return true;
        output[0] = '\0';
        return false;
    }

    bool explicit_http = ascii_prefix(input, length, "https://")
        || ascii_prefix(input, length, "http://");
    bool relative_host = ascii_prefix(input, length, "//");
    bool space = false;
    for (size_t i = 0; i < length; i++) {
        unsigned char c = (unsigned char)input[i];
        if (mode != OMNIBOX_PROFILE && (c < ' ' || c == 127 || c == '\\')) return false;
        if (isspace(c)) space = true;
    }
    size_t host = strcspn(input, "/?# ");
    if (host > length) host = length;
    bool web = mode != OMNIBOX_PROFILE;
    bool address = explicit_http || relative_host || mode == OMNIBOX_ADDRESS_ONLY
        || (!space && address_candidate(input, length));
    if (web && !explicit_http && !relative_host) {
        if (!host) return false;
        const char *colon = memchr(input, ':', host);
        if (colon && input[0] != '[') {
            /* Keep intranet host:port, but never reinterpret another scheme. */
            size_t port = (size_t)(colon - input) + 1u;
            if (port == host) return false;
            for (; port < host; port++)
                if (!isdigit((unsigned char)input[port])) return false;
            address = true;
        }
    }
    if (address && !space) {
        char candidate[TILEFINCH_URL_SERIALIZED_LIMIT];
        const char *prefix = explicit_http ? "" : relative_host ? "https:" : "https://";
        TilefinchUrl parsed;
        if (copy_span(candidate, sizeof(candidate), prefix, input, length)
            && tilefinch_url_parse(candidate, &parsed)) {
            bool resolved = tilefinch_url_normalize(candidate, output, output_capacity);
            if (!resolved) output[0] = '\0';
            if (resolved && kind != NULL) *kind = BROWSER_OMNIBOX_NAVIGATION;
            return resolved;
        }
    }
    if (web && address) return false;
    bool resolved = append_encoded_query(
        output, output_capacity, search_prefix(engine), custom_url, input, length);
    if (!resolved) output[0] = '\0';
    if (resolved && kind != NULL) *kind = BROWSER_OMNIBOX_SEARCH;
    return resolved;
}

bool browser_omnibox_resolve_web(const char *input, bool allow_search,
    BrowserSearchEngine engine, const char *custom_url, char *output, size_t capacity)
{
    return resolve_entry(allow_search ? OMNIBOX_WEB : OMNIBOX_ADDRESS_ONLY,
        input, QUICK_SEARCH_OFF, engine, custom_url, output, capacity, NULL);
}

bool browser_omnibox_resolve_entry(const char *input, BrowserQuickSearch target,
    BrowserSearchEngine engine, const char *custom_url, char *output, size_t capacity)
{
    return resolve_entry(OMNIBOX_PROFILE, input, target, engine, custom_url, output, capacity, NULL);
}

bool browser_omnibox_resolve_kind(
    const char *input, BrowserSearchEngine engine,
    char *output, size_t output_capacity, BrowserOmniboxResolutionKind *kind)
{
    return resolve_entry(OMNIBOX_PROFILE, input, QUICK_SEARCH_OFF, engine, NULL, output, output_capacity, kind);
}

bool browser_omnibox_resolve(
    const char *input, BrowserSearchEngine engine,
    char *output, size_t output_capacity)
{
    return browser_omnibox_resolve_kind(
        input, engine, output, output_capacity, NULL);
}

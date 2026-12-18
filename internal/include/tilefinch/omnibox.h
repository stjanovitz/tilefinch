#ifndef TILEFINCH_OMNIBOX_H
#define TILEFINCH_OMNIBOX_H

#include <stdbool.h>
#include <stddef.h>

#include "tilefinch/preference_types.h"

const char *browser_search_engine_name(BrowserSearchEngine engine);
bool browser_search_engine_valid(BrowserSearchEngine engine);


/* A custom search uses one %s in an HTTPS path or query. A query ending
   in '=' without a marker is shorthand for placing it at the end. */
#define BROWSER_SEARCH_URL_MAX 512u
bool browser_search_url_valid(const char *url);

/* QUICK_SEARCH_OFF means normal address detection. Custom searches never
   fall back to a different engine if their URL is missing or invalid. */
bool browser_omnibox_resolve_entry(const char *input, BrowserQuickSearch target,
    BrowserSearchEngine engine, const char *custom_url, char *output, size_t capacity);

const char *browser_quick_search_name(BrowserQuickSearch target);

typedef enum {
    BROWSER_OMNIBOX_NAVIGATION = 0,
    BROWSER_OMNIBOX_SEARCH
} BrowserOmniboxResolutionKind;

/* Web-only frontends: never search malformed addresses or non-web schemes.
   With search disabled, single-label hosts are addresses (e.g. CLI startup). */
bool browser_omnibox_resolve_web(const char *input, bool allow_search,
    BrowserSearchEngine engine, const char *custom_url, char *output, size_t capacity);
/*
 * Resolve an address-bar entry without network or site-specific state.
 * Explicit HTTP(S) URLs and host-like entries become navigations; all other
 * text becomes an encoded query for the selected search provider.
 */
bool browser_omnibox_resolve(
    const char *input, BrowserSearchEngine engine,
    char *output, size_t output_capacity);
bool browser_omnibox_resolve_kind(
    const char *input, BrowserSearchEngine engine,
    char *output, size_t output_capacity,
    BrowserOmniboxResolutionKind *kind);

#endif

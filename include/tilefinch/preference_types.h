/* Tilefinch Community License 1.0 — see LICENSE, Part A. */
#ifndef TILEFINCH_PREFERENCE_TYPES_H
#define TILEFINCH_PREFERENCE_TYPES_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "tilefinch/gamepad.h"

/* Shared, persisted values. Keep their numbering independent of the order
   in which a frontend presents the options. */
typedef enum {
    CONTENT_BLOCKER_OFF = 0,
    CONTENT_BLOCKER_BASIC,
    CONTENT_BLOCKER_CUSTOM
} ContentBlockerMode;

/* Observed live mode may differ from the preference if a custom list
   was unavailable when the profile started. */
typedef struct {
    ContentBlockerMode mode;
    size_t rule_count;
    size_t allow_rule_count;
    size_t ignored_rule_count;
    size_t allowed_site_count;
    size_t requests_considered;
    size_t requests_blocked;
    size_t retained_bytes;
    bool truncated;
} ContentBlockerMetrics;

typedef enum {
    WEB_FONTS_ON = 0,
    WEB_FONTS_SMART,
    WEB_FONTS_OFF,
    WEB_FONTS_MODE_COUNT
} WebFontMode;

/* A site's microphone permission state (Permissions API names). */
typedef enum {
    MEDIA_CAPTURE_PERMISSION_PROMPT = 0,
    MEDIA_CAPTURE_PERMISSION_GRANTED,
    MEDIA_CAPTURE_PERMISSION_DENIED
} MediaCapturePermission;

typedef enum {
    BROWSER_SEARCH_GOOGLE = 0,
    BROWSER_SEARCH_BING,
    BROWSER_SEARCH_DUCKDUCKGO,
    BROWSER_SEARCH_CUSTOM
} BrowserSearchEngine;

/* A one-shot search is never a navigation, even for a host-like query. */
typedef enum {
    QUICK_SEARCH_OFF = 0, QUICK_SEARCH_PROVIDER, QUICK_SEARCH_WIKIPEDIA,
    QUICK_SEARCH_DEFAULT, QUICK_SEARCH_GOOGLE, QUICK_SEARCH_BING,
    QUICK_SEARCH_DUCKDUCKGO, QUICK_SEARCH_COUNT
} BrowserQuickSearch;

typedef struct {
    uint64_t key; /* URL without the fragment, plus the active view */
    int y, maximum;
} ReadingPosition;

/* The user's standing choice for a site. */
typedef enum {
    BROWSER_SITE_STORAGE_ASK = 0,       /* offer the Memory Stick when full */
    BROWSER_SITE_STORAGE_STICK,         /* always keep it on the Memory Stick */
    BROWSER_SITE_STORAGE_MEMORY_ONLY    /* RAM only; never offer */
} BrowserSiteStoragePolicy;

#endif

#ifndef TILEFINCH_SITE_STORAGE_H
#define TILEFINCH_SITE_STORAGE_H

/* Where a site's storage (localStorage, sessionStorage, OPFS) lives. */
typedef enum {
    BROWSER_SITE_STORAGE_MEMORY = 0,
    BROWSER_SITE_STORAGE_STICK_SESSION,  /* Memory Stick, deleted at exit */
    BROWSER_SITE_STORAGE_STICK_ALWAYS    /* Memory Stick, kept across boots */
} BrowserSiteStorageTier;

#include "tilefinch/preference_types.h"

#include <stddef.h>
#include <stdbool.h>
#define BROWSER_ORIGIN_LIMIT 320

typedef enum {
    BROWSER_INSECURE_AUDIO_UNASKED = 0,
    BROWSER_INSECURE_AUDIO_ALLOWED,
    BROWSER_INSECURE_AUDIO_DECLINED
} BrowserInsecureAudioAnswer;

/* A site ran out of RAM for storage and may be offered the Memory Stick.
   Sizes are what the prompt shows before anything is written. */
typedef struct {
    char origin[BROWSER_ORIGIN_LIMIT];
    size_t current_bytes;
    size_t needed_bytes;
    size_t stick_limit_bytes;
} BrowserSiteStorageRequest;

typedef struct {
    char origin[BROWSER_ORIGIN_LIMIT];
    BrowserSiteStorageTier tier;
    BrowserSiteStoragePolicy policy;
    size_t bytes;             /* live data this session (0 until loaded) */
    size_t limit_bytes;       /* RAM allowance, or the Memory Stick limit */
    size_t item_count;
    size_t file_bytes;        /* on the Memory Stick, including dead records */
    bool loaded;
} BrowserSiteStorageInfo;

#endif

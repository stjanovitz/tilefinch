#ifndef TILEFINCH_BROWSER_PROFILE_H
#define TILEFINCH_BROWSER_PROFILE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "tilefinch/budget.h"
#include "tilefinch/content_blocker.h"
#include "tilefinch/gamepad.h"
#include "tilefinch/font.h"
#include "tilefinch/omnibox.h"
#include "tilefinch/page_outline.h"
#include "tilefinch/media_capture.h"
#include "tilefinch/site_storage.h"
#include "tilefinch/preferences.h"

_Static_assert(BROWSER_GLYPH_LANGUAGE_COUNT <= 16,
               "glyph language selection must fit in four bits");

TilefinchSettings *browser_profile_create(Budget *budget);
void browser_profile_destroy(TilefinchSettings *profile);
#ifdef TILEFINCH_HOST_VIEWS
void browser_profile_bind(TilefinchSettings *profile, void *owner, bool (*activate)(void *));
#endif
/* Reads the unread generations again. One now absent or damaged no longer
   blocks; one that reads intact was never adopted, so saves stay refused
   for the run and the next boot loads it. True when saving is allowed. */
bool browser_profile_recheck_unread(
    TilefinchSettings *profile, const char *path);
/* Formats the profile in memory only: no file is touched. */
bool browser_profile_fingerprint(const TilefinchSettings *profile,
                                 TilefinchSettingsFingerprint *fingerprint);
/* tilefinch_settings_save, also reporting the fingerprint of what it wrote
   (zeroed when the save fails). */
bool browser_profile_save_fingerprinted(
    const TilefinchSettings *profile, const char *path,
    TilefinchSettingsFingerprint *written);

#include "tilefinch/browser_recovery.h"

bool browser_profile_build_page(
    TilefinchSettings *profile, bool history,
    char **html, size_t *length);
bool browser_profile_build_homepage(
    TilefinchSettings *profile, char **html, size_t *length);

#endif

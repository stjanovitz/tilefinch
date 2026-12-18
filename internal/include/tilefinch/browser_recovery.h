#ifndef TILEFINCH_BROWSER_RECOVERY_H
#define TILEFINCH_BROWSER_RECOVERY_H

#include "tilefinch/preferences.h"

/*
 * A separate, bounded crash-recovery journal. It deliberately retains only
 * an HTTP(S) URL and clamped scroll offset; page, form, DOM, and JS state
 * never enter the file.
 */
bool browser_recovery_url_supported(const char *url);
bool browser_recovery_save(
    const char *path, const char *url, int scroll_y);
bool browser_recovery_load(
    const char *path, TilefinchRecoveryCheckpoint *checkpoint);
/* Remove the checkpoint and its staging/rotation sidecars. Missing files
   are success; a real removal error is reported. */
bool browser_recovery_clear(const char *path);

#endif

#ifndef TILEFINCH_BROWSER_POLICY_H
#define TILEFINCH_BROWSER_POLICY_H

#include "tilefinch/runtime_types.h"
#include <stdbool.h>
#include <stdint.h>

#include "tilefinch/browser_engine.h"
#include "tilefinch/preferences.h"
#include "tilefinch/browser_recovery.h"
#include "tilefinch/content_blocker.h"
#include "tilefinch/reader_mode.h"

#include "tilefinch/basic_policy.h"
/* The same, applied to ENGINE: the policy is set first, and the state
   moves only when the engine took it (it refuses while a navigation is
   pending). False when it refused. */
bool browser_basic_default_begin(BrowserBasicDefault *state,
                             const TilefinchSettings *profile,
                             BrowserEngine *engine, const char *url,
                             const char *method);

/* The navigation begun did not start, or ended without a commit: a load
   that opened in Basic view by default gives ENGINE the site's JavaScript
   policy back, and the state is left as browser_basic_default_failed leaves
   it. */
void browser_basic_default_abandon(BrowserBasicDefault *state,
                               const TilefinchSettings *profile,
                               BrowserEngine *engine);

/* Caller-owned, zero-initialized per browser. No retained entry pointers.
   Observe establishes a baseline after startup. Record is immediate (commit,
   lifecycle or explicit opt-in); poll coalesces scroll and history edits. */
typedef struct {
    uint64_t document_id;
    uint64_t last_change_us, last_attempt_us;
    uint32_t url_revision;
    int scroll_y;
    bool dirty, attempted;
} BrowserRecoveryTracker;

void browser_recovery_observe(BrowserRecoveryTracker *tracker,
                              const BrowserEngine *engine, uint64_t now_us);
bool browser_recovery_record_current(const TilefinchSettings *profile,
                                     const char *path, const BrowserEngine *engine);
bool browser_recovery_poll(BrowserRecoveryTracker *tracker,
                           const TilefinchSettings *profile, const char *path,
                           const BrowserEngine *engine, uint64_t now_us);

#endif

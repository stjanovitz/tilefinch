#ifndef TILEFINCH_APP_PROVIDER_H
#define TILEFINCH_APP_PROVIDER_H

#include "tilefinch/browser_engine.h"

/* Private native adapter declarations. Included only by the application build. */
/* Known search-row metadata for this exact Details action, before fetching.
   Copies plain text only; confers no authority to play or change an account. */
bool browser_engine_youtube_details_summary(BrowserEngine *engine,
    const ControllerAction *action, char *title, size_t title_capacity,
    char *channel, size_t channel_capacity);
/* Resolve Play on the native Details preview against both the pending
   destination and the still-displayed result. Never fires page handlers. */
bool browser_engine_youtube_preview_play(BrowserEngine *engine, ControllerAction *out);

/* Choose the generated YouTube search-result density. This is an engine
   preference, not a query parameter exposed by the provider page. */
bool browser_engine_set_youtube_compact_results(
    BrowserEngine *engine, bool compact);
/* Optional provider discovery runs after the local search page's first paint. */
bool browser_engine_set_youtube_topics(BrowserEngine *engine, bool enabled);
/* The YouTube preferences in effect. A missing engine reports a new
   engine's values. */
bool browser_engine_youtube_compact_results(const BrowserEngine *engine);
/* Shown by default; hidden, a channel page names no banner image, so none is
   fetched or decoded. Applies to the next channel page load. */
bool browser_engine_set_youtube_channel_banners(
    BrowserEngine *engine, bool shown);
bool browser_engine_youtube_channel_banners(const BrowserEngine *engine);
bool browser_engine_set_youtube_channel_switching(BrowserEngine *engine, bool enabled);
bool browser_engine_youtube_channel_switching(const BrowserEngine *engine);
bool browser_engine_youtube_topics(const BrowserEngine *engine);
typedef enum {
    BROWSER_YOUTUBE_FEED_IDLE = 0,
    BROWSER_YOUTUBE_FEED_LOADING,
    BROWSER_YOUTUBE_FEED_READY,
    BROWSER_YOUTUBE_FEED_CURRENT,
    BROWSER_YOUTUBE_FEED_FAILED,
    BROWSER_YOUTUBE_FEED_SIGN_IN_REQUIRED
} BrowserYoutubeFeedState;
BrowserYoutubeFeedState browser_engine_youtube_feed_state(const BrowserEngine *engine);
BrowserYoutubeFeedState browser_engine_youtube_like_state(const BrowserEngine *engine);
BrowserYoutubeFeedState browser_engine_youtube_account_state(const BrowserEngine *engine);
/* Selected operation; authoritative only when state is CURRENT. */
bool browser_engine_youtube_like_selected(const BrowserEngine *engine);
#ifndef __PSP__
struct YoutubeLiteRatingDiagnostics;
struct YoutubeLiteAccountDiagnostics;
unsigned browser_engine_youtube_history_metadata(const BrowserEngine *engine);
bool browser_engine_youtube_rating_diagnostics(const BrowserEngine *engine,
    struct YoutubeLiteRatingDiagnostics *result);
bool browser_engine_youtube_account_diagnostics(const BrowserEngine *engine,
    struct YoutubeLiteAccountDiagnostics *result);
#endif
enum {
    BROWSER_YOUTUBE_LOGIN_VERIFIED = 1u,
    BROWSER_YOUTUBE_LOGIN_SIGNED_OUT = 2u,
    BROWSER_YOUTUBE_LOGIN_FAILED = 4u,
    BROWSER_YOUTUBE_LOGIN_RECOVERING = 8u,
    BROWSER_YOUTUBE_LOGIN_STARTED = 16u,
    BROWSER_YOUTUBE_LOGIN_REJECTED = 32u,
    BROWSER_YOUTUBE_LOGIN_REFUSED = 64u
};
/* Native receipt after personalized API authentication, not DOM markers.
   SIGNED_OUT also reports the provider rejecting the jar's account outside a
   sign-in attempt, with REJECTED: either way a saved login for it must go,
   and REJECTED says the user did not ask for it. REFUSED reports Google's
   sign-in rejection page committing (site_identity_accounts_refusal): Google
   will not sign this browser in, so the frontend says so once per landing. */
unsigned browser_engine_take_youtube_login_events(BrowserEngine *engine);
bool browser_engine_youtube_login_verified(const BrowserEngine *);
/* Native consent binding only. Never export or log this opaque identity. */
uint64_t browser_engine_youtube_login_identity(const BrowserEngine *);
/* Explicit native continuation; never submits account fields or repeats a
   single-use handoff. The caller navigates to the fixed provider destination. */
bool browser_engine_youtube_signin_continue_available(const BrowserEngine *);
const char *browser_engine_youtube_signin_continue_target(const BrowserEngine *);
/* Session-only opt-in: no files, URLs, identifiers or arbitrary text. Off
   clears the bounded report. The formatter accepts no author strings. */
void browser_engine_set_youtube_signin_diagnostics(BrowserEngine *, bool enabled);
bool browser_engine_youtube_signin_report(const BrowserEngine *, char *, size_t);

#endif

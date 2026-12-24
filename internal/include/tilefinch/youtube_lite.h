#ifndef TILEFINCH_YOUTUBE_LITE_H
#define TILEFINCH_YOUTUBE_LITE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "tilefinch/budget.h"
#include "tilefinch/fetch.h"
#include "tilefinch/media_chapters.h"
#include "tilefinch/session.h"
#include "tilefinch/youtube_resolver.h"

#define YOUTUBE_LITE_MAXIMUM_RESULTS 12
#define YOUTUBE_LITE_MAXIMUM_COMMENTS 8
#define YOUTUBE_LITE_MAXIMUM_SOURCE_BYTES (2u * 1024u * 1024u)
#define YOUTUBE_LITE_MAXIMUM_COMMENTS_BYTES (256u * 1024u)
#define YOUTUBE_LITE_MAXIMUM_HTML_BYTES (96u * 1024u)

/* The provider's sign-in and account-switch entry points, both returning
   to the YouTube home page. Markup links to the sign-in entry through its
   HTML-escaped spelling. */
#define YOUTUBE_LITE_SIGNIN_CONTINUE "continue=https%3A%2F%2Fwww.youtube.com%2F"
#define YOUTUBE_LITE_SIGNIN_URL \
    "https://accounts.google.com/ServiceLogin?service=youtube&" \
    YOUTUBE_LITE_SIGNIN_CONTINUE
#define YOUTUBE_LITE_SIGNIN_HTML_URL \
    "https://accounts.google.com/ServiceLogin?service=youtube&amp;" \
    YOUTUBE_LITE_SIGNIN_CONTINUE
#define YOUTUBE_LITE_ACCOUNT_CHOOSER_URL \
    "https://accounts.google.com/AccountChooser?" YOUTUBE_LITE_SIGNIN_CONTINUE
/* The native page that asks before Sign out: a local Home page, built with
   no request, whose Sign out control is the only one bound to the command. */
#define YOUTUBE_LITE_SIGNOUT_CONFIRM_URL "https://www.youtube.com/?tilefinch_signout=1"
#define YOUTUBE_LITE_CHANNELS_URL "https://www.youtube.com/?tilefinch_channels=1"

/* Same-document fragments of the provider's native controls. The page
   generator links its controls to them, and BrowserEngine handles an
   activation of one of them instead of scrolling to a fragment. */
#define YOUTUBE_LITE_FRAGMENT_ACCOUNT_ACTION "#tilefinch-account-action"
#define YOUTUBE_LITE_FRAGMENT_SIGNOUT "#tilefinch-signout"
#define YOUTUBE_LITE_FRAGMENT_LIKE "#tilefinch-like"
#define YOUTUBE_LITE_FRAGMENT_UNLIKE "#tilefinch-unlike"
#define YOUTUBE_LITE_FRAGMENT_REFRESH "#tilefinch-refresh"

typedef enum {
    YOUTUBE_LITE_ROUTE_NONE = 0,
    YOUTUBE_LITE_ROUTE_HOME,
    YOUTUBE_LITE_ROUTE_SEARCH,
    YOUTUBE_LITE_ROUTE_WATCH,
    YOUTUBE_LITE_ROUTE_CHANNEL,
    YOUTUBE_LITE_ROUTE_PLAYLISTS,
    YOUTUBE_LITE_ROUTE_PLAYLIST,
    /* The signed-in account's watch history, /feed/history. */
    YOUTUBE_LITE_ROUTE_HISTORY,
    YOUTUBE_LITE_ROUTE_ACCOUNT_CHANNELS
} YoutubeLiteRoute;

#define YOUTUBE_PLAYLIST_TITLE_BYTES 128u
typedef struct {
    char video_id[YOUTUBE_VIDEO_ID_CAPACITY];
    char title[YOUTUBE_PLAYLIST_TITLE_BYTES];
} YoutubePlaylistEntry;
typedef struct {
    size_t first;
    size_t count;
    YoutubePlaylistEntry entries[YOUTUBE_LITE_MAXIMUM_RESULTS];
    char next_url[2048];
} YoutubePlaylistPage;

typedef struct {
    Budget *budget;
    char *html;
    size_t html_length;
    size_t source_bytes;
    size_t result_count;
    YoutubeLiteRoute route;
    long status_code;
    char server[64];
    char cf_mitigated[32];
    YoutubePlaylistPage *playlist; /* Budget-owned, playlist routes only. */
    BrowserProviderChannel channel; /* Verified selection, applied only at commit. */
} YoutubeLiteDocument;

/* Native, bounded playlist facts; no page script or DOM marker is trusted.
   Cache access uses the same cookie/request authority as the provider. */
bool youtube_lite_copy_playlist(BrowserSession *, const char *url,
                               YoutubePlaylistPage *page);
/* Explicit Retry discards only this playlist page's cached facts. */
void youtube_lite_forget_playlist_page(BrowserSession *, const char *url);
bool youtube_lite_playlist_selection(const char *url, size_t *index,
                                    bool *all);
bool youtube_lite_playlist_root_url(const char *url, char *output, size_t capacity);

typedef struct YoutubeLiteLoadJob YoutubeLiteLoadJob;

/* Copy only this video's already-cached chapter facts. Never fetch a page or
   return cache-owned pointers; expiry and request-authority rules still apply. */
size_t youtube_lite_copy_chapters(BrowserSession *session, const char *url,
                                 MediaChapter *chapters, size_t capacity);

/* The same cached page's video, then the videos it suggests after it, as a
   queue's only page. False when the page is not cached or suggests none. */
bool youtube_lite_copy_suggestions(BrowserSession *session, const char *url,
                                  YoutubePlaylistPage *page);

/* Preserve a typed query in a locally generated Home document before its
   first layout. Transactional and bounded; failure leaves HTML unchanged. */
bool youtube_lite_home_set_search_value(YoutubeLiteDocument *document,
                                      const char *value, size_t length);

/*
 * Small resolver context retained from the mobile page the provider already
 * fetched. Reusing this bounded BrowserSession-owned record avoids fetching
 * the same multi-megabyte watch page again when playback begins.
 */
typedef struct {
    char api_key[128];
    char visitor[1024];
} YoutubeLiteResolverIdentity;

typedef enum {
    YOUTUBE_LITE_LOAD_PENDING = 0,
    YOUTUBE_LITE_LOAD_SUCCEEDED,
    YOUTUBE_LITE_LOAD_FAILED,
    YOUTUBE_LITE_LOAD_CANCELLED
} YoutubeLiteLoadStatus;

typedef struct {
    size_t pump_calls;
    size_t network_pumps;
    size_t completion_per_mille;
    size_t body_bytes;
    size_t body_callbacks;
    size_t peak_buffered_bytes;
    size_t quota_yields;
    size_t requests_started;
    size_t requests_completed;
    size_t document_cache_hits;
    size_t document_cache_stores;
    size_t transport_samples;
    size_t reused_connections;
    size_t build_slices;
    size_t transform_quota_overruns;
    /* The most bytes one transform slice advanced through the response
       (decode, fact and comments scans, the renderer and metadata walk) or
       emitted as HTML: the slice's size as work, which unlike
       maximum_transform_slice_us does not depend on the host. */
    size_t maximum_transform_slice_bytes;
    /* Every byte the transform slices advanced through or emitted, summed
       (it wraps). With body_bytes and build_slices it tells a pump that did
       work from one that only waited. */
    size_t transform_bytes;
    uint64_t network_us;
    uint64_t build_us;
    uint64_t request_wall_us;
    uint64_t transport_total_us;
    uint64_t dns_us;
    uint64_t tcp_us;
    uint64_t tls_us;
    uint64_t server_us;
    uint64_t body_transfer_us;
    uint64_t admission_collect_us;
    uint64_t maximum_pump_us;
    uint64_t maximum_transform_slice_us;
    uint64_t maximum_irreducible_unit_us;
    long handoff_http_status;
    bool handoff_service_origin;
} YoutubeLiteLoadMetrics;

/*
 * The lightweight provider owns HTTPS home, search, watch, channel and
 * library routes. Unsupported YouTube paths return its local Home surface;
 * account actions never require executing the full service page.
 */
YoutubeLiteRoute youtube_lite_route(const char *url);
/* The video a watch link names, read from the link's canonical form, so
   /live/ID, /embed/ID and http links name the same video as watch?v=ID. */
bool youtube_lite_watch_video_id(const char *url,
                                 char output[YOUTUBE_VIDEO_ID_CAPACITY]);
/* Native Play for a watch entry, including its current start time. On failure,
   leaves the destination unchanged. */
bool youtube_lite_watch_playback_url(const char *entry_url, char *output,
                                     size_t capacity);
bool youtube_lite_navigation_requires_network(const char *url);
/* Only the service's HTTPS session handoff, never an executable feed page. */
bool youtube_lite_signin_handoff_url(const char *url);
/* The local page that asks before Sign out (YOUTUBE_LITE_SIGNOUT_CONFIRM_URL).
   Home's background feed and topic work never run on it. */
bool youtube_lite_signout_confirmation(const char *url);

/*
 * Converts the bounded data embedded in an ordinary mobile YouTube response
 * into a small, script-free HTML document. This pure boundary is shared by
 * retained fixtures and the live loader.
 */
bool youtube_lite_build_document(
    Budget *budget, const char *url, const char *source,
    size_t source_length, YoutubeLiteDocument *document,
    char *error, size_t error_size);

/*
 * Testable form of the same pure boundary for an explicitly requested
 * comments view. comments may be NULL for a response which had no comments.
 */
bool youtube_lite_build_document_with_comments(
    Budget *budget, const char *url, const char *source,
    size_t source_length, const char *comments, size_t comments_length,
    YoutubeLiteDocument *document, char *error, size_t error_size);

/*
 * Fetches the same mobile page data used by YouTube's own UI, accepts its
 * response cookies through BrowserSession, and then invokes the pure builder.
 */
bool youtube_lite_load(
    Budget *budget, BrowserSession *session, const char *url,
    size_t maximum_source_bytes, long timeout_ms,
    YoutubeLiteDocument *document, char *error, size_t error_size);

/*
 * Cooperative form of youtube_lite_load(). Network work is advanced only by
 * pump calls and can be cancelled between them. Initial-data discovery and
 * string decoding advance in 16 KiB transform slices. Renderer discovery,
 * metadata extraction, and HTML emission also advance as bounded,
 * cancellation-safe build slices.
 */
YoutubeLiteLoadJob *youtube_lite_load_begin(
    Budget *budget, BrowserSession *session, const char *url,
    size_t maximum_source_bytes, long timeout_ms,
    char *error, size_t error_size);
YoutubeLiteLoadJob *youtube_lite_load_begin_configured(
    Budget *budget, BrowserSession *session, const char *url,
    bool compact_results, size_t maximum_source_bytes, long timeout_ms,
    char *error, size_t error_size);
YoutubeLiteLoadJob *youtube_lite_load_begin_navigation(
    Budget *, BrowserSession *, const char *url, bool compact_results,
    bool hide_channel_banners,
    size_t maximum_source_bytes, long timeout_ms, const char *initiator,
    bool user_activated, char *error, size_t error_size);
YoutubeLiteLoadStatus youtube_lite_load_pump(
    YoutubeLiteLoadJob *job, const FetchPumpQuota *quota);
YoutubeLiteLoadStatus youtube_lite_load_status(
    const YoutubeLiteLoadJob *job);
void youtube_lite_load_cancel(YoutubeLiteLoadJob *job,
                              const char *reason);
bool youtube_lite_load_take_document(
    YoutubeLiteLoadJob *job, YoutubeLiteDocument *document);
bool youtube_lite_load_metrics(
    const YoutubeLiteLoadJob *job, YoutubeLiteLoadMetrics *metrics);
bool youtube_lite_resolver_identity_get(
    BrowserSession *session, YoutubeLiteResolverIdentity *identity);
const char *youtube_lite_load_error(const YoutubeLiteLoadJob *job);
void youtube_lite_load_destroy(YoutubeLiteLoadJob *job);

void youtube_lite_document_destroy(YoutubeLiteDocument *document);

/* RAM-only personalized feeds. The job uses the ordinary cookie authority,
   performs no sign-in and is advanced only in bounded idle pumps. */
typedef struct YoutubeLiteFeedJob YoutubeLiteFeedJob;
/* Session-local binding, including the selection under a single login.
   Never persist or include it in diagnostics. */
typedef struct {
    uint64_t login;
    BrowserProviderChannel channel;
    bool switching;
} YoutubeLiteOwner;
YoutubeLiteOwner youtube_lite_owner(BrowserSession *);
bool youtube_lite_owner_current(BrowserSession *, const YoutubeLiteOwner *);
typedef enum {
    YOUTUBE_FEED_FAILURE_NONE, YOUTUBE_FEED_FAILURE_TIMEOUT,
    YOUTUBE_FEED_FAILURE_CONFIGURATION, YOUTUBE_FEED_FAILURE_AUTHORIZATION,
    YOUTUBE_FEED_FAILURE_ADMISSION, YOUTUBE_FEED_FAILURE_TRANSPORT,
    YOUTUBE_FEED_FAILURE_HTTP, YOUTUBE_FEED_FAILURE_ORIGIN,
    YOUTUBE_FEED_FAILURE_JSON, YOUTUBE_FEED_FAILURE_AUTHENTICATION,
    YOUTUBE_FEED_FAILURE_BUILD, YOUTUBE_FEED_FAILURE_SESSION_CHANGED
} YoutubeLiteFeedFailure;
/* Fixed fields only. Never export endpoint strings, bodies or auth material. */
typedef struct {
    unsigned phase;
    long http_status;
    long bootstrap_status, api_status, history_status;
    YoutubeLiteFeedFailure failure;
    unsigned history_outcome; /* 0 none, 1 pending, 2 complete, 3 timeout, 4 failed */
    bool transported, same_origin, bootstrap_signed_in, auth_user_known;
    bool request_signed, api_authenticated;
    bool request_admitted, configuration_valid, clock_available;
    size_t result_count;
    /* Last completed hop, numeric backend facts only; never its error text. */
    long transport_code, tls_verify_result;
    bool tls_verify_result_available, tls_verification_failed, transport_timed_out;
} YoutubeLiteFeedDiagnostics;
bool youtube_lite_feed_diagnostics(const YoutubeLiteFeedJob *, YoutubeLiteFeedDiagnostics *);
/* Authentication survives optional history and presentation refusals. Opaque,
   session-local identity only; callers must compare it with the current jar. */
uint64_t youtube_lite_feed_authenticated_identity(const YoutubeLiteFeedJob *);
uint64_t youtube_lite_feed_rejected_identity(const YoutubeLiteFeedJob *);
/* Rebuild only the native header, retaining the owned serialized main body. */
bool youtube_lite_home_rebuild_header(Budget *, bool signed_in, bool compact,
    bool channel_switching,
    const char *body_markup, size_t body_length, YoutubeLiteDocument *);
bool youtube_lite_session_signed_in(BrowserSession *session);
bool youtube_lite_commit_channel(BrowserSession *, const BrowserProviderChannel *);
void youtube_lite_set_channel_switching(BrowserSession *, bool enabled);
/* Opaque RAM-only identity for native login transitions. Never log it. */
uint64_t youtube_lite_session_login_identity(BrowserSession *session);
/* Registers the account cookies YouTube needs to authenticate, so an
   over-long youtube.com Cookie header keeps them (see
   browser_session_set_credential_cookies). */
void youtube_lite_session_register_credentials(BrowserSession *session);
YoutubeLiteFeedJob *youtube_lite_feed_begin(Budget *budget,
    BrowserSession *session, bool subscriptions, bool compact, long timeout_ms);
YoutubeLiteLoadStatus youtube_lite_feed_pump(YoutubeLiteFeedJob *job,
                                            const FetchPumpQuota *quota);
bool youtube_lite_feed_take_document(YoutubeLiteFeedJob *job,
                                    YoutubeLiteDocument *document);
void youtube_lite_feed_destroy(YoutubeLiteFeedJob *job);
/* Explicit user Like/Unlike only; same authority and bounded idle job as feeds.
   Success requires the API's explicit rating state or like-button state
   confirmation, not HTTP 200. */
YoutubeLiteFeedJob *youtube_lite_rating_begin(Budget *budget,
    BrowserSession *session, const char *video_id, bool liked, long timeout_ms);

typedef enum {
    YOUTUBE_LITE_ACTION_NONE = 0,
    YOUTUBE_LITE_ACTION_PLAYLIST_ADD,
    YOUTUBE_LITE_ACTION_PLAYLIST_REMOVE,
    YOUTUBE_LITE_ACTION_SUBSCRIBE,
    YOUTUBE_LITE_ACTION_UNSUBSCRIBE
} YoutubeLiteAccountAction;
/* Explicit native-provider actions only. IDs are bounded, fresh service
   state authorizes edits, and HTTP success alone never confirms a mutation. */
YoutubeLiteFeedJob *youtube_lite_account_action_begin(Budget *budget,
    BrowserSession *session, YoutubeLiteAccountAction action,
    const char *target_id, const char *video_id, long timeout_ms);

#ifndef __PSP__
/* Content-free first-history-card metadata presence for host qualification. */
unsigned youtube_lite_feed_history_metadata(const YoutubeLiteFeedJob *job);

typedef struct YoutubeLiteRatingDiagnostics {
    long bootstrap_status;
    long api_status;
    size_t api_bytes;
    unsigned phase;
    unsigned response_flags;
} YoutubeLiteRatingDiagnostics;
/* Numeric-only host qualification. Never expose headers, body text, IDs,
   cookies or authorization material. */
bool youtube_lite_rating_diagnostics(const YoutubeLiteFeedJob *job,
                                    YoutubeLiteRatingDiagnostics *result);
typedef struct YoutubeLiteAccountDiagnostics {
    long status;
    size_t bytes;
    unsigned phase, flags;
    bool prepared, submitted;
    unsigned candidates, matching, state_flags;
    unsigned mutation_flags, mutation_status;
    bool mutation_bound;
    unsigned model_flags;
    unsigned selection, rechecks; /* 0 unknown, 1 selected, 2 not selected */
} YoutubeLiteAccountDiagnostics;
/* Fixed numeric schema/transport evidence only, never response content. */
bool youtube_lite_account_diagnostics(const YoutubeLiteFeedJob *job,
                                     YoutubeLiteAccountDiagnostics *result);
/* Host-only test entry points into the shipping feed sign-in checks.
   Authentication answers 1 signed in, -1 signed out, 0 unknown for a feed
   API response, read from its top-level responseContext the way the feed
   job reads it. Authorization builds the native SAPISIDHASH header value;
   never expose it in diagnostics, JavaScript, files or the private control
   channel. */
int youtube_lite_test_feed_authentication(const char *json, size_t length);
/* The page builder as for a signed-in session. */
bool youtube_lite_test_build_signed_in(Budget *budget, const char *url,
    const char *source, size_t length, YoutubeLiteDocument *document);
bool youtube_lite_test_feed_authorization(BrowserSession *session,
    const TilefinchRequestContext *context, uint64_t seconds,
    char *output, size_t capacity);
#endif

#endif

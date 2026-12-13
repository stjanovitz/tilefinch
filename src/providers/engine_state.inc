#include "tilefinch/youtube_lite.h"
#include "tilefinch/youtube_resolver.h"

typedef enum {
    YOUTUBE_SIGNIN_IDLE, YOUTUBE_SIGNIN_ACCOUNT, YOUTUBE_SIGNIN_RECOVERING,
    YOUTUBE_SIGNIN_HANDOFF, YOUTUBE_SIGNIN_VERIFYING, YOUTUBE_SIGNIN_VERIFIED,
    YOUTUBE_SIGNIN_FAILED, YOUTUBE_SIGNIN_CANCELLED, YOUTUBE_SIGNIN_MANUAL
} YoutubeSigninState;

/* What happened on the account pages since diagnostics were turned on.
   Counts and fixed classes only, never field contents. */
typedef struct {
    unsigned auth_navigations;
    unsigned activations, activations_without_scripts;
    unsigned form_submits, forms_not_sent;
    unsigned text_edits;
    unsigned form_posts;
    unsigned token_kind;
    size_t token_length;
    unsigned post_target, post_landing, post_outcome;
    long post_http_status;
    bool post_pending;
    /* The last POST's redirect chain, and the host class of the hop a
       failure happened on (browser_engine_youtube_host_class). */
    FetchChainFacts post_chain;
    unsigned post_failed_host;
    /* Google refusing the browser on accounts.google.com
       (SiteIdentityAccountsRefusal): how often, and the last one's class
       and reason number. */
    unsigned refusals, refusal_class, refusal_reason;
} BrowserSigninTrail;

/* Native provider state, owned by providers/engine.inc. The facade's
   navigation, commit, finish, cancel and idle paths reach it through that
   file's hooks; it still reads the compact-results preference for site
   adapters and the topics-publishing flag when preparing a candidate shell. */
typedef struct {
    bool compact_results;
    bool channel_banners;
    bool topics;
    uint64_t login_verified;
    /* Last identity the provider rejected and reported signed out. */
    uint64_t login_rejected;
    unsigned login_events;
    /* The navigation in flight may end on a /sorry/ page that counts as an
       accounts.google.com refusal (site_identity_accounts_request). */
    bool accounts_request;
    bool signin_diagnostics;
    BrowserSigninTrail signin_trail;
    unsigned signin_retries;
    YoutubeSigninState signin_state;
    YoutubeLiteFeedDiagnostics signin_feed;
    long handoff_http_status;
    bool handoff_service_origin;
    unsigned feed_build_outcome, feed_publication_outcome;
    bool header_dirty;
    unsigned header_attempts;
    bool topics_attempted;
    uint64_t topics_page;
    YoutubeLiteLoadJob *topics_job;
    YoutubeLiteFeedJob *feed_job;
    YoutubeLiteFeedJob *like_job;
    YoutubeLiteFeedJob *account_job;
    lxb_dom_node_t *account_nodes[16];
    size_t account_node_count;
    YoutubeLiteAccountAction account_action;
    BrowserYoutubeFeedState account_state;
    BrowserYoutubeFeedState account_painted_state;
    uint64_t account_page;
    uint64_t account_shell;
    size_t account_layout_generation;
    BrowserYoutubeFeedState like_state;
    bool like_selected;
#ifndef __PSP__
    YoutubeLiteRatingDiagnostics rating_diagnostics;
    YoutubeLiteAccountDiagnostics account_diagnostics;
    unsigned history_metadata;
#endif
    uint64_t like_page;
    YoutubeLiteOwner like_owner;
    BrowserYoutubeFeedState like_painted_state;
    size_t like_layout_generation;
    uint64_t like_shell;
    lxb_dom_node_t *like_node;
    lxb_dom_node_t *unlike_node;
    lxb_dom_node_t *signout_node;
    /* The committed header is the signed-in one (it has the Account menu). */
    bool account_header;
    uint64_t controls_page;
    YoutubeLiteDocument feed_pending;
    YoutubeLiteOwner feed_owner;
    BrowserYoutubeFeedState feed_state;
    uint64_t browsing_page;
    bool browsing;
    bool refresh_confirmed;
    BrowserYoutubeFeedState status_painted_state;
    size_t status_layout_generation;
    uint64_t status_shell;
} SiteProviderState;

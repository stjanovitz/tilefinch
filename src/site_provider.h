#ifndef TILEFINCH_SITE_PROVIDER_H
#define TILEFINCH_SITE_PROVIDER_H

#include "tilefinch/browser_engine.h"
#include "tilefinch/site_adapter.h"

/* Shared ceiling for full-document walks: history, focus and provider controls. */
#define BROWSER_ENGINE_DOM_WALK_LIMIT 8192u
bool browser_engine_input_ready(const BrowserEngine *);
bool browser_engine_finish_input(BrowserEngine *, bool);

/* Private link-time contract, not a plugin ABI. The app supplies the hooks
   in a separate object. No global registration or callback indirection on
   the device. The desktop library compiles these calls away entirely. */
#ifdef TILEFINCH_APP_PROVIDER
#define SITE_PROVIDER_MAX_BYTES (64u * 1024u)
extern const size_t provider_state_bytes;
void provider_initialize(BrowserEngine *);
void provider_attach(BrowserSession *);
#define provider_publishing(engine) ((engine)->provider_publishing)
bool provider_home(const char *);
bool provider_search(const char *);
bool provider_media_supported(const char *);
bool provider_playback_url(const char *, char *, size_t);
const char *provider_play_entry(const BrowserEngine *, lxb_dom_node_t *);
const char *provider_commit_destination(const SiteAdapterDocument *, const char *);
void provider_commit_selection(BrowserEngine *, const SiteAdapterDocument *);
void provider_preferences(const BrowserEngine *, SiteAdapterPreferences *);
bool provider_recover(BrowserEngine *, bool *started);
bool provider_pump(BrowserEngine *, bool *visual_changed);
void provider_note_request(
    BrowserEngine *engine, const char *url, const char *method,
    const char *body, size_t body_length);
void provider_note_activation(
    BrowserEngine *engine, const ControllerAction *action);
void provider_note_text_edit(BrowserEngine *engine);
void provider_search_edited(BrowserEngine *engine);
void provider_on_navigation_begin(
    BrowserEngine *engine, const char *url, bool signin_recovery);
void provider_on_commit(BrowserEngine *engine,
                                             bool committed);
void provider_note_landing(
    BrowserEngine *engine, BrowserNavigationJobStatus outcome,
    const FetchChainFacts *handoff_chain, long handoff_http_status);
void provider_on_finish(
    BrowserEngine *engine, BrowserNavigationJobStatus outcome,
    const SiteAdapterLoadMetrics *adapter, const FetchChainFacts *chain, long response);
size_t provider_cancel(BrowserEngine *engine);
void provider_browsing(BrowserEngine *engine, bool user_input);
bool provider_result_focused(BrowserEngine *engine);
/* Return true only when the provider handled the authored focus ring.
   The supplied box and stroke are in device pixels. */
bool provider_paint_focus(BrowserEngine *, int x, int y, int width, int height,
                          int stroke, int offset);
bool provider_activate(BrowserEngine *engine,
                                            ControllerAction *action,
                                            bool activated, bool *finished);

/* Only the engine commits or rolls back a replacement. The adapter may
   rebind its controls before the restored focus is painted. */
void *site_host_state(const BrowserEngine *);
NavigationSession *site_host_page(const BrowserEngine *);
BrowserController *site_host_controls(const BrowserEngine *);
BrowserSession *site_host_session(const BrowserEngine *);
Budget *site_host_budget(const BrowserEngine *);
void site_host_clear_error(BrowserEngine *);
bool site_host_active(const BrowserEngine *);
bool site_host_replace(BrowserEngine *, const char *html, size_t length,
                       bool preserve_focus, void (*bind)(BrowserEngine *));
bool site_host_navigate(BrowserEngine *, const char *url, bool history, bool recovery);
lxb_dom_node_t *browser_engine_history_walk_next(lxb_dom_node_t *, lxb_dom_node_t *);
lxb_dom_node_t *browser_engine_attribute_owner(lxb_dom_node_t *, const lxb_char_t *, size_t);
#else
static inline void provider_note_request(
    BrowserEngine *engine, const char *url, const char *method,
    const char *body, size_t body_length)
{
    (void)engine; (void)url; (void)method; (void)body; (void)body_length;
}
static inline void provider_note_activation(
    BrowserEngine *engine, const ControllerAction *action)
{
    (void)engine; (void)action;
}
static inline void provider_note_text_edit(BrowserEngine *engine)
{
    (void)engine;
}
static inline void provider_search_edited(BrowserEngine *engine)
{
    (void)engine;
}
static inline void provider_on_navigation_begin(
    BrowserEngine *engine, const char *url, bool signin_recovery)
{
    (void)engine; (void)url; (void)signin_recovery;
}
static inline void provider_on_commit(BrowserEngine *engine,
                                             bool committed)
{
    (void)engine; (void)committed;
}
static inline void provider_note_landing(
    BrowserEngine *engine, BrowserNavigationJobStatus outcome,
    const FetchChainFacts *handoff_chain, long handoff_http_status)
{
    (void)engine; (void)outcome; (void)handoff_chain; (void)handoff_http_status;
}
#define provider_on_finish(engine, outcome, adapter, chain, response) ((void)(adapter))
static inline size_t provider_cancel(BrowserEngine *engine)
{
    (void)engine; return 0;
}
static inline void provider_browsing(BrowserEngine *engine, bool user_input)
{
    (void)engine; (void)user_input;
}
static inline bool provider_result_focused(BrowserEngine *engine)
{
    (void)engine; return 0;
}
#define provider_paint_focus(...) false
static inline bool provider_activate(BrowserEngine *engine,
                                            ControllerAction *action,
                                            bool activated, bool *finished)
{
    (void)engine; (void)action; (void)activated; (void)finished; return 0;
}
#define provider_initialize(engine) ((void)0)
#define provider_attach(session) ((void)0)
#define provider_publishing(engine) false
#define provider_home(url) false
#define provider_search(url) false
#define provider_media_supported(url) false
#define provider_playback_url(source, url, capacity) false
#define provider_play_entry(engine, node) NULL
#define provider_commit_destination(document, url) (url)
#define provider_commit_selection(engine, document) ((void)0)
#define provider_preferences(engine, out) ((void)0)
#define provider_state_bytes 0u
#endif

#endif

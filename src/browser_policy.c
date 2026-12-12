#include "tilefinch/browser_policy.h"
#include "tilefinch/platform.h"

#include "tilefinch/content_blocker.h"
#include "tilefinch/script_admission.h"
#include "tilefinch/url.h"

#include <stdio.h>
#include <string.h>

void browser_default_track_preferences(
    const BrowserProfile *profile, const char *system_language,
    YoutubeTrackPreferences *preferences)
{
    if (preferences == NULL) return;
    *preferences = (YoutubeTrackPreferences) {0};
    BrowserVideoLanguage language = browser_profile_video_language(profile);
    preferences->prefer_original_audio =
        language == BROWSER_VIDEO_LANGUAGE_ORIGINAL;
    const char *tag = browser_video_language_tag(
        language, system_language);
    if (tag == NULL)
        tag = browser_video_language_tag(
            BROWSER_VIDEO_LANGUAGE_SYSTEM, system_language);
    snprintf(preferences->audio_language,
             sizeof(preferences->audio_language), "%s",
             tag == NULL ? "en" : tag);
    BrowserSubtitleLanguage subtitle =
        browser_profile_subtitle_language(profile);
    preferences->caption_same_as_audio =
        subtitle == BROWSER_SUBTITLE_LANGUAGE_SAME_AS_AUDIO;
    const char *caption_tag = browser_subtitle_language_tag(
        subtitle, system_language, preferences->audio_language);
    if (caption_tag != NULL)
        snprintf(preferences->caption_language,
                 sizeof(preferences->caption_language), "%s", caption_tag);
    const char *alternate_tag = browser_alternate_language_tag(
        browser_profile_alternate_language(profile));
    if (alternate_tag != NULL)
        snprintf(preferences->alternate_language,
                 sizeof(preferences->alternate_language), "%s",
                 alternate_tag);
}

/* Keep URL resolution and its scratch buffer off the per-frame stack. */
#if defined(__GNUC__)
__attribute__((noinline))
#endif
static void browser_youtube_focused_video_id(const BrowserEngine *engine,
                                              char id[YOUTUBE_VIDEO_ID_CAPACITY])
{
    char url[256];
    if (!browser_engine_focused_provider_media_url(engine, url, sizeof(url))
        || !youtube_watch_url_video_id(url, id))
        id[0] = '\0';
}

bool browser_youtube_observe_focus(const BrowserEngine *engine,
                                   BrowserYoutubeFocus *observed)
{
    if (!observed) return false;
    const BrowserController *controller = browser_engine_controller_view(engine);
    const NavigationSession *session = browser_engine_navigation_view(engine);
    if (!controller || !session || !session->page.loaded) {
        if (!observed->document_id) return false;
        *observed = (BrowserYoutubeFocus){0};
        return true;
    }
    const NavigationPage *page = &session->page;
    if (observed->document_id == page->instance_id
        && observed->focus_serial == controller->focus_serial
        && observed->focus_moves == controller->focus_moves
        && observed->focus_index == controller->focus_index
        && observed->focus_kind == controller->focus_kind
        && observed->relayouts == session->incremental_relayouts
        && observed->url_revision == page->url_revision
        && observed->content_generation == page->document.content_generation)
        return false;
    *observed = (BrowserYoutubeFocus) {
        .document_id = page->instance_id,
        .focus_serial = controller->focus_serial,
        .focus_moves = controller->focus_moves,
        .focus_index = controller->focus_index,
        .focus_kind = controller->focus_kind,
        .relayouts = session->incremental_relayouts,
        .url_revision = page->url_revision,
        .content_generation = page->document.content_generation
    };
    browser_youtube_focused_video_id(engine, observed->video_id);
    return true;
}

static const NavigationEntry *recovery_entry(const NavigationSession *session)
{
    /* Wi-Fi sign-in has an isolated, disposable browsing context. The
       idle checkpoint must honor the same boundary as an explicit save. */
    if (!session || browser_session_captive_portal_active(session->browser_session))
        return NULL;
    const NavigationEntry *entry = navigation_current(session);
    return navigation_entry_is_same_document(session, entry) ? entry : NULL;
}

void browser_recovery_observe(BrowserRecoveryTracker *tracker,
                              const BrowserEngine *engine, uint64_t now_us)
{
    const NavigationSession *session = browser_engine_navigation_view(engine);
    const NavigationEntry *entry = recovery_entry(session);
    if (!tracker) return;
    *tracker = (BrowserRecoveryTracker) {
        .document_id = entry ? session->page.instance_id : 0,
        .url_revision = entry ? session->page.url_revision : 0,
        .scroll_y = entry ? entry->scroll_y : 0,
        .last_change_us = now_us
    };
}

bool browser_recovery_record_current(const BrowserProfile *profile,
                                     const char *path, const BrowserEngine *engine)
{
    if (!path || !browser_profile_restore_last_page(profile)) return false;
    const NavigationEntry *entry = recovery_entry(browser_engine_navigation_view(engine));
    if (!entry || !browser_recovery_url_supported(entry->url)) return false;
    if (browser_recovery_save(path, entry->url, entry->scroll_y)) return true;
    tilefinch_platform_log_message("tilefinch-recovery: save failed");
    return false;
}

bool browser_recovery_poll(BrowserRecoveryTracker *tracker,
                           const BrowserProfile *profile, const char *path,
                           const BrowserEngine *engine, uint64_t now_us)
{
    if (!tracker) return false;
    if (!path || !browser_profile_restore_last_page(profile)) {
        if (tracker->document_id) *tracker = (BrowserRecoveryTracker){0};
        return false;
    }
    const NavigationSession *session = browser_engine_navigation_view(engine);
    const NavigationEntry *entry = recovery_entry(session);
    if (!entry) return false;
    const NavigationPage *page = &session->page;
    if (tracker->document_id != page->instance_id
        || tracker->url_revision != page->url_revision
        || tracker->scroll_y != entry->scroll_y) {
        tracker->document_id = page->instance_id;
        tracker->url_revision = page->url_revision;
        tracker->scroll_y = entry->scroll_y;
        tracker->dirty = browser_recovery_url_supported(entry->url);
        tracker->last_change_us = now_us;
        return false;
    }
    if (!tracker->dirty || now_us < tracker->last_change_us
        || now_us - tracker->last_change_us < UINT64_C(2000000)
        || (tracker->attempted && (now_us < tracker->last_attempt_us
            || now_us - tracker->last_attempt_us < UINT64_C(30000000))))
        return false;
    /* A full or missing storage device must not cause writes every frame. */
    tracker->attempted = true;
    tracker->last_attempt_us = now_us;
    tracker->dirty = !browser_recovery_record_current(profile, path, engine);
    return !tracker->dirty;
}

bool browser_basic_fallback_consulted(BrowserBasicFallbackMode mode,
                                  bool explicit_reader_request)
{
    return mode != BROWSER_BASIC_FALLBACK_OFF && !explicit_reader_request;
}

BrowserBasicFallbackDecision browser_basic_fallback_decide(
    BrowserBasicFallbackMode mode, BrowserBasicViewRecovery recovery)
{
    if (mode == BROWSER_BASIC_FALLBACK_OFF)
        return BROWSER_BASIC_DECISION_KEEP_PAGE;
    switch (recovery) {
    case BROWSER_BASIC_VIEW_RECOVERY_DEFERRED:
        return BROWSER_BASIC_DECISION_DEFER;
    case BROWSER_BASIC_VIEW_RECOVERY_AVAILABLE:
        return mode == BROWSER_BASIC_FALLBACK_ASK
            ? BROWSER_BASIC_DECISION_ASK : BROWSER_BASIC_DECISION_SWITCH;
    case BROWSER_BASIC_VIEW_RECOVERY_UNAVAILABLE:
        return BROWSER_BASIC_DECISION_UNAVAILABLE;
    case BROWSER_BASIC_VIEW_RECOVERY_NONE:
    default:
        return BROWSER_BASIC_DECISION_KEEP_PAGE;
    }
}

bool browser_basic_fallback_recheck(BrowserBasicFallbackMode mode,
                                bool extracted_view_active,
                                bool recovery_pending, bool runtime_ok,
                                bool memory_limited_or_retired,
                                bool failure_examined)
{
    if (mode == BROWSER_BASIC_FALLBACK_OFF || extracted_view_active
        || recovery_pending) return false;
    return (!runtime_ok || memory_limited_or_retired) && !failure_examined;
}

bool browser_basic_fallback_navigation_reloadable(long http_status,
                                              bool internal_url)
{
    return !internal_url
        && http_status >= 200 && http_status <= 299;
}

bool browser_basic_fallback_boot_page_examined(bool loaded, bool native_home,
                                           bool internal_url)
{
    return loaded && !native_home && !internal_url;
}

BrowserBasicDefaultReason browser_basic_default_reason(
    BrowserBasicFallbackMode mode, bool javascript_allowed,
    bool script_memory_noted)
{
    return mode == BROWSER_BASIC_FALLBACK_AUTOMATIC && javascript_allowed
            && script_memory_noted
        ? BROWSER_BASIC_DEFAULT_SCRIPT_MEMORY : BROWSER_BASIC_DEFAULT_NONE;
}

/* The same request (normalized, without the fragment). */
bool browser_basic_same_request(const char *a, const char *b)
{
    char a_key[TILEFINCH_URL_SERIALIZED_LIMIT];
    char b_key[TILEFINCH_URL_SERIALIZED_LIMIT];
    if (a == NULL || b == NULL) return false;
    if (tilefinch_url_request_key(a, a_key, sizeof(a_key))
        && tilefinch_url_request_key(b, b_key, sizeof(b_key)))
        return strcmp(a_key, b_key) == 0;
    return strcmp(a, b) == 0;
}

static bool browser_basic_default_site_listed(
    const char (*sites)[CONTENT_BLOCKER_HOST_LIMIT], size_t count,
    const char *url)
{
    char site[CONTENT_BLOCKER_HOST_LIMIT];
    if (!content_blocker_site_from_url(url, site)) return false;
    for (size_t i = 0; i < count; i++)
        if (strcmp(sites[i], site) == 0) return true;
    return false;
}

/* Adds URL's site to a session list; a full list forgets its oldest. */
static void browser_basic_default_site_add(
    char (*sites)[CONTENT_BLOCKER_HOST_LIMIT], uint8_t *count,
    const char *url)
{
    char site[CONTENT_BLOCKER_HOST_LIMIT];
    if (browser_basic_default_site_listed(
            (const char (*)[CONTENT_BLOCKER_HOST_LIMIT]) sites, *count, url)
        || !content_blocker_site_from_url(url, site))
        return;
    if (*count >= BROWSER_BASIC_DEFAULT_FULL_SITE_LIMIT) {
        memmove(sites[0], sites[1],
                sizeof(sites[0]) * (BROWSER_BASIC_DEFAULT_FULL_SITE_LIMIT - 1u));
        *count = BROWSER_BASIC_DEFAULT_FULL_SITE_LIMIT - 1u;
    }
    snprintf(sites[(*count)++], CONTENT_BLOCKER_HOST_LIMIT, "%s", site);
}

/* The site loads in full: this session's list, or the profile's mark. */
static bool browser_basic_default_full_site(const BrowserBasicDefault *state,
                                        const BrowserProfile *profile,
                                        const char *url)
{
    return (state != NULL
            && browser_basic_default_site_listed(
                   (const char (*)[CONTENT_BLOCKER_HOST_LIMIT])
                       state->full_sites,
                   state->full_site_count, url))
        || browser_profile_site_loads_in_full(profile, url);
}

static void browser_basic_default_set(BrowserBasicDefault *state,
                                  BrowserBasicDefaultPhase phase,
                                  BrowserBasicDefaultReason reason,
                                  const char *url)
{
    state->phase = phase;
    state->reason = reason;
    if (url == NULL || snprintf(state->url, sizeof(state->url), "%s", url)
            >= (int) sizeof(state->url))
        state->url[0] = '\0';
}

static bool browser_basic_default_get(const char *method)
{
    if (method == NULL || method[0] == '\0') return true;
    static const char get[] = "GET";
    for (size_t at = 0; at < sizeof(get); at++) {
        char c = method[at];
        if (c >= 'a' && c <= 'z') c = (char) (c - 'a' + 'A');
        if (c != get[at]) return false;
    }
    return true;
}

/* What a navigation start makes of the state, without changing it. */
static BrowserBasicDefaultPhase browser_basic_default_plan(
    const BrowserBasicDefault *state, const BrowserProfile *profile,
    const char *url, const char *method, BrowserBasicDefaultReason *reason)
{
    bool allowed = browser_profile_javascript_allowed_for_url(profile, url);
    *reason = BROWSER_BASIC_DEFAULT_NONE;
    bool full_page = state->phase == BROWSER_BASIC_DEFAULT_FULL_REQUESTED
        && state->url[0] != '\0'
        && browser_basic_same_request(state->url, url);
    /* Only a GET opens in Basic view: a form's POST result is the
       server's answer to it, and neither recovery route could repeat it
       (both reload the address). */
    if (!full_page && browser_basic_default_get(method)
        && !browser_basic_default_full_site(state, profile, url))
        *reason = browser_basic_default_reason(
            browser_profile_basic_fallback_mode(profile), allowed,
            browser_profile_site_script_memory_stopped(profile, url));
    if (*reason != BROWSER_BASIC_DEFAULT_NONE)
        return BROWSER_BASIC_DEFAULT_BASIC_LOADING;
    return full_page ? BROWSER_BASIC_DEFAULT_FULL_LOADING
                     : BROWSER_BASIC_DEFAULT_IDLE;
}

static bool browser_basic_default_apply(BrowserBasicDefault *state,
                                    const BrowserProfile *profile,
                                    const char *url,
                                    BrowserBasicDefaultPhase phase,
                                    BrowserBasicDefaultReason reason)
{
    browser_basic_default_set(state, phase, reason,
                          phase == BROWSER_BASIC_DEFAULT_IDLE ? NULL : url);
    return phase == BROWSER_BASIC_DEFAULT_BASIC_LOADING
        ? false : browser_profile_javascript_allowed_for_url(profile, url);
}

bool browser_basic_default_navigation(BrowserBasicDefault *state,
                                  const BrowserProfile *profile,
                                  const char *url, const char *method)
{
    if (state == NULL)
        return browser_profile_javascript_allowed_for_url(profile, url);
    BrowserBasicDefaultReason reason;
    BrowserBasicDefaultPhase phase =
        browser_basic_default_plan(state, profile, url, method, &reason);
    return browser_basic_default_apply(state, profile, url, phase, reason);
}

bool browser_basic_default_begin(BrowserBasicDefault *state,
                             const BrowserProfile *profile,
                             BrowserEngine *engine, const char *url,
                             const char *method)
{
    if (state == NULL)
        return browser_engine_set_javascript_enabled(
            engine, browser_profile_javascript_allowed_for_url(profile, url));
    BrowserBasicDefaultReason reason;
    BrowserBasicDefaultPhase phase =
        browser_basic_default_plan(state, profile, url, method, &reason);
    bool javascript = phase != BROWSER_BASIC_DEFAULT_BASIC_LOADING
        && browser_profile_javascript_allowed_for_url(profile, url);
    /* The engine refuses while another navigation is pending: that load
       keeps its own state. */
    if (!browser_engine_set_javascript_enabled(engine, javascript))
        return false;
    (void) browser_basic_default_apply(state, profile, url, phase, reason);
    return true;
}

void browser_basic_default_abandon(BrowserBasicDefault *state,
                               const BrowserProfile *profile,
                               BrowserEngine *engine)
{
    if (state == NULL) return;
    if (state->phase == BROWSER_BASIC_DEFAULT_BASIC_LOADING) {
        /* The load ran, or was to run, without page JavaScript: the
           site's policy again. */
        (void) browser_engine_set_javascript_enabled(
            engine,
            browser_profile_javascript_allowed_for_url(profile, state->url));
    }
    browser_basic_default_failed(state);
}

void browser_basic_default_request_full_page(BrowserBasicDefault *state,
                                         const char *url)
{
    if (state == NULL) return;
    if (url == NULL || url[0] == '\0') {
        browser_basic_default_set(state, BROWSER_BASIC_DEFAULT_IDLE,
                              BROWSER_BASIC_DEFAULT_NONE, NULL);
        return;
    }
    browser_basic_default_set(state, BROWSER_BASIC_DEFAULT_FULL_REQUESTED,
                          BROWSER_BASIC_DEFAULT_NONE, url);
}

BrowserBasicDefaultCommit browser_basic_default_commit(BrowserBasicDefault *state,
                                               BrowserProfile *profile,
                                               const char *loaded_url,
                                               bool *profile_changed)
{
    if (profile_changed != NULL) *profile_changed = false;
    if (state == NULL) return BROWSER_BASIC_DEFAULT_COMMIT_NONE;
    BrowserBasicDefaultPhase phase = state->phase;
    BrowserBasicDefaultCommit result = BROWSER_BASIC_DEFAULT_COMMIT_NONE;
    /* Each commit replaces the page presented in Basic view by default. */
    state->presented_document_id = 0;
    if (phase == BROWSER_BASIC_DEFAULT_BASIC_LOADING) {
        /* The load ran without scripts, wherever it ended up. The
           requested address stays for browser_basic_default_presentable and
           browser_basic_default_keep_full_page. */
        state->phase = BROWSER_BASIC_DEFAULT_IDLE;
        state->reason = BROWSER_BASIC_DEFAULT_NONE;
        return BROWSER_BASIC_DEFAULT_COMMIT_BASIC;
    }
    if (phase == BROWSER_BASIC_DEFAULT_FULL_LOADING) {
        /* The full page loaded: open the site normally until its scripts
           run out of memory again. */
        bool changed = browser_profile_site_script_memory_stopped(
                           profile, loaded_url)
            && browser_profile_set_site_script_memory_stopped(
                   profile, loaded_url, false);
        if (browser_profile_site_script_memory_stopped(profile, state->url)
            && browser_profile_set_site_script_memory_stopped(
                   profile, state->url, false))
            changed = true;
        if (profile_changed != NULL) *profile_changed = changed;
        result = BROWSER_BASIC_DEFAULT_COMMIT_FULL;
    }
    browser_basic_default_set(state, BROWSER_BASIC_DEFAULT_IDLE,
                          BROWSER_BASIC_DEFAULT_NONE, NULL);
    return result;
}

void browser_basic_default_failed(BrowserBasicDefault *state)
{
    if (state != NULL && state->phase != BROWSER_BASIC_DEFAULT_FULL_REQUESTED)
        browser_basic_default_set(state, BROWSER_BASIC_DEFAULT_IDLE,
                              BROWSER_BASIC_DEFAULT_NONE, NULL);
}

bool browser_basic_default_reader_wins(const BrowserProfile *profile,
                                   const char *loaded_url,
                                   bool reader_requested)
{
    return reader_requested
        || browser_profile_reader_site_always(profile, loaded_url);
}

bool browser_basic_default_presentable(const BrowserBasicDefault *state,
                                   const BrowserProfile *profile,
                                   const char *loaded_url,
                                   const ReaderDocumentAnalysis *analysis)
{
    if (analysis == NULL || analysis->dropped_controls != 0
        /* A script-free app shell ("enable JavaScript") has nothing to
           read: the page needs its scripts. */
        || analysis->visible_text_bytes < SCRIPT_HEAVY_SHELL_TEXT_BYTES)
        return false;
    /* A redirect to another site lands on a page that was not noted: it
       loads with its scripts, and the requested site loads in full. */
    char requested[CONTENT_BLOCKER_HOST_LIMIT], landed[CONTENT_BLOCKER_HOST_LIMIT];
    if (state != NULL && state->url[0] != '\0'
        && content_blocker_site_from_url(state->url, requested)
        && content_blocker_site_from_url(loaded_url, landed)
        && strcmp(requested, landed) != 0
        && !browser_profile_site_script_memory_stopped(profile, loaded_url))
        return false;
    return true;
}

bool browser_basic_default_keep_full_page(BrowserBasicDefault *state,
                                      BrowserProfile *profile,
                                      const char *loaded_url, bool remember)
{
    if (state == NULL) return false;
    /* The requested address's site: after a redirect, the landing page's
       would not be asked about on the next visit. */
    const char *url = state->url[0] != '\0' ? state->url : loaded_url;
    browser_basic_default_site_add(state->full_sites, &state->full_site_count,
                               url);
    bool changed = remember
        && browser_profile_set_site_loads_in_full(profile, url, true);
    state->url[0] = '\0';
    return changed;
}

bool browser_basic_default_presented(BrowserBasicDefault *state,
                                     const char *loaded_url, uint64_t document_id)
{
    if (!state || !loaded_url || !document_id) return false;
    state->presented_document_id = document_id;
    state->url[0] = '\0';
    bool first = !browser_basic_default_site_listed(
        (const char (*)[CONTENT_BLOCKER_HOST_LIMIT]) state->noticed_sites,
        state->noticed_site_count, loaded_url);
    browser_basic_default_site_add(state->noticed_sites,
                               &state->noticed_site_count, loaded_url);
    return first;
}

bool browser_basic_default_page_current(const BrowserBasicDefault *state,
                                       uint64_t document_id)
{
    return state && document_id && state->presented_document_id == document_id;
}

bool browser_basic_default_scripts_off_offer_allowed(
    BrowserBasicFallbackMode mode, const BrowserBasicDefault *state,
    const BrowserProfile *profile, const char *url)
{
    return mode != BROWSER_BASIC_FALLBACK_AUTOMATIC
        || browser_basic_default_full_site(state, profile, url);
}

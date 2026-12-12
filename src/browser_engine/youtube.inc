/* YouTube provider policy owned by the engine facade: the feed, like,
   account and sign-in state machines, their native controls and notices,
   and the idle pumps that publish provider pages. browser_engine.c includes
   this file once, ahead of browser_engine_run_idle_work; the hooks the
   facade calls before that point are declared near the top of
   browser_engine.c. The facade's generic paths reach this state only
   through the hooks at the end of the file and the idle steps. */

static void browser_engine_clear_youtube_work(BrowserEngine *engine)
{
#ifndef __PSP__
    engine->youtube.history_metadata = 0u;
#endif
    youtube_lite_load_destroy(engine->youtube.topics_job);
    engine->youtube.topics_job = NULL;
    youtube_lite_feed_destroy(engine->youtube.feed_job);
    engine->youtube.feed_job = NULL;
    youtube_lite_feed_destroy(engine->youtube.like_job);
    engine->youtube.like_job = NULL;
    youtube_lite_feed_destroy(engine->youtube.account_job);
    engine->youtube.account_job = NULL;
    if (engine->youtube.account_state == BROWSER_YOUTUBE_FEED_LOADING)
        engine->youtube.account_state = BROWSER_YOUTUBE_FEED_FAILED;
    if (engine->youtube.like_state == BROWSER_YOUTUBE_FEED_LOADING)
        engine->youtube.like_state = BROWSER_YOUTUBE_FEED_FAILED;
    youtube_lite_document_destroy(&engine->youtube.feed_pending);
    engine->youtube.feed_owner = (YoutubeLiteOwner) {0};
    if (engine->youtube.feed_state == BROWSER_YOUTUBE_FEED_LOADING
        || engine->youtube.feed_state == BROWSER_YOUTUBE_FEED_READY)
        engine->youtube.feed_state = BROWSER_YOUTUBE_FEED_FAILED;
}

static void browser_engine_youtube_browsing(BrowserEngine *engine, bool user_input)
{
    if (youtube_lite_route(engine->navigation.page.document_url) != YOUTUBE_LITE_ROUTE_HOME)
        return;
    engine->youtube.browsing_page = engine->navigation.page.instance_id;
    engine->youtube.browsing = true;
    /* A later interaction supersedes confirmation; an already-scrolled
       viewport observed by the idle pump does not. */
    if (user_input) engine->youtube.refresh_confirmed = false;
}

static bool browser_engine_youtube_result_focused(BrowserEngine *engine)
{
    if (youtube_lite_route(engine->navigation.page.document_url) != YOUTUBE_LITE_ROUTE_HOME)
        return false;
    /* Header and refresh order may change; a numeric link index cannot
       distinguish browsing a result from focusing a header action. */
    lxb_dom_node_t *node = controller_focused_node(&engine->controller);
    for (unsigned depth = 0; node != NULL && depth < 8u; depth++, node = node->parent) {
        size_t length = 0;
        const char *name = document_attribute(node, "class", &length);
        if (name != NULL && ((length == 4u && memcmp(name, "card", 4u) == 0)
            || (length == 10u && memcmp(name, "result-row", 10u) == 0))) return true;
        if (name != NULL && length == 12u && memcmp(name, "account-menu", 12u) == 0
            && lxb_dom_element_has_attribute(lxb_dom_interface_element(node),
                (const lxb_char_t *) "open", 4u)) return true;
    }
    return false;
}

BrowserYoutubeFeedState browser_engine_youtube_feed_state(const BrowserEngine *engine)
{
    return engine == NULL ? BROWSER_YOUTUBE_FEED_IDLE : engine->youtube.feed_state;
}

BrowserYoutubeFeedState browser_engine_youtube_like_state(const BrowserEngine *engine)
{
    return engine == NULL ? BROWSER_YOUTUBE_FEED_IDLE : engine->youtube.like_state;
}

bool browser_engine_youtube_like_selected(const BrowserEngine *engine)
{
    return engine != NULL && engine->youtube.like_selected;
}

BrowserYoutubeFeedState browser_engine_youtube_account_state(const BrowserEngine *engine)
{
    return engine == NULL ? BROWSER_YOUTUBE_FEED_IDLE : engine->youtube.account_state;
}

#ifndef __PSP__
unsigned browser_engine_youtube_history_metadata(const BrowserEngine *engine)
{
    return engine == NULL ? 0u : engine->youtube.history_metadata;
}

bool browser_engine_youtube_rating_diagnostics(const BrowserEngine *engine,
    YoutubeLiteRatingDiagnostics *result)
{
    if (engine == NULL || result == NULL) return false;
    *result = engine->youtube.rating_diagnostics;
    return true;
}

bool browser_engine_youtube_account_diagnostics(const BrowserEngine *engine,
    YoutubeLiteAccountDiagnostics *result)
{
    if (engine == NULL || result == NULL) return false;
    *result = engine->youtube.account_diagnostics;
    return true;
}
#endif

/* Bind account mutations only to a control we committed from the native
   provider, never to an author-supplied fragment or public DOM marker. */
static lxb_dom_node_t *browser_engine_history_walk_next(
    lxb_dom_node_t *root, lxb_dom_node_t *node);

static void browser_engine_bind_youtube_controls(BrowserEngine *engine)
{
    engine->youtube.like_node = NULL;
    engine->youtube.unlike_node = NULL;
    engine->youtube.signout_node = NULL;
    engine->youtube.account_header = false;
    engine->youtube.account_node_count = 0;
    engine->youtube.controls_page = engine->navigation.page.instance_id;
    if (youtube_lite_route(engine->navigation.page.document_url) == YOUTUBE_LITE_ROUTE_NONE)
        return;
    /* Bind the committed provider tree, including controls in disclosures.
       Opening them later changes visibility, not provenance. */
    lxb_dom_node_t *root = lxb_dom_interface_node(engine->navigation.page.document.html);
    lxb_dom_node_t *node = root;
    for (unsigned visited = 0u; node != NULL && visited < BROWSER_ENGINE_DOM_WALK_LIMIT;
         visited++, node = browser_engine_history_walk_next(root, node)) {
        if (node->type == LXB_DOM_NODE_TYPE_ELEMENT && node->local_name == LXB_TAG_DETAILS) {
            size_t length = 0;
            const char *id = document_attribute(node, "id", &length);
            if (id != NULL && length == sizeof("yt-account-menu") - 1u
                && memcmp(id, "yt-account-menu", length) == 0)
                engine->youtube.account_header = true;
        }
        if (node->type != LXB_DOM_NODE_TYPE_ELEMENT || node->local_name != LXB_TAG_A) continue;
        size_t action_length = 0;
        const char *account_action = document_attribute(node,
            "data-yt-action", &action_length);
        if (account_action != NULL && action_length == 1u
            && account_action[0] >= '1' && account_action[0] <= '4'
            && engine->youtube.account_node_count < 16u)
            engine->youtube.account_nodes[engine->youtube.account_node_count++] = node;
        size_t length = 0;
        const char *id = document_attribute(node, "id", &length);
        if (id != NULL && length == sizeof("yt-like-action") - 1u
            && memcmp(id, "yt-like-action", length) == 0) {
            engine->youtube.like_node = node;
        } else if (id != NULL && length == sizeof("yt-unlike-action") - 1u
            && memcmp(id, "yt-unlike-action", length) == 0) {
            engine->youtube.unlike_node = node;
        } else if (id != NULL && length == sizeof("yt-signout-action") - 1u
            && memcmp(id, "yt-signout-action", length) == 0) {
            engine->youtube.signout_node = node;
        }
    }
}

static bool browser_engine_youtube_notice_paint(BrowserEngine *engine,
                                               const char *name, const char *label)
{
    LayoutDocument *layout = &engine->navigation.page.layout;
    for (size_t i = 0; i < layout->node_box_count; i++) {
        LayoutNodeBox *box = &layout->node_boxes[i];
        size_t length = 0;
        const char *id = document_attribute(box->node, "id", &length);
        if (id == NULL || length != strlen(name) || memcmp(id, name, length) != 0)
            continue;
        /* Replacing logical runs with a pre-shaped notice invalidates their
           old bidi offsets. Keep unrelated sidecars and their glyph storage. */
        size_t retained = 0;
        for (size_t at = 0; at < layout->bidi_command_count; at++) {
            LayoutBidiCommand value = layout->bidi_commands[at];
            if (value.command_index >= box->command_start
                && value.command_index < box->command_end) continue;
            layout->bidi_commands[retained++] = value;
        }
        bool changed = retained != layout->bidi_command_count;
        layout->bidi_command_count = retained;
        bool first_text = true;
        for (size_t at = box->command_start; at < box->command_end && at < layout->count; at++) {
            DrawCommand *command = &layout->commands[at];
            if (command->type != DRAW_TEXT) continue;
            /* Inline layout emits a run per word. Publish the notice once,
               not once at every old word position. The reserved line keeps
               result geometry and the user's focus stable. */
            const char *text = first_text ? label : "";
            uint32_t text_length = first_text ? (uint32_t) strlen(label) : 0u;
            int width = first_text ? box->width : 0;
            int x = box->x;
            if (first_text && tilefinch_ui_language_right_to_left(
                    tilefinch_ui_translation_bound_language())) {
                const FontFace *face = font_context_face(layout->fonts,
                    layout->web_fonts, draw_command_font_family(command));
                int fixed = font_text_width_at_size_fixed(face, text, text_length,
                    draw_command_text_font_size_fixed(command), false);
                width = (fixed + 63) / 64;
                if (width > box->width) width = box->width;
                x += box->width - width;
            }
            if (command->text != text || command->text_length != text_length
                || command->width != width || command->x != x) {
                command->text = text;
                command->text_length = text_length;
                command->width = width;
                command->radius &= ~LAYOUT_TEXT_RTL;
                draw_command_set_text_x_fixed(command, x * 64);
                changed = true;
            }
            first_text = false;
        }
        if (changed) tile_cache_invalidate_rect(&engine->render,
            box->x, box->y, box->x + box->width, box->y + box->height);
        return changed;
    }
    return false;
}

static bool browser_engine_youtube_status_paint(BrowserEngine *engine)
{
    if (!engine->render_ready || youtube_lite_route(engine->navigation.page.document_url)
            != YOUTUBE_LITE_ROUTE_HOME) return false;
    if (engine->youtube.status_painted_state == engine->youtube.feed_state
        && engine->youtube.status_layout_generation == engine->navigation.incremental_relayouts
        && engine->youtube.status_shell == engine->render_shell_serial) return false;
    static const char *const labels[] = {
        "Search above or select Refresh.", "Reloading suggestions...",
        "New suggestions ready - select Refresh.", "Suggestions up to date.",
        "Suggestions unavailable - try Refresh.", "Sign in to view your subscriptions."
    };
    bool changed = browser_engine_youtube_notice_paint(engine, "yt-feed-status",
        tilefinch_ui_text(labels[engine->youtube.feed_state]));
    engine->youtube.status_painted_state = engine->youtube.feed_state;
    engine->youtube.status_layout_generation = engine->navigation.incremental_relayouts;
    engine->youtube.status_shell = engine->render_shell_serial;
    return changed;
}

bool browser_engine_set_youtube_compact_results(
    BrowserEngine *engine, bool compact)
{
    if (engine == NULL || engine->state != BROWSER_ENGINE_ACTIVE) {
        return false;
    }
    engine->youtube.compact_results = compact;
    clear_error(engine);
    return true;
}

bool browser_engine_youtube_compact_results(const BrowserEngine *engine)
{
    return engine == NULL || engine->youtube.compact_results;
}

bool browser_engine_set_youtube_channel_banners(
    BrowserEngine *engine, bool shown)
{
    if (engine == NULL || engine->state != BROWSER_ENGINE_ACTIVE) return false;
    engine->youtube.channel_banners = shown;
    clear_error(engine);
    return true;
}

bool browser_engine_youtube_channel_banners(const BrowserEngine *engine)
{
    return engine == NULL || engine->youtube.channel_banners;
}

bool browser_engine_youtube_channel_switching(const BrowserEngine *engine)
{
    return engine != NULL && engine->session.youtube_channel_switching;
}

bool browser_engine_set_youtube_channel_switching(BrowserEngine *engine, bool enabled)
{
    if (engine == NULL || engine->state != BROWSER_ENGINE_ACTIVE) return false;
    if (engine->session.youtube_channel_switching != enabled) {
        youtube_lite_set_channel_switching(&engine->session, enabled);
        if (engine->navigation_work.status == BROWSER_NAVIGATION_JOB_PENDING
            && youtube_lite_route(engine->navigation_work.url) != YOUTUBE_LITE_ROUTE_NONE)
            browser_engine_cancel_navigation(engine, "YouTube channel switching setting changed");
        browser_engine_clear_youtube_work(engine);
        engine->youtube.like_state = BROWSER_YOUTUBE_FEED_IDLE;
        engine->youtube.like_owner = (YoutubeLiteOwner) {0};
        engine->youtube.account_state = BROWSER_YOUTUBE_FEED_IDLE;
    }
    clear_error(engine);
    return true;
}

bool browser_engine_youtube_topics(const BrowserEngine *engine)
{
    return engine == NULL || engine->youtube.topics;
}

static bool browser_engine_youtube_signin_pending(const BrowserEngine *engine)
{
    return engine->youtube.signin_state >= YOUTUBE_SIGNIN_ACCOUNT
        && engine->youtube.signin_state <= YOUTUBE_SIGNIN_VERIFYING;
}

bool browser_engine_set_youtube_topics(BrowserEngine *engine, bool enabled)
{
    if (engine == NULL || engine->state != BROWSER_ENGINE_ACTIVE) return false;
    if (engine->youtube.topics == enabled) return true;
    engine->youtube.topics = enabled;

    /* This preference controls anonymous topics, not personalized work. */
    if (engine->youtube.feed_job != NULL || engine->youtube.feed_owner.login != 0
        || browser_engine_youtube_signin_pending(engine)
        || youtube_lite_session_signed_in(&engine->session)) return true;
    if (enabled) {
        if (engine->youtube.topics_job == NULL && engine->youtube.feed_pending.html == NULL)
            engine->youtube.topics_attempted = false;
    } else if (engine->youtube.topics_job != NULL || engine->youtube.feed_pending.html != NULL) {
        youtube_lite_load_destroy(engine->youtube.topics_job);
        engine->youtube.topics_job = NULL;
        youtube_lite_document_destroy(&engine->youtube.feed_pending);
        engine->youtube.feed_state = BROWSER_YOUTUBE_FEED_IDLE;
    }
    return true;
}

unsigned browser_engine_take_youtube_login_events(BrowserEngine *engine)
{
    if (engine == NULL) return 0;
    unsigned events = engine->youtube.login_events;
    engine->youtube.login_events = 0;
    return events;
}

bool browser_engine_youtube_login_verified(const BrowserEngine *engine)
{
    if (engine == NULL || engine->youtube.login_verified == 0) return false;
    return engine->youtube.login_verified == youtube_lite_session_login_identity(
        (BrowserSession *) &engine->session);
}

uint64_t browser_engine_youtube_login_identity(const BrowserEngine *engine)
{
    return browser_engine_youtube_login_verified(engine) ? engine->youtube.login_verified : 0;
}

void browser_engine_set_youtube_signin_diagnostics(BrowserEngine *engine, bool enabled)
{
    if (engine == NULL) return;
    engine->youtube.signin_diagnostics = enabled;
    memset(&engine->youtube.signin_trail, 0, sizeof(engine->youtube.signin_trail));
    engine->youtube.signin_feed = (YoutubeLiteFeedDiagnostics) {0};
    engine->youtube.handoff_http_status = 0;
    engine->youtube.handoff_service_origin = false;
    engine->youtube.feed_build_outcome = engine->youtube.feed_publication_outcome = 0;
    engine->session.cookie_diagnostics = (BrowserCookieDiagnostics) {.enabled = enabled};
}

static bool browser_engine_youtube_auth_origin(const char *url);

/* Which kind of account page a URL is. Fixed classes so that no path, account
   hint or query value can reach a shared report. */
static unsigned browser_engine_youtube_signin_page_class(const char *url)
{
    if (url == NULL || !browser_engine_youtube_auth_origin(url)) return 0u;
    const char *path = strstr(url, "://");
    path = path == NULL ? NULL : strchr(path + 3, '/');
    if (path == NULL) return 6u;
    char bounded[96];
    size_t length = strcspn(path, "?#");
    if (length >= sizeof(bounded)) length = sizeof(bounded) - 1u;
    memcpy(bounded, path, length);
    bounded[length] = '\0';
    if (strstr(bounded, "rejected") != NULL) return 1u;
    if (strstr(bounded, "challenge") != NULL) return 2u;
    if (strstr(bounded, "identifier") != NULL) return 3u;
    if (strstr(bounded, "accountchooser") != NULL) return 4u;
    if (strstr(bounded, "speedbump") != NULL) return 5u;
    return 6u;
}

/* The sign-in hosts a redirect chain passes through, as a fixed class: 0
   none, 1 accounts.google.com, 2 a YouTube host other than
   accounts.youtube.com, 3 accounts.youtube.com, 4 another Google host
   (country sites take part in the handoff), 5 anything else. */
static unsigned browser_engine_youtube_host_class(const char *host)
{
    if (host == NULL || host[0] == '\0') return 0u;
    if (strcasecmp(host, "accounts.google.com") == 0) return 1u;
    if (strcasecmp(host, "accounts.youtube.com") == 0) return 3u;
    size_t length = strlen(host);
    if (tilefinch_host_within(host, length, "youtube.com", 11u)) return 2u;
    if (tilefinch_host_within(host, length, "google.com", 10u)
        || strncasecmp(host, "accounts.google.", 16u) == 0) return 4u;
    return 5u;
}

/* What the page's anti-bot check put in the form, by kind and length:
   0 no field, 1 empty, 2 script-disabled marker, 3 failure marker, 4 token. */
static unsigned browser_engine_youtube_token_kind(const char *body, size_t length,
                                                  size_t *token_length)
{
    static const char field[] = "bgresponse=";
    const size_t field_length = sizeof(field) - 1u;
    *token_length = 0;
    for (size_t at = 0; body != NULL && at + field_length <= length;) {
        if (memcmp(body + at, field, field_length) == 0) {
            const char *value = body + at + field_length;
            const char *end = memchr(value, '&', length - at - field_length);
            size_t size = end != NULL ? (size_t) (end - value)
                                      : length - at - field_length;
            *token_length = size;
            if (size == 0) return 1u;
            if (size == 11u && memcmp(value, "js_disabled", 11u) == 0) return 2u;
            if (size >= 3u && memcmp(value, "FNL", 3u) == 0) return 3u;
            return 4u;
        }
        const char *next = memchr(body + at, '&', length - at);
        if (next == NULL) break;
        at = (size_t) (next - body) + 1u;
    }
    return 0u;
}

static void browser_engine_youtube_note_request(
    BrowserEngine *engine, const char *url, const char *method,
    const char *body, size_t body_length)
{
    engine->youtube.accounts_request = site_identity_accounts_request(
        url, engine->navigation.page.loaded
                 ? engine->navigation.page.document_url : NULL);
    if (!engine->youtube.signin_diagnostics) return;
    unsigned target = browser_engine_youtube_signin_page_class(url);
    if (target == 0u) return;
    engine->youtube.signin_trail.auth_navigations++;
    if (strcasecmp(method, "POST") != 0) return;
    engine->youtube.signin_trail.form_posts++;
    engine->youtube.signin_trail.post_target = target;
    engine->youtube.signin_trail.post_landing = 0u;
    engine->youtube.signin_trail.post_outcome = 0u;
    engine->youtube.signin_trail.post_http_status = 0;
    memset(&engine->youtube.signin_trail.post_chain, 0,
           sizeof(engine->youtube.signin_trail.post_chain));
    engine->youtube.signin_trail.post_failed_host = 0u;
    engine->youtube.signin_trail.post_pending = true;
    engine->youtube.signin_trail.token_kind = browser_engine_youtube_token_kind(
        body, body_length, &engine->youtube.signin_trail.token_length);
}

static void browser_engine_youtube_note_activation(
    BrowserEngine *engine, const ControllerAction *action)
{
    if (!engine->youtube.signin_diagnostics
        || browser_engine_youtube_signin_page_class(
               engine->navigation.page.document_url) == 0u) return;
    engine->youtube.signin_trail.activations++;
    if (engine->navigation.page.runtime == NULL)
        engine->youtube.signin_trail.activations_without_scripts++;
    if (action->type == CONTROLLER_ACTION_FORM_SUBMIT)
        engine->youtube.signin_trail.form_submits++;
    if (action->form_not_sent) engine->youtube.signin_trail.forms_not_sent++;
}

static void browser_engine_youtube_note_text_edit(BrowserEngine *engine)
{
    if (engine->youtube.signin_diagnostics
        && browser_engine_youtube_signin_page_class(
               engine->navigation.page.document_url) != 0u)
        engine->youtube.signin_trail.text_edits++;
}

static void browser_engine_youtube_search_edited(BrowserEngine *engine)
{
    if (!engine->youtube.refresh_confirmed || !engine->navigation.page.loaded
        || engine->navigation.page.runtime != NULL
        || youtube_lite_route(engine->navigation.page.document_url) != YOUTUBE_LITE_ROUTE_HOME)
        return;
    size_t length = 0;
    const char *id = document_attribute(controller_focused_node(&engine->controller), "id", &length);
    if (id == NULL || length != sizeof("yt-search") - 1u
        || memcmp(id, "yt-search", length) != 0) return;
    /* A refresh confirmed before this edit does not own the live field.
       Hold recommendations until the user explicitly chooses Refresh again. */
    browser_engine_youtube_browsing(engine, true);
}

/* Lengths only; no field contents enter diagnostics. */
static bool browser_engine_youtube_signin_text_present(const BrowserEngine *engine)
{
    for (size_t i = 0; i < engine->navigation.page.layout.control_count; i++) {
        const ControlRegion *control = &engine->navigation.page.layout.controls[i];
        if (control->type != CONTROL_INPUT && control->type != CONTROL_TEXTAREA
            && control->type != CONTROL_EDITABLE) continue;
        size_t length = 0;
        if (document_control_value(control->node, &length) == NULL)
            (void) document_attribute(control->node, "value", &length);
        if (length != 0) return true;
    }
    return false;
}

bool browser_engine_youtube_signin_report(const BrowserEngine *engine, char *out, size_t capacity)
{
    if (out == NULL || capacity == 0) return false;
    out[0] = '\0';
    if (engine == NULL || !engine->youtube.signin_diagnostics) return false;
    const YoutubeLiteFeedDiagnostics *feed = &engine->youtube.signin_feed;
    const BrowserCookieDiagnostics *cookies = &engine->session.cookie_diagnostics;
    uint64_t identity = youtube_lite_session_login_identity((BrowserSession *) &engine->session);
    const NavigationSession *navigation = &engine->navigation;
    const NavigationScriptStop *stop = &navigation->page.script_stop;
    const BrowserSigninTrail *trail = &engine->youtube.signin_trail;
    unsigned long heap_limit_kib = 0;
    if (navigation->page.runtime != NULL) {
        ScriptHeapGrowth growth;
        script_runtime_heap_growth(navigation->page.runtime, &growth);
        heap_limit_kib = (unsigned long) (growth.limit / 1024u);
    }
    /* Only enum/boolean/count fields, never generic errors or identity hashes. */
    int n = snprintf(out, capacity,
        "Tilefinch YouTube sign-in diagnostics v5\n"
        "stage=%u recovery-attempts=%u scripts-enabled=%u runtime-present=%u degraded=%u\n"
        "handoff-http-status=%ld handoff-service-origin=%u\n"
        "dynamic-transport-failures=%zu dynamic-authority-failures=%zu dynamic-source-failures=%zu allocation-refusals=%zu\n"
        "session-cookie-present=%u server-verified=%u feed-state=%u\n"
        "parsed-results=%zu pending-publication=%u\n"
        "build-outcome=%u publication-outcome=%u continue-available=%u\n"
        "bootstrap-status=%ld api-status=%ld history-status=%ld failure-kind=%u\n"
        "configuration-valid=%u clock-available=%u api-request-admitted=%u history-outcome=%u\n"
        "feed-phase=%u http-status=%ld transported=%u same-origin=%u bootstrap-signed-in=%u auth-index-known=%u request-signed=%u api-authenticated=%u\n"
        "transport-code=%ld transport-timed-out=%u tls-result-available=%u tls-result=%ld tls-failed=%u\n"
        "cookie-refusals=%zu byte-refusals=%zu slot-refusals=%zu allocation-refusals=%zu policy-ignored=%zu evictions=%zu\n"
        "script-stop=%u stop-after-commit-ms=%lu stop-heap-limit-kib=%lu stop-heap-used-kib=%lu stop-heap-refusals=%lu stop-refused-kib=%lu stop-refused-reason=%u stop-budget-free-kib=%lu\n"
        "document-scripts-enabled=%u memory-limited=%u memory-rescued=%u heap-used-kib=%lu heap-limit-kib=%lu\n"
        "budget-current-kib=%lu budget-peak-kib=%lu budget-limit-kib=%lu page-age-s=%lu\n"
        "scripts-discovered=%zu scripts-loaded=%zu scripts-failed=%zu scripts-skipped-quota=%zu scripts-skipped-pressure=%zu scripts-cost-rejected=%zu\n"
        "frames-discovered=%zu frames-loaded=%zu frames-failed=%zu\n"
        "page-class=%u document-http-status=%ld text-present=%u auth-navigations=%u\n"
        "activations=%u activations-without-scripts=%u form-submits=%u forms-not-sent=%u text-edits=%u\n"
        "form-posts=%u token-kind=%u token-length=%zu post-target=%u post-outcome=%u post-http-status=%ld post-landing=%u\n"
        "accounts-refusals=%u refusal-class=%u refusal-reason=%u\n"
        /* One compact line, so the report still fits one QR code: class,
           hops, failed hop, failed host class, limit, the failing hop's
           header bytes and Set-Cookie count, the chain's largest header
           block and Set-Cookie count, then milliseconds to the first byte,
           to the end, and allowed (docs/DIAGNOSTIC_QR.md). */
        "post-chain=%u,%u,%u,%u,%u,%u,%u,%u,%u,%lu,%lu,%lu\n",
        engine->youtube.signin_state, engine->youtube.signin_retries,
        engine->navigation.scripts_enabled, engine->navigation.page.runtime != NULL,
        engine->navigation.page.script_degradation_observed,
        engine->youtube.handoff_http_status >= 100 && engine->youtube.handoff_http_status <= 599
            ? engine->youtube.handoff_http_status : 0L, engine->youtube.handoff_service_origin,
        engine->navigation.page.script_result.dynamic_script_transport_failures,
        engine->navigation.page.script_result.dynamic_script_authority_failures,
        engine->navigation.page.script_result.dynamic_script_source_failures,
        engine->budget.failure_count,
        identity != 0, identity != 0 && engine->youtube.login_verified == identity,
        engine->youtube.feed_state,
        feed->result_count, engine->youtube.feed_pending.html != NULL,
        engine->youtube.feed_build_outcome, engine->youtube.feed_publication_outcome,
        browser_engine_youtube_signin_continue_available(engine),
        feed->bootstrap_status >= 100 && feed->bootstrap_status <= 599 ? feed->bootstrap_status : 0L,
        feed->api_status >= 100 && feed->api_status <= 599 ? feed->api_status : 0L,
        feed->history_status >= 100 && feed->history_status <= 599 ? feed->history_status : 0L,
        feed->failure,
        feed->configuration_valid, feed->clock_available, feed->request_admitted, feed->history_outcome,
        feed->phase, feed->http_status >= 100 && feed->http_status <= 599 ? feed->http_status : 0L,
        feed->transported, feed->same_origin, feed->bootstrap_signed_in,
        feed->auth_user_known, feed->request_signed, feed->api_authenticated,
        feed->transport_code, feed->transport_timed_out,
        feed->tls_verify_result_available, feed->tls_verify_result, feed->tls_verification_failed,
        cookies->refused, cookies->byte_refusals, cookies->slot_refusals,
        cookies->allocation_refusals, cookies->policy_ignored, cookies->evictions,
        (unsigned) stop->reason, (unsigned long) stop->after_commit_ms,
        (unsigned long) stop->heap_limit_kib, (unsigned long) stop->heap_used_kib,
        (unsigned long) stop->heap_refusals, (unsigned long) stop->refused_kib,
        (unsigned) stop->refused_reason, (unsigned long) stop->budget_free_kib,
        navigation->document_scripts_enabled, navigation->page.script_memory_limited,
        navigation->page.script_memory_rescued,
        navigation->page.runtime != NULL
            ? (unsigned long) (script_runtime_heap_used(navigation->page.runtime) / 1024u) : 0ul,
        heap_limit_kib,
        (unsigned long) (engine->budget.current / 1024u),
        (unsigned long) (engine->budget.peak / 1024u),
        (unsigned long) (engine->budget.limit / 1024u),
        navigation->page.committed_us != 0
            ? (unsigned long) ((tilefinch_platform_monotonic_time_us()
                                - navigation->page.committed_us) / 1000000u) : 0ul,
        navigation->script_discovered, navigation->script_loaded, navigation->script_failed,
        navigation->script_skipped_quota, navigation->script_skipped_pressure,
        navigation->script_cost_class_rejections,
        navigation->frames_discovered, navigation->frames_loaded, navigation->frames_failed,
        browser_engine_youtube_signin_page_class(navigation->page.document_url),
        navigation->last_http_status >= 100 && navigation->last_http_status <= 599
            ? navigation->last_http_status : 0L,
        browser_engine_youtube_signin_text_present(engine),
        trail->auth_navigations, trail->activations, trail->activations_without_scripts,
        trail->form_submits, trail->forms_not_sent, trail->text_edits,
        trail->form_posts, trail->token_kind, trail->token_length,
        trail->post_target, trail->post_outcome,
        trail->post_http_status >= 100 && trail->post_http_status <= 599
            ? trail->post_http_status : 0L,
        trail->post_landing,
        trail->refusals, trail->refusal_class, trail->refusal_reason,
        trail->post_chain.failure, trail->post_chain.redirects,
        trail->post_chain.failed_hop, trail->post_failed_host,
        trail->post_chain.limit,
        trail->post_chain.hop_header_bytes, trail->post_chain.hop_set_cookies,
        trail->post_chain.maximum_header_bytes, trail->post_chain.set_cookies,
        (unsigned long) trail->post_chain.first_byte_ms,
        (unsigned long) trail->post_chain.elapsed_ms,
        (unsigned long) trail->post_chain.timeout_ms);
    if (n < 0 || (size_t) n >= capacity) { out[0] = '\0'; return false; }
    return true;
}

static const char youtube_signin_entry[] = YOUTUBE_LITE_SIGNIN_URL;

static bool browser_engine_youtube_auth_origin(const char *url)
{
    return tilefinch_url_same_origin(url, "https://accounts.google.com/")
        || tilefinch_url_same_origin(url, "https://support.google.com/")
        || tilefinch_url_same_origin(url, "https://accounts.youtube.com/");
}

bool browser_engine_youtube_signin_continue_available(const BrowserEngine *engine)
{
    return engine != NULL && engine->navigation.page.loaded
        && !browser_engine_navigation_pending(engine)
        && (browser_engine_youtube_signin_pending(engine)
            || engine->youtube.signin_state == YOUTUBE_SIGNIN_FAILED
            || engine->youtube.signin_state == YOUTUBE_SIGNIN_MANUAL)
        && browser_engine_youtube_auth_origin(engine->navigation.page.document_url);
}

const char *browser_engine_youtube_signin_continue_target(const BrowserEngine *engine)
{
    if (!browser_engine_youtube_signin_continue_available(engine)) return NULL;
    /* Existing service cookies may belong to an earlier account or a revoked
       session. Always finish the current account flow through its stable GET. */
    return youtube_signin_entry;
}

static void browser_engine_note_youtube_signin_navigation(BrowserEngine *engine, const char *url)
{
    if (strcmp(url, "https://www.youtube.com/?tilefinch_signin=1") == 0
        && browser_engine_youtube_signin_continue_available(engine)) {
        engine->youtube.signin_state = YOUTUBE_SIGNIN_HANDOFF;
    } else if (strcmp(url, youtube_signin_entry) == 0
        || strcmp(url, YOUTUBE_LITE_ACCOUNT_CHOOSER_URL) == 0) {
        engine->session.youtube_channel = (BrowserYoutubeChannel) {0};
        engine->youtube.signin_retries = 0;
        engine->youtube.signin_state = YOUTUBE_SIGNIN_ACCOUNT;
        engine->youtube.login_events |= BROWSER_YOUTUBE_LOGIN_STARTED;
        engine->youtube.handoff_http_status = 0;
        engine->youtube.handoff_service_origin = false;
    } else if (browser_engine_youtube_signin_pending(engine)) {
        if (youtube_lite_signin_handoff_url(url)) engine->youtube.signin_state = YOUTUBE_SIGNIN_HANDOFF;
        else if (!browser_engine_youtube_auth_origin(url)
            && youtube_lite_route(url) == YOUTUBE_LITE_ROUTE_NONE)
            engine->youtube.signin_state = YOUTUBE_SIGNIN_IDLE;
    }
}

/* Native control activations. Each provider control links to a
   same-document fragment from youtube_lite.h; activating it runs the
   provider command instead of a fragment scroll. A command whose own
   conditions do not hold leaves the activation to the generic path. */
static bool browser_engine_youtube_account_command(BrowserEngine *engine,
                                                   ControllerAction *action)
{
    lxb_dom_node_t *node = controller_focused_node(&engine->controller);
    bool owned = false;
    for (size_t i = 0; i < engine->youtube.account_node_count; i++)
        owned |= engine->youtube.account_nodes[i] == node;
    if (!owned) return false;
    if (engine->youtube.account_job == NULL) {
#ifndef __PSP__
        memset(&engine->youtube.account_diagnostics, 0, sizeof(engine->youtube.account_diagnostics));
#endif
        char target[128] = {0}, video[YOUTUBE_VIDEO_ID_CAPACITY] = {0};
        size_t length = 0;
        const char *value = document_attribute(node, "data-yt-target", &length);
        bool valid = value != NULL && length < sizeof(target);
        if (valid) memcpy(target, value, length);
        value = document_attribute(node, "data-yt-video", &length);
        valid = valid && value != NULL && length < sizeof(video);
        if (valid) memcpy(video, value, length);
        value = document_attribute(node, "data-yt-action", &length);
        valid = valid && value != NULL && length == 1u && value[0] >= '1' && value[0] <= '4';
        engine->youtube.account_action = valid
            ? (YoutubeLiteAccountAction) (value[0] - '0') : YOUTUBE_LITE_ACTION_NONE;
        engine->youtube.account_page = engine->navigation.page.instance_id;
        if (valid) engine->youtube.account_job = youtube_lite_account_action_begin(
            &engine->budget, &engine->session, engine->youtube.account_action,
            target, video, engine->config.navigation_timeout_ms);
        engine->youtube.account_state = engine->youtube.account_job != NULL
            ? BROWSER_YOUTUBE_FEED_LOADING : youtube_lite_session_signed_in(&engine->session)
            ? BROWSER_YOUTUBE_FEED_FAILED : BROWSER_YOUTUBE_FEED_SIGN_IN_REQUIRED;
    }
    action->type = CONTROLLER_ACTION_CONTROL; action->url[0] = '\0';
    return true;
}

/* The Google account cookies sign-in leaves in the jar: the account session
   set on google.com (SID, HSID, SSID, APISID, SAPISID, SIDCC and their
   __Secure-1P/3P forms) and the login and account-chooser cookies of
   accounts.google.com (LSID, __Host-1P/3PLSID, __Host-GAPS,
   ACCOUNT_CHOOSER). Search preference and consent cookies are not sign-in
   state and stay. */
static bool browser_engine_google_signin_cookie(const char *name)
{
    static const char *const names[] = {
        "SID", "HSID", "SSID", "APISID", "SAPISID", "SIDCC", "LSID",
        "ACCOUNT_CHOOSER", "__Host-GAPS"
    };
    static const char *const prefixes[] = {
        "__Secure-1P", "__Secure-3P", "__Host-1P", "__Host-3P"
    };
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++)
        if (strcmp(name, names[i]) == 0) return true;
    for (size_t i = 0; i < sizeof(prefixes) / sizeof(prefixes[0]); i++)
        if (strncmp(name, prefixes[i], strlen(prefixes[i])) == 0) return true;
    return false;
}

/* Sign-out clears the provider cookies and the Google account sign-in that
   produced them, so the next Sign in asks for the account again, then
   navigates home: the action stays a navigation, retargeted to the YouTube
   home page. Its control is only on the page that asks first
   (YOUTUBE_LITE_SIGNOUT_CONFIRM_URL), reached from the Account panel. */
static bool browser_engine_youtube_signout_command(BrowserEngine *engine,
                                                   ControllerAction *action)
{
    if (engine->youtube.signout_node == NULL
        || controller_focused_node(&engine->controller) != engine->youtube.signout_node)
        return false;
    browser_engine_clear_youtube_work(engine);
    engine->session.youtube_channel = (BrowserYoutubeChannel) {0};
    (void) browser_session_cookie_clear_domain(&engine->session, "https://youtube.com/");
    (void) browser_session_cookie_clear_named(&engine->session, "https://google.com/",
                                              browser_engine_google_signin_cookie);
    engine->youtube.login_verified = false;
    engine->youtube.signin_state = YOUTUBE_SIGNIN_IDLE;
    engine->youtube.login_events = BROWSER_YOUTUBE_LOGIN_SIGNED_OUT;
    engine->youtube.feed_state = BROWSER_YOUTUBE_FEED_IDLE;
    engine->youtube.like_state = BROWSER_YOUTUBE_FEED_IDLE;
    snprintf(action->url, sizeof(action->url), "https://www.youtube.com/");
    return true;
}

static void browser_engine_youtube_sync_like_owner(BrowserEngine *engine)
{
    if (engine->youtube.like_page != engine->navigation.page.instance_id
        || (engine->youtube.like_state == BROWSER_YOUTUBE_FEED_CURRENT
            && !youtube_lite_owner_current(&engine->session, &engine->youtube.like_owner))) {
        youtube_lite_feed_destroy(engine->youtube.like_job);
        engine->youtube.like_job = NULL;
        engine->youtube.like_page = engine->navigation.page.instance_id;
        engine->youtube.like_state = BROWSER_YOUTUBE_FEED_IDLE;
        engine->youtube.like_owner = (YoutubeLiteOwner) {0};
    }
}

static bool browser_engine_youtube_rating_command(BrowserEngine *engine,
                                                  ControllerAction *action,
                                                  lxb_dom_node_t *control)
{
    if (control == NULL
        || controller_focused_node(&engine->controller) != control) return false;
    bool liked = controller_focused_node(&engine->controller) == engine->youtube.like_node;
    browser_engine_youtube_sync_like_owner(engine);
    if (engine->youtube.like_job == NULL
        && (engine->youtube.like_state != BROWSER_YOUTUBE_FEED_CURRENT
            || engine->youtube.like_selected != liked)) {
#ifndef __PSP__
        memset(&engine->youtube.rating_diagnostics, 0, sizeof(engine->youtube.rating_diagnostics));
#endif
        char id[YOUTUBE_VIDEO_ID_CAPACITY];
        bool signed_in = youtube_lite_session_signed_in(&engine->session);
        if (signed_in && youtube_lite_watch_video_id(engine->navigation.page.document_url, id))
            engine->youtube.like_job = youtube_lite_rating_begin(&engine->budget,
                &engine->session, id, liked, engine->config.navigation_timeout_ms);
        engine->youtube.like_selected = liked;
        engine->youtube.like_state = engine->youtube.like_job != NULL
            ? BROWSER_YOUTUBE_FEED_LOADING : signed_in ? BROWSER_YOUTUBE_FEED_FAILED
            : BROWSER_YOUTUBE_FEED_SIGN_IN_REQUIRED;
    }
    action->type = CONTROLLER_ACTION_CONTROL;
    action->url[0] = '\0';
    return true;
}

static bool browser_engine_youtube_like_command(BrowserEngine *engine,
                                                ControllerAction *action)
{
    return browser_engine_youtube_rating_command(
        engine, action, engine->youtube.like_node);
}

static bool browser_engine_youtube_unlike_command(BrowserEngine *engine,
                                                  ControllerAction *action)
{
    return browser_engine_youtube_rating_command(
        engine, action, engine->youtube.unlike_node);
}

static void browser_engine_youtube_sync_topics_owner(BrowserEngine *engine)
{
    uint64_t generation = engine->navigation.page.instance_id;
    if (engine->youtube.topics_page == generation) return;
    browser_engine_clear_youtube_work(engine);
    engine->youtube.topics_page = generation;
    engine->youtube.topics_attempted = false;
    engine->youtube.refresh_confirmed = false;
    engine->youtube.feed_state = BROWSER_YOUTUBE_FEED_IDLE;
    const NavigationEntry *entry = navigation_current(&engine->navigation);
    engine->youtube.browsing = (engine->youtube.browsing_page == generation
                                && engine->youtube.browsing)
        || (entry != NULL && entry->scroll_y > 0)
        || browser_engine_youtube_result_focused(engine);
}

static bool browser_engine_youtube_refresh_command(BrowserEngine *engine,
                                                   ControllerAction *action)
{
    /* Refresh can be pressed before the first idle turn. Establish its page
       owner before arming it so generation setup will not discard it. */
    browser_engine_youtube_sync_topics_owner(engine);
    engine->youtube.refresh_confirmed = true;
    engine->youtube.header_attempts = 0;
    if (engine->youtube.feed_pending.html == NULL && engine->youtube.feed_job == NULL
        && engine->youtube.topics_job == NULL) engine->youtube.topics_attempted = false;
    action->type = CONTROLLER_ACTION_CONTROL;
    action->url[0] = '\0';
    return true;
}

typedef struct {
    const char *fragment;
    /* The page route the control lives on; YOUTUBE_LITE_ROUTE_NONE: any. */
    YoutubeLiteRoute route;
    /* Only on a script-free native provider page whose controls were bound
       to the current committed document. */
    bool native_controls;
    bool (*run)(BrowserEngine *engine, ControllerAction *action);
} BrowserEngineYoutubeCommand;

static const BrowserEngineYoutubeCommand browser_engine_youtube_commands[] = {
    {YOUTUBE_LITE_FRAGMENT_ACCOUNT_ACTION, YOUTUBE_LITE_ROUTE_NONE, true,
     browser_engine_youtube_account_command},
    {YOUTUBE_LITE_FRAGMENT_SIGNOUT, YOUTUBE_LITE_ROUTE_NONE, true,
     browser_engine_youtube_signout_command},
    {YOUTUBE_LITE_FRAGMENT_LIKE, YOUTUBE_LITE_ROUTE_WATCH, true,
     browser_engine_youtube_like_command},
    {YOUTUBE_LITE_FRAGMENT_UNLIKE, YOUTUBE_LITE_ROUTE_WATCH, true,
     browser_engine_youtube_unlike_command},
    {YOUTUBE_LITE_FRAGMENT_REFRESH, YOUTUBE_LITE_ROUTE_HOME, false,
     browser_engine_youtube_refresh_command},
};

/* Runs the provider command an activated same-document link names. Returns
   whether the provider handled the activation; then *finished is the
   facade's input result. */
static bool browser_engine_youtube_activate(BrowserEngine *engine,
                                            ControllerAction *action,
                                            bool activated, bool *finished)
{
    if (!activated || action->type != CONTROLLER_ACTION_NAVIGATE) return false;
    const char *fragment = strchr(action->url, '#');
    if (fragment == NULL) return false;
    const BrowserEngineYoutubeCommand *command = NULL;
    for (size_t i = 0; i < sizeof(browser_engine_youtube_commands)
                               / sizeof(browser_engine_youtube_commands[0]); i++) {
        if (strcmp(fragment, browser_engine_youtube_commands[i].fragment) == 0) {
            command = &browser_engine_youtube_commands[i];
            break;
        }
    }
    if (command == NULL
        || (command->route != YOUTUBE_LITE_ROUTE_NONE
            && youtube_lite_route(engine->navigation.page.document_url) != command->route)
        || (command->native_controls
            && (engine->navigation.page.runtime != NULL
                || engine->youtube.controls_page != engine->navigation.page.instance_id))
        || !navigation_url_is_same_document(&engine->navigation, action->url)
        || !command->run(engine, action)) return false;
    *finished = browser_engine_finish_input(engine, true);
    return true;
}

/* Header and feed publications share one transactional receiver. A header
   update retains the existing main body, entered search, scroll and focus. */
static bool browser_engine_publish_youtube_home(BrowserEngine *engine,
    YoutubeLiteDocument *document, bool preserve_focus)
{
    size_t search_length = 0;
    lxb_dom_node_t *search_node = NULL;
    for (size_t i = 0; i < engine->navigation.page.layout.control_count; i++) {
        lxb_dom_node_t *node = engine->navigation.page.layout.controls[i].node;
        size_t length = 0;
        const char *id = document_attribute(node, "id", &length);
        if (id != NULL && length == 9u && memcmp(id, "yt-search", 9u) == 0) {
            search_node = node; break;
        }
    }
    const char *search = search_node == NULL ? NULL : document_control_value(search_node, &search_length);
    if (search == NULL && search_node != NULL) search = document_attribute(search_node, "value", &search_length);
    if (!youtube_lite_home_set_search_value(document, search == NULL ? "" : search, search_length)) return false;
    int focus_kind = CONTROLLER_FOCUS_NONE;
    size_t focus_ordinal = 0;
    uint64_t focus_identity = 0;
    bool focus_has_id = false;
    if (preserve_focus) {
        focus_kind = engine->controller.focus_kind;
        focus_ordinal = browser_engine_focus_ordinal(engine);
        focus_identity = browser_engine_focus_identity(&engine->navigation,
            focus_kind, engine->controller.focus_index);
        size_t id_length = 0;
        focus_has_id = document_attribute(controller_focused_node(&engine->controller),
            "id", &id_length) != NULL && id_length != 0;
    }
    const NavigationEntry *entry = navigation_current(&engine->navigation);
    int scroll = preserve_focus && entry != NULL ? entry->scroll_y : 0;
    DocumentBacking previous = engine->backing;
    char url[NAVIGATION_URL_LIMIT];
    snprintf(url, sizeof(url), "%s", engine->navigation.page.document_url);
    engine->youtube.topics_publishing = true;
    bool hooked = navigation_set_candidate_commit_hooks(&engine->navigation,
        browser_engine_prepare_candidate_shell, browser_engine_abort_candidate_shell,
        browser_engine_commit_candidate_shell, engine);
    bool committed = hooked && navigation_commit_static_html(&engine->navigation,
        engine->navigation.generation, url, document->html, document->html_length,
        engine->config.device.navigation_viewport_width, engine->fonts_ready ? &engine->fonts : NULL,
        NULL, false);
    (void) navigation_set_candidate_commit_hooks(&engine->navigation, NULL, NULL, NULL, NULL);
    engine->youtube.topics_publishing = false;
    if (engine->candidate_shell_prepared || engine->candidate_render.budget != NULL)
        browser_engine_abort_candidate_shell(engine);
    if (!committed) {
        engine->backing = previous;
        clear_error(engine);
        return false;
    }
    browser_engine_bind_youtube_controls(engine);
    (void) browser_engine_bind_current_full_document(engine);
    /* This publication is the same feed operation, not a fresh navigation
       that should cancel its in-flight job or restart discovery. */
    engine->youtube.topics_page = engine->navigation.page.instance_id;
    engine->youtube.browsing_page = engine->navigation.page.instance_id;
    navigation_set_scroll(&engine->navigation, scroll);
    /* Header controls may disappear; never pick an unrelated link by
       position. Surviving recommendation cards need no DOM id: their exact
       destination and occurrence still identify them in the retained body. */
    lxb_dom_node_t *focus = browser_engine_match_history_focus(engine,
        focus_kind, focus_ordinal, focus_identity);
    /* Account becomes a Sign-in link (or the reverse), with the same id. */
    if (focus == NULL && focus_has_id)
        focus = browser_engine_match_history_focus(engine,
            focus_kind == CONTROLLER_FOCUS_LINK ? CONTROLLER_FOCUS_CONTROL : CONTROLLER_FOCUS_LINK,
            focus_ordinal, focus_identity);
    if (focus != NULL && controller_restore_focus_node(&engine->controller, focus))
        (void) browser_engine_finish_input(engine, true);
    return true;
}

static bool browser_engine_refresh_youtube_header(BrowserEngine *engine, bool *visual_changed)
{
    if (!engine->youtube.header_dirty || engine->controller.pointer_down_active
        || engine->youtube.header_attempts >= 2) return false;
    bool signed_in = browser_engine_youtube_login_verified(engine);
    if (engine->youtube.account_header == signed_in) {
        engine->youtube.header_dirty = false; return false;
    }
    engine->youtube.header_attempts++;
    DocumentBodySnapshot body = {0};
    YoutubeLiteDocument document = {0};
    size_t class_length = 0;
    const char *body_class = document_attribute(document_body_node(&engine->navigation.page.document), "class", &class_length);
    bool compact = body_class != NULL && class_length == 15u && memcmp(body_class, "compact-results", 15u) == 0;
    bool published = document_body_snapshot_capture(&engine->navigation.page.document, &body)
        && youtube_lite_home_rebuild_header(&engine->budget, signed_in, compact,
            engine->session.youtube_channel_switching, body.markup, body.length, &document)
        && browser_engine_publish_youtube_home(engine, &document, true);
    youtube_lite_document_destroy(&document);
    document_body_snapshot_destroy(&body);
    if (published) {
        engine->youtube.header_dirty = false;
        if (visual_changed != NULL) *visual_changed = true;
    }
    return true;
}

static bool browser_engine_run_youtube_topics(BrowserEngine *engine,
                                             bool *visual_changed)
{
    if (engine->render.frames_rendered == 0) return false;
    browser_engine_youtube_sync_topics_owner(engine);
    /* The page that asks before Sign out is not a feed. */
    if (youtube_lite_signout_confirmation(engine->navigation.page.document_url))
        return false;
    const char *host = strstr(engine->navigation.page.document_url, "://");
    const char *path = host == NULL ? NULL : strchr(host + 3, '/');
    bool subscriptions = path != NULL && strcspn(path, "?#") == 19u
        && memcmp(path, "/feed/subscriptions", 19u) == 0;
    if (!engine->youtube.topics_attempted
        && engine->youtube.feed_job == NULL && engine->youtube.topics_job == NULL) {
        bool authenticated = youtube_lite_session_signed_in(&engine->session);
        engine->youtube.topics_attempted = true;
        engine->youtube.feed_state = BROWSER_YOUTUBE_FEED_LOADING;
        if (authenticated || browser_engine_youtube_signin_pending(engine)) {
            engine->youtube.feed_build_outcome = 1;
            engine->youtube.feed_publication_outcome = 0;
            engine->youtube.signin_feed = (YoutubeLiteFeedDiagnostics) {0};
            if (browser_engine_youtube_signin_pending(engine)) engine->youtube.signin_state = YOUTUBE_SIGNIN_VERIFYING;
#ifndef __PSP__
            engine->youtube.history_metadata = 0u;
#endif
            engine->youtube.feed_job = youtube_lite_feed_begin(&engine->budget,
                &engine->session, subscriptions, engine->youtube.compact_results,
                engine->config.navigation_timeout_ms);
        } else if (!subscriptions && (engine->youtube.topics || engine->youtube.refresh_confirmed)) {
            char error[128] = {0};
            engine->youtube.topics_job = youtube_lite_load_begin_configured(
                &engine->budget, &engine->session,
                "https://www.youtube.com/?tilefinch_topics=1",
                engine->youtube.compact_results, YOUTUBE_LITE_MAXIMUM_SOURCE_BYTES,
                engine->config.navigation_timeout_ms, error, sizeof(error));
        }
        if (engine->youtube.feed_job == NULL && engine->youtube.topics_job == NULL)
            engine->youtube.feed_state = subscriptions && !authenticated
                ? BROWSER_YOUTUBE_FEED_SIGN_IN_REQUIRED : authenticated
                || engine->youtube.topics || engine->youtube.refresh_confirmed
                ? BROWSER_YOUTUBE_FEED_FAILED : BROWSER_YOUTUBE_FEED_IDLE;
        if ((authenticated || browser_engine_youtube_signin_pending(engine)) && engine->youtube.feed_job == NULL) {
            engine->youtube.signin_feed.failure = YOUTUBE_FEED_FAILURE_ADMISSION;
            engine->youtube.feed_build_outcome = 3;
        }
        if (browser_engine_youtube_signin_pending(engine) && engine->youtube.feed_job == NULL) {
            engine->youtube.signin_state = YOUTUBE_SIGNIN_FAILED;
            engine->youtube.login_events |= BROWSER_YOUTUBE_LOGIN_FAILED;
        }
    }
    FetchPumpQuota quota = {
        .maximum_body_callbacks = 1, .maximum_body_bytes = 16u * KIB,
        .maximum_time_us = engine->config.idle_work_budget_us
    };
    bool working = engine->youtube.feed_job != NULL || engine->youtube.topics_job != NULL;
    if (working) {
        YoutubeLiteLoadStatus status = engine->youtube.feed_job != NULL
            ? youtube_lite_feed_pump(engine->youtube.feed_job, &quota)
            : youtube_lite_load_pump(engine->youtube.topics_job, &quota);
        uint64_t authenticated_identity = youtube_lite_feed_authenticated_identity(engine->youtube.feed_job);
        uint64_t rejected_identity = youtube_lite_feed_rejected_identity(engine->youtube.feed_job);
        if (rejected_identity != 0 && engine->youtube.login_verified == rejected_identity) {
            engine->youtube.login_verified = 0;
            engine->youtube.signin_state = YOUTUBE_SIGNIN_FAILED;
            engine->youtube.login_events |= BROWSER_YOUTUBE_LOGIN_FAILED;
            engine->youtube.header_dirty = true;
            engine->youtube.header_attempts = 0;
        }
        /* The provider says this jar's account is signed out. A login saved
           for it holds the same dead cookies (a restored one is never
           verified first), so report a sign-out and the frontend removes
           it, once per identity. A sign-in attempt reports its own failure. */
        if (rejected_identity != 0
            && rejected_identity != engine->youtube.login_rejected
            && rejected_identity == youtube_lite_session_login_identity(&engine->session)
            && !browser_engine_youtube_signin_pending(engine)) {
            engine->youtube.login_rejected = rejected_identity;
            engine->youtube.login_events |= BROWSER_YOUTUBE_LOGIN_SIGNED_OUT
                | BROWSER_YOUTUBE_LOGIN_REJECTED;
        }
        if (authenticated_identity != 0 && authenticated_identity
                == youtube_lite_session_login_identity(&engine->session)) {
            bool completing_attempt = browser_engine_youtube_signin_pending(engine);
            engine->youtube.signin_state = YOUTUBE_SIGNIN_VERIFIED;
            if (completing_attempt || engine->youtube.login_verified != authenticated_identity) {
                engine->youtube.login_verified = authenticated_identity;
                engine->youtube.login_events |= BROWSER_YOUTUBE_LOGIN_VERIFIED;
                engine->youtube.header_dirty = true;
                engine->youtube.header_attempts = 0;
            }
        }
        if (engine->youtube.signin_diagnostics && engine->youtube.feed_job != NULL)
            (void) youtube_lite_feed_diagnostics(engine->youtube.feed_job, &engine->youtube.signin_feed);
        if (status == YOUTUBE_LITE_LOAD_PENDING) {
            (void) browser_engine_refresh_youtube_header(engine, visual_changed);
            if (browser_engine_youtube_status_paint(engine) && visual_changed != NULL)
                *visual_changed = true;
            return true;
        }
        bool received = status == YOUTUBE_LITE_LOAD_SUCCEEDED
            && (engine->youtube.feed_job != NULL
                ? youtube_lite_feed_take_document(engine->youtube.feed_job,
                                                   &engine->youtube.feed_pending)
                : youtube_lite_load_take_document(engine->youtube.topics_job,
                                                   &engine->youtube.feed_pending));
        if (engine->youtube.feed_job != NULL)
            engine->youtube.feed_build_outcome = received ? 2u : 3u;
        /* take_document checked the session. Keep the same binding while
           the reader browses existing results before accepting a refresh. */
        if (received && authenticated_identity)
            engine->youtube.feed_owner = youtube_lite_owner(&engine->session);
#ifndef __PSP__
        engine->youtube.history_metadata = youtube_lite_feed_history_metadata(engine->youtube.feed_job);
#endif
        youtube_lite_feed_destroy(engine->youtube.feed_job);
        engine->youtube.feed_job = NULL;
        youtube_lite_load_destroy(engine->youtube.topics_job);
        engine->youtube.topics_job = NULL;
        engine->youtube.feed_state = received ? BROWSER_YOUTUBE_FEED_READY
                                              : BROWSER_YOUTUBE_FEED_FAILED;
        if (!received && browser_engine_youtube_signin_pending(engine)) {
            engine->youtube.signin_state = YOUTUBE_SIGNIN_FAILED;
            engine->youtube.login_events |= BROWSER_YOUTUBE_LOGIN_FAILED;
        }
    }
    const NavigationEntry *current = navigation_current(&engine->navigation);
    if (engine->youtube.feed_owner.login != 0
        && !youtube_lite_owner_current(&engine->session, &engine->youtube.feed_owner)) {
        youtube_lite_document_destroy(&engine->youtube.feed_pending);
        engine->youtube.feed_owner = (YoutubeLiteOwner) {0};
        engine->youtube.refresh_confirmed = false;
        engine->youtube.feed_state = BROWSER_YOUTUBE_FEED_FAILED;
        engine->youtube.feed_publication_outcome = 3;
        engine->youtube.signin_feed.failure = YOUTUBE_FEED_FAILURE_SESSION_CHANGED;
    }
    if (current != NULL && current->scroll_y > 0)
        browser_engine_youtube_browsing(engine, false);
    if (engine->youtube.feed_pending.html != NULL)
        engine->youtube.feed_publication_outcome = engine->youtube.browsing ? 4u : 1u;
    if (engine->youtube.feed_pending.html != NULL
        && !engine->controller.pointer_down_active
        && (!engine->youtube.browsing || engine->youtube.refresh_confirmed)) {
        YoutubeLiteDocument *document = &engine->youtube.feed_pending;
        bool committed = browser_engine_publish_youtube_home(engine, document, false);
        engine->youtube.feed_publication_outcome = committed ? 2u : 3u;
        engine->youtube.feed_state = committed ? BROWSER_YOUTUBE_FEED_CURRENT : BROWSER_YOUTUBE_FEED_FAILED;
        if (committed && visual_changed != NULL) *visual_changed = true;
        youtube_lite_document_destroy(document);
        engine->youtube.feed_owner = (YoutubeLiteOwner) {0};
        engine->youtube.refresh_confirmed = false;
    }
    if (browser_engine_youtube_status_paint(engine) && visual_changed != NULL)
        *visual_changed = true;
    return browser_engine_refresh_youtube_header(engine, visual_changed) || working;
}

static bool browser_engine_run_youtube_account(BrowserEngine *engine, bool *visual_changed)
{
    if (engine->youtube.account_page != engine->navigation.page.instance_id) {
        youtube_lite_feed_destroy(engine->youtube.account_job);
        engine->youtube.account_job = NULL;
        engine->youtube.account_page = engine->navigation.page.instance_id;
        engine->youtube.account_state = BROWSER_YOUTUBE_FEED_IDLE;
    }
    bool working = engine->youtube.account_job != NULL;
    if (working) {
        FetchPumpQuota quota = {.maximum_body_callbacks = 1, .maximum_body_bytes = 16u * KIB,
            .maximum_time_us = engine->config.idle_work_budget_us};
        YoutubeLiteLoadStatus status = youtube_lite_feed_pump(engine->youtube.account_job, &quota);
#ifndef __PSP__
        (void) youtube_lite_account_diagnostics(engine->youtube.account_job,
            &engine->youtube.account_diagnostics);
#endif
        if (status != YOUTUBE_LITE_LOAD_PENDING) {
            engine->youtube.account_state = status == YOUTUBE_LITE_LOAD_SUCCEEDED
                ? BROWSER_YOUTUBE_FEED_CURRENT : BROWSER_YOUTUBE_FEED_FAILED;
            youtube_lite_feed_destroy(engine->youtube.account_job);
            engine->youtube.account_job = NULL;
        }
    }
    if (engine->youtube.account_painted_state != engine->youtube.account_state
        || engine->youtube.account_layout_generation != engine->navigation.incremental_relayouts
        || engine->youtube.account_shell != engine->render_shell_serial) {
        static const char *const done[] = {"", "Added to playlist.", "Removed from playlist.", "Subscribed.", "Unsubscribed."};
        const char *label = engine->youtube.account_state == BROWSER_YOUTUBE_FEED_LOADING ? "Updating..."
            : engine->youtube.account_state == BROWSER_YOUTUBE_FEED_CURRENT ? done[engine->youtube.account_action]
            : engine->youtube.account_state == BROWSER_YOUTUBE_FEED_FAILED ? "Not confirmed. Select again to retry."
            : engine->youtube.account_state == BROWSER_YOUTUBE_FEED_SIGN_IN_REQUIRED ? "Sign in to use this action."
            : "";
        if (browser_engine_youtube_notice_paint(engine, "yt-library-status", tilefinch_ui_text(label))
            && visual_changed != NULL) *visual_changed = true;
        engine->youtube.account_painted_state = engine->youtube.account_state;
        engine->youtube.account_layout_generation = engine->navigation.incremental_relayouts;
        engine->youtube.account_shell = engine->render_shell_serial;
    }
    return working;
}

static bool browser_engine_run_youtube_like(BrowserEngine *engine, bool *visual_changed)
{
    browser_engine_youtube_sync_like_owner(engine);
    bool working = engine->youtube.like_job != NULL;
    if (working) {
        FetchPumpQuota quota = {.maximum_body_callbacks = 1, .maximum_body_bytes = 16u * KIB,
            .maximum_time_us = engine->config.idle_work_budget_us};
        YoutubeLiteLoadStatus status = youtube_lite_feed_pump(engine->youtube.like_job, &quota);
        if (status != YOUTUBE_LITE_LOAD_PENDING) {
#ifndef __PSP__
            (void) youtube_lite_rating_diagnostics(engine->youtube.like_job,
                &engine->youtube.rating_diagnostics);
#endif
            engine->youtube.like_state = status == YOUTUBE_LITE_LOAD_SUCCEEDED
                ? BROWSER_YOUTUBE_FEED_CURRENT : BROWSER_YOUTUBE_FEED_FAILED;
            engine->youtube.like_owner = status == YOUTUBE_LITE_LOAD_SUCCEEDED
                ? youtube_lite_owner(&engine->session) : (YoutubeLiteOwner) {0};
            youtube_lite_feed_destroy(engine->youtube.like_job);
            engine->youtube.like_job = NULL;
        }
    }
    if (engine->youtube.like_painted_state != engine->youtube.like_state
        || engine->youtube.like_layout_generation != engine->navigation.incremental_relayouts
        || engine->youtube.like_shell != engine->render_shell_serial) {
        static const char *const labels[] = {"", "Saving like...",
            "", "Video liked.", "Like failed - select Like to retry.", "Sign in to like this video."};
        static const char *const unlike_labels[] = {"", "Removing like...",
            "", "Like removed.", "Unlike failed - select Unlike to retry.", "Sign in to unlike this video."};
        if (browser_engine_youtube_notice_paint(engine, "yt-like-status",
                tilefinch_ui_text((engine->youtube.like_selected ? labels : unlike_labels)[engine->youtube.like_state]))
            && visual_changed != NULL) *visual_changed = true;
        engine->youtube.like_painted_state = engine->youtube.like_state;
        engine->youtube.like_layout_generation = engine->navigation.incremental_relayouts;
        engine->youtube.like_shell = engine->render_shell_serial;
    }
    return working;
}

/* Idle work the facade's step table runs first (browser_engine_idle_steps).
   Sign-in recovery never starts a navigation itself: it hands the facade a
   navigation intent and is told whether the facade started it. */
typedef struct {
    const char *url;
    bool record_history;
    bool signin_recovery;
} BrowserEngineNavigationIntent;

typedef enum {
    /* No recovery is due; the idle turn continues. */
    BROWSER_YOUTUBE_RECOVERY_NONE,
    /* Recovery was due but declined; the idle turn ends without work. */
    BROWSER_YOUTUBE_RECOVERY_DECLINED,
    /* Start the intent, then report with ..._recovery_started. */
    BROWSER_YOUTUBE_RECOVERY_NAVIGATE
} BrowserYoutubeRecovery;

static BrowserYoutubeRecovery browser_engine_youtube_idle_recovery(
    BrowserEngine *engine, BrowserEngineNavigationIntent *intent)
{
    if (!(browser_engine_youtube_signin_pending(engine)
        && !browser_engine_navigation_pending(engine) && engine->navigation.page.loaded
        && browser_engine_youtube_auth_origin(engine->navigation.page.document_url)
        && engine->navigation.scripts_enabled && engine->navigation.document_scripts_enabled
        && engine->navigation.page.runtime == NULL
        && engine->navigation.page.script_degradation_observed))
        return BROWSER_YOUTUBE_RECOVERY_NONE;
    if (engine->youtube.signin_retries != 0) {
        engine->youtube.signin_state = YOUTUBE_SIGNIN_FAILED;
        engine->youtube.login_events |= BROWSER_YOUTUBE_LOGIN_FAILED;
        return BROWSER_YOUTUBE_RECOVERY_DECLINED;
    }
    /* Never discard an identifier/password the user has already entered. */
    if (browser_engine_youtube_signin_text_present(engine)) {
        engine->youtube.signin_state = YOUTUBE_SIGNIN_MANUAL;
        engine->youtube.login_events |= BROWSER_YOUTUBE_LOGIN_FAILED;
        return BROWSER_YOUTUBE_RECOVERY_DECLINED;
    }
    /* Retry the stable GET entry once after the predecessor is gone.
       Never replay a password POST, single-use URL, or saved input. */
    engine->youtube.signin_retries++;
    engine->youtube.login_events |= BROWSER_YOUTUBE_LOGIN_RECOVERING;
    engine->youtube.signin_state = YOUTUBE_SIGNIN_RECOVERING;
#ifndef __PSP__
    bool refused = tilefinch_test_faults()->refuse_youtube_signin_recovery;
    tilefinch_test_faults()->refuse_youtube_signin_recovery = false;
    if (refused) {
        engine->youtube.signin_state = YOUTUBE_SIGNIN_FAILED;
        engine->youtube.login_events |= BROWSER_YOUTUBE_LOGIN_FAILED;
        return BROWSER_YOUTUBE_RECOVERY_DECLINED;
    }
#endif
    *intent = (BrowserEngineNavigationIntent) {
        .url = youtube_signin_entry,
        .record_history = false,
        .signin_recovery = true
    };
    return BROWSER_YOUTUBE_RECOVERY_NAVIGATE;
}

static void browser_engine_youtube_recovery_started(BrowserEngine *engine,
                                                    bool started)
{
    if (!started) {
        engine->youtube.signin_state = YOUTUBE_SIGNIN_FAILED;
        engine->youtube.login_events |= BROWSER_YOUTUBE_LOGIN_FAILED;
    }
}

/* Discovery is optional: a slow response must not monopolize idle turns
   ahead of fonts, images or tile preparation. Keep pumping it once per
   turn, while still allowing the other bounded continuations to run. */
static bool browser_engine_youtube_idle_pumps(BrowserEngine *engine,
                                              bool *visual_changed)
{
    if (browser_engine_navigation_pending(engine) || !engine->navigation.page.loaded)
        return false;
    YoutubeLiteRoute route = youtube_lite_route(engine->navigation.page.document_url);
    if (route == YOUTUBE_LITE_ROUTE_NONE) return false;
    uint64_t generation = engine->navigation.generation;
    bool working = route == YOUTUBE_LITE_ROUTE_HOME
        ? browser_engine_run_youtube_topics(engine, visual_changed)
        : route == YOUTUBE_LITE_ROUTE_WATCH && browser_engine_run_youtube_like(engine, visual_changed);
    if (generation == engine->navigation.generation && !browser_engine_navigation_pending(engine))
        working |= browser_engine_run_youtube_account(engine, visual_changed);
    return working;
}

/* Facade hooks: the only provider touches in the generic navigation, commit,
   finish and cancel paths of browser_engine.c. */
static void browser_engine_youtube_on_navigation_begin(
    BrowserEngine *engine, const char *url, bool signin_recovery)
{
    /* Internal recovery preserves its one-retry budget. Explicit Continue or
       Sign in always starts a fresh attempt, even after a recovery page. */
    if (!signin_recovery) browser_engine_note_youtube_signin_navigation(engine, url);
}

/* The sign-in handoff commits as the YouTube home page it lands on. */
static const char *browser_engine_youtube_commit_url(const char *url)
{
    static const char youtube_home[] = "https://www.youtube.com/";
    return youtube_lite_signin_handoff_url(url) ? youtube_home : url;
}

static void browser_engine_youtube_on_commit(BrowserEngine *engine,
                                             bool committed)
{
    if (committed) browser_engine_bind_youtube_controls(engine);
}

/* Where a finished top-level navigation left the page: the sign-in trail's
   last POST, and Google refusing the browser on accounts.google.com. Its
   rejection page commits like any page; the frontend adds its own notice
   (BROWSER_YOUTUBE_LOGIN_REFUSED) and the attempt is over, with nothing
   retried. An interstitial or HTTP 429 is only counted: Google's page says
   what to do. */
static void browser_engine_youtube_note_landing(
    BrowserEngine *engine, BrowserNavigationJobStatus outcome,
    const FetchChainFacts *handoff_chain, long handoff_http_status)
{
    BrowserSigninTrail *trail = &engine->youtube.signin_trail;
    if (trail->post_pending) {
        trail->post_pending = false;
        trail->post_outcome = (unsigned) outcome;
        /* After a hand-over to a site adapter the session's chain is the
           adapter's load's (or nothing): the chain the POST followed is the
           one the dropped load kept (browser_engine_handoff_chain). */
        trail->post_http_status = handoff_chain != NULL
            ? handoff_http_status : engine->navigation.last_http_status;
        trail->post_landing = browser_engine_youtube_signin_page_class(
            engine->navigation.page.document_url);
        trail->post_chain = handoff_chain != NULL
            ? *handoff_chain : engine->navigation.last_chain;
        trail->post_failed_host = browser_engine_youtube_host_class(
            trail->post_chain.failed_host);
        trail->post_chain.failed_host[0] = '\0';
    }
    bool accounts_request = engine->youtube.accounts_request;
    engine->youtube.accounts_request = false;
    if (outcome != BROWSER_NAVIGATION_JOB_SUCCEEDED) return;
    unsigned reason = 0u;
    SiteIdentityAccountsRefusal refusal = site_identity_accounts_refusal(
        accounts_request, engine->navigation.page.document_url,
        engine->navigation.last_http_status, &reason);
    if (refusal == SITE_IDENTITY_ACCOUNTS_ACCEPTED) return;
    if (engine->youtube.signin_diagnostics) {
        trail->refusals++;
        trail->refusal_class = (unsigned) refusal;
        trail->refusal_reason = reason;
    }
    if (refusal != SITE_IDENTITY_ACCOUNTS_REJECTED) return;
    engine->youtube.login_events |= BROWSER_YOUTUBE_LOGIN_REFUSED;
    if (browser_engine_youtube_signin_pending(engine))
        engine->youtube.signin_state = YOUTUBE_SIGNIN_FAILED;
}

static void browser_engine_youtube_on_finish(
    BrowserEngine *engine, BrowserNavigationJobStatus outcome,
    const SiteAdapterLoadMetrics *adapter)
{
    if (adapter != NULL && engine->youtube.signin_diagnostics
        && adapter->handoff_http_status != 0) {
        engine->youtube.handoff_http_status = adapter->handoff_http_status;
        engine->youtube.handoff_service_origin = adapter->handoff_service_origin;
    }
    const BrowserEngineNavigationWork *work = &engine->navigation_work;
    browser_engine_youtube_note_landing(
        engine, outcome,
        work->handoff_chain_kept ? &work->handoff_chain : NULL,
        work->handoff_http_status);
    if (!browser_engine_youtube_signin_pending(engine)) return;
    if (outcome == BROWSER_NAVIGATION_JOB_CANCELLED) {
        engine->youtube.signin_state = YOUTUBE_SIGNIN_CANCELLED;
    } else if (outcome == BROWSER_NAVIGATION_JOB_FAILED) {
        engine->youtube.signin_state = YOUTUBE_SIGNIN_FAILED;
        engine->youtube.login_events |= BROWSER_YOUTUBE_LOGIN_FAILED;
    }
}

/* Stops the provider's network jobs and returns how many were running. */
static size_t browser_engine_youtube_cancel(BrowserEngine *engine)
{
    size_t cancelled = (engine->youtube.topics_job != NULL ? 1u : 0u)
        + (engine->youtube.feed_job != NULL ? 1u : 0u)
        + (engine->youtube.like_job != NULL ? 1u : 0u)
        + (engine->youtube.account_job != NULL ? 1u : 0u);
    browser_engine_clear_youtube_work(engine);
    return cancelled;
}

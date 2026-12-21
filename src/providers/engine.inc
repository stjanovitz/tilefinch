/* Native adapter work belongs to the application, never the core. */
static void provider_clear_work(BrowserEngine *engine)
{
#ifndef __PSP__
    provider_state(engine)->history_metadata = 0u;
#endif
    youtube_lite_load_destroy(provider_state(engine)->topics_job);
    provider_state(engine)->topics_job = NULL;
    youtube_lite_feed_destroy(provider_state(engine)->feed_job);
    provider_state(engine)->feed_job = NULL;
    youtube_lite_feed_destroy(provider_state(engine)->like_job);
    provider_state(engine)->like_job = NULL;
    youtube_lite_feed_destroy(provider_state(engine)->account_job);
    provider_state(engine)->account_job = NULL;
    if (provider_state(engine)->account_state == BROWSER_YOUTUBE_FEED_LOADING)
        provider_state(engine)->account_state = BROWSER_YOUTUBE_FEED_FAILED;
    if (provider_state(engine)->like_state == BROWSER_YOUTUBE_FEED_LOADING)
        provider_state(engine)->like_state = BROWSER_YOUTUBE_FEED_FAILED;
    youtube_lite_document_destroy(&provider_state(engine)->feed_pending);
    provider_state(engine)->feed_owner = (YoutubeLiteOwner) {0};
    if (provider_state(engine)->feed_state == BROWSER_YOUTUBE_FEED_LOADING
        || provider_state(engine)->feed_state == BROWSER_YOUTUBE_FEED_READY)
        provider_state(engine)->feed_state = BROWSER_YOUTUBE_FEED_FAILED;
}

void provider_browsing(BrowserEngine *engine, bool user_input)
{
    if (youtube_lite_route(site_host_page(engine)->page.document_url) != YOUTUBE_LITE_ROUTE_HOME)
        return;
    provider_state(engine)->browsing_page = site_host_page(engine)->page.instance_id;
    provider_state(engine)->browsing = true;
    /* A later interaction supersedes confirmation; an already-scrolled
       viewport observed by the idle pump does not. */
    if (user_input) provider_state(engine)->refresh_confirmed = false;
}

bool provider_result_focused(BrowserEngine *engine)
{
    if (youtube_lite_route(site_host_page(engine)->page.document_url) != YOUTUBE_LITE_ROUTE_HOME)
        return false;
    /* Header and refresh order may change; a numeric link index cannot
       distinguish browsing a result from focusing a header action. */
    lxb_dom_node_t *node = controller_focused_node(site_host_controls(engine));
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
    return engine == NULL ? BROWSER_YOUTUBE_FEED_IDLE : provider_state(engine)->feed_state;
}

BrowserYoutubeFeedState browser_engine_youtube_like_state(const BrowserEngine *engine)
{
    return engine == NULL ? BROWSER_YOUTUBE_FEED_IDLE : provider_state(engine)->like_state;
}

bool browser_engine_youtube_like_selected(const BrowserEngine *engine)
{
    return engine != NULL && provider_state(engine)->like_selected;
}

BrowserYoutubeFeedState browser_engine_youtube_account_state(const BrowserEngine *engine)
{
    return engine == NULL ? BROWSER_YOUTUBE_FEED_IDLE : provider_state(engine)->account_state;
}

#ifndef __PSP__
unsigned browser_engine_youtube_history_metadata(const BrowserEngine *engine)
{
    return engine == NULL ? 0u : provider_state(engine)->history_metadata;
}

bool browser_engine_youtube_rating_diagnostics(const BrowserEngine *engine,
    YoutubeLiteRatingDiagnostics *result)
{
    if (engine == NULL || result == NULL) return false;
    *result = provider_state(engine)->rating_diagnostics;
    return true;
}

bool browser_engine_youtube_account_diagnostics(const BrowserEngine *engine,
    YoutubeLiteAccountDiagnostics *result)
{
    if (engine == NULL || result == NULL) return false;
    *result = provider_state(engine)->account_diagnostics;
    return true;
}
#endif

bool provider_paint_focus(BrowserEngine *engine, int x, int y, int width,
                          int height, int stroke, int offset)
{
    const SiteProviderState *state = provider_state(engine);
    if (!state || !state->controls_page
        || state->controls_page != site_host_page(engine)->page.instance_id)
        return false;
    /* Focus changes must not invalidate the result layout or its thumbnails.
       Keep the authored outline as the fallback, including on other pages. */
    const ViewportContext *viewport = &site_host_page(engine)->viewport;
    int outset = stroke + offset;
    int radius = height > viewport_css_to_device(viewport, 48) ? 7 : 15;
    DrawCommand box = {
        .type = DRAW_STROKE_RECT, .color = 0xffffff, .opacity_scale = 256,
        .x = x - outset, .y = y - outset, .scale = stroke,
        .width = width + 2 * outset, .height = height + 2 * outset,
        .radius = viewport_css_to_device(viewport, radius) + outset
    };
    TileCache *cache = browser_engine_render_shell(engine);
    tile_cache_paint_box(cache, &box);
    if (radius == 7) {
        size_t n = 0;
        const char *name = document_attribute(
            controller_focused_node(site_host_controls(engine)), "class", &n);
        if (name && n == 4 && memcmp(name, "card", 4) == 0) {
            box.type = DRAW_FILL_RECT;
            box.opacity_scale = 20;
            tile_cache_paint_box(cache, &box);
        }
    }
    return true;
}

/* Bind account mutations only to a control we committed from the native
   provider, never to an author-supplied fragment or public DOM marker. */
static void browser_engine_bind_youtube_controls(BrowserEngine *engine)
{
    provider_state(engine)->like_node = NULL;
    provider_state(engine)->unlike_node = NULL;
    provider_state(engine)->signout_node = NULL;
    provider_state(engine)->account_header = false;
    provider_state(engine)->account_node_count = 0;
    provider_state(engine)->controls_page = 0;
    if (youtube_lite_route(site_host_page(engine)->page.document_url) == YOUTUBE_LITE_ROUTE_NONE)
        return;
    provider_state(engine)->controls_page = site_host_page(engine)->page.instance_id;
    /* Bind the committed provider tree, including controls in disclosures.
       Opening them later changes visibility, not provenance. */
    lxb_dom_node_t *root = lxb_dom_interface_node(site_host_page(engine)->page.document.html);
    lxb_dom_node_t *node = root;
    for (unsigned visited = 0u; node != NULL && visited < BROWSER_ENGINE_DOM_WALK_LIMIT;
         visited++, node = browser_engine_history_walk_next(root, node)) {
        if (node->type == LXB_DOM_NODE_TYPE_ELEMENT && node->local_name == LXB_TAG_DETAILS) {
            size_t length = 0;
            const char *id = document_attribute(node, "id", &length);
            if (id != NULL && length == sizeof("yt-account-menu") - 1u
                && memcmp(id, "yt-account-menu", length) == 0)
                provider_state(engine)->account_header = true;
        }
        if (node->type != LXB_DOM_NODE_TYPE_ELEMENT || node->local_name != LXB_TAG_A) continue;
        size_t action_length = 0;
        const char *account_action = document_attribute(node,
            "data-yt-action", &action_length);
        if (account_action != NULL && action_length == 1u
            && account_action[0] >= '1' && account_action[0] <= '4'
            && provider_state(engine)->account_node_count < 16u)
            provider_state(engine)->account_nodes[provider_state(engine)->account_node_count++] = node;
        size_t length = 0;
        const char *id = document_attribute(node, "id", &length);
        if (id != NULL && length == sizeof("yt-like-action") - 1u
            && memcmp(id, "yt-like-action", length) == 0) {
            provider_state(engine)->like_node = node;
        } else if (id != NULL && length == sizeof("yt-unlike-action") - 1u
            && memcmp(id, "yt-unlike-action", length) == 0) {
            provider_state(engine)->unlike_node = node;
        } else if (id != NULL && length == sizeof("yt-signout-action") - 1u
            && memcmp(id, "yt-signout-action", length) == 0) {
            provider_state(engine)->signout_node = node;
        }
    }
}

static bool browser_engine_youtube_notice_paint(BrowserEngine *engine,
                                               const char *name, const char *label)
{
    LayoutDocument *layout = &site_host_page(engine)->page.layout;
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
        if (changed) tile_cache_invalidate_rect(browser_engine_render_shell(engine),
            box->x, box->y, box->x + box->width, box->y + box->height);
        return changed;
    }
    return false;
}

static bool browser_engine_youtube_status_paint(BrowserEngine *engine)
{
    if (!browser_engine_render_shell(engine) || youtube_lite_route(site_host_page(engine)->page.document_url)
            != YOUTUBE_LITE_ROUTE_HOME) return false;
    if (provider_state(engine)->status_painted_state == provider_state(engine)->feed_state
        && provider_state(engine)->status_layout_generation == site_host_page(engine)->incremental_relayouts
        && provider_state(engine)->status_shell == browser_engine_render_shell_serial(engine)) return false;
    static const char *const labels[] = {
        "Search above or select Refresh.", "Reloading suggestions...",
        "New suggestions ready - select Refresh.", "",
        "Suggestions unavailable - try Refresh.", "Sign in to view your subscriptions."
    };
    const char *label = labels[provider_state(engine)->feed_state];
    bool changed = browser_engine_youtube_notice_paint(engine, "yt-feed-status",
        *label ? tilefinch_ui_text(label) : "");
    provider_state(engine)->status_painted_state = provider_state(engine)->feed_state;
    provider_state(engine)->status_layout_generation = site_host_page(engine)->incremental_relayouts;
    provider_state(engine)->status_shell = browser_engine_render_shell_serial(engine);
    return changed;
}

bool browser_engine_set_youtube_compact_results(
    BrowserEngine *engine, bool compact)
{
    if (engine == NULL || !site_host_active(engine)) {
        return false;
    }
    provider_state(engine)->compact_results = compact;
    site_host_clear_error(engine);
    return true;
}

bool browser_engine_youtube_compact_results(const BrowserEngine *engine)
{
    return engine == NULL || provider_state(engine)->compact_results;
}

bool browser_engine_set_youtube_channel_banners(
    BrowserEngine *engine, bool shown)
{
    if (engine == NULL || !site_host_active(engine)) return false;
    provider_state(engine)->channel_banners = shown;
    site_host_clear_error(engine);
    return true;
}

bool browser_engine_youtube_channel_banners(const BrowserEngine *engine)
{
    return engine == NULL || provider_state(engine)->channel_banners;
}

bool browser_engine_youtube_channel_switching(const BrowserEngine *engine)
{
    return engine != NULL && site_host_session(engine)->provider_channel_switching;
}

bool browser_engine_set_youtube_channel_switching(BrowserEngine *engine, bool enabled)
{
    if (engine == NULL || !site_host_active(engine)) return false;
    if (site_host_session(engine)->provider_channel_switching != enabled) {
        youtube_lite_set_channel_switching(site_host_session(engine), enabled);
        if (browser_engine_navigation_pending(engine)
            && youtube_lite_route(browser_engine_pending_navigation_url(engine)) != YOUTUBE_LITE_ROUTE_NONE)
            browser_engine_cancel_navigation(engine, "YouTube channel switching setting changed");
        provider_clear_work(engine);
        provider_state(engine)->like_state = BROWSER_YOUTUBE_FEED_IDLE;
        provider_state(engine)->like_owner = (YoutubeLiteOwner) {0};
        provider_state(engine)->account_state = BROWSER_YOUTUBE_FEED_IDLE;
    }
    site_host_clear_error(engine);
    return true;
}

bool browser_engine_youtube_topics(const BrowserEngine *engine)
{
    return engine == NULL || provider_state(engine)->topics;
}

static bool browser_engine_youtube_signin_pending(const BrowserEngine *engine)
{
    return provider_state(engine)->signin_state >= YOUTUBE_SIGNIN_ACCOUNT
        && provider_state(engine)->signin_state <= YOUTUBE_SIGNIN_VERIFYING;
}

bool browser_engine_set_youtube_topics(BrowserEngine *engine, bool enabled)
{
    if (engine == NULL || !site_host_active(engine)) return false;
    if (provider_state(engine)->topics == enabled) return true;
    provider_state(engine)->topics = enabled;

    /* This preference controls anonymous topics, not personalized work. */
    if (provider_state(engine)->feed_job != NULL || provider_state(engine)->feed_owner.login != 0
        || browser_engine_youtube_signin_pending(engine)
        || youtube_lite_session_signed_in(site_host_session(engine))) return true;
    if (enabled) {
        if (provider_state(engine)->topics_job == NULL && provider_state(engine)->feed_pending.html == NULL)
            provider_state(engine)->topics_attempted = false;
    } else if (provider_state(engine)->topics_job != NULL || provider_state(engine)->feed_pending.html != NULL) {
        youtube_lite_load_destroy(provider_state(engine)->topics_job);
        provider_state(engine)->topics_job = NULL;
        youtube_lite_document_destroy(&provider_state(engine)->feed_pending);
        provider_state(engine)->feed_state = BROWSER_YOUTUBE_FEED_IDLE;
    }
    return true;
}

unsigned browser_engine_take_youtube_login_events(BrowserEngine *engine)
{
    if (engine == NULL) return 0;
    unsigned events = provider_state(engine)->login_events;
    provider_state(engine)->login_events = 0;
    return events;
}

bool browser_engine_youtube_login_verified(const BrowserEngine *engine)
{
    if (engine == NULL || provider_state(engine)->login_verified == 0) return false;
    return provider_state(engine)->login_verified == youtube_lite_session_login_identity(
        site_host_session(engine));
}

uint64_t browser_engine_youtube_login_identity(const BrowserEngine *engine)
{
    return browser_engine_youtube_login_verified(engine) ? provider_state(engine)->login_verified : 0;
}

void browser_engine_set_youtube_signin_diagnostics(BrowserEngine *engine, bool enabled)
{
    if (engine == NULL) return;
    provider_state(engine)->signin_diagnostics = enabled;
    memset(&provider_state(engine)->signin_trail, 0, sizeof(provider_state(engine)->signin_trail));
    provider_state(engine)->signin_feed = (YoutubeLiteFeedDiagnostics) {0};
    provider_state(engine)->handoff_http_status = 0;
    provider_state(engine)->handoff_service_origin = false;
    provider_state(engine)->feed_build_outcome = provider_state(engine)->feed_publication_outcome = 0;
    site_host_session(engine)->cookie_diagnostics = (BrowserCookieDiagnostics) {.enabled = enabled};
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

void provider_note_request(
    BrowserEngine *engine, const char *url, const char *method,
    const char *body, size_t body_length)
{
    provider_state(engine)->accounts_request = site_identity_accounts_request(
        url, site_host_page(engine)->page.loaded
                 ? site_host_page(engine)->page.document_url : NULL);
    if (!provider_state(engine)->signin_diagnostics) return;
    unsigned target = browser_engine_youtube_signin_page_class(url);
    if (target == 0u) return;
    provider_state(engine)->signin_trail.auth_navigations++;
    if (strcasecmp(method, "POST") != 0) return;
    provider_state(engine)->signin_trail.form_posts++;
    provider_state(engine)->signin_trail.post_target = target;
    provider_state(engine)->signin_trail.post_landing = 0u;
    provider_state(engine)->signin_trail.post_outcome = 0u;
    provider_state(engine)->signin_trail.post_http_status = 0;
    memset(&provider_state(engine)->signin_trail.post_chain, 0,
           sizeof(provider_state(engine)->signin_trail.post_chain));
    provider_state(engine)->signin_trail.post_failed_host = 0u;
    provider_state(engine)->signin_trail.post_pending = true;
    provider_state(engine)->signin_trail.token_kind = browser_engine_youtube_token_kind(
        body, body_length, &provider_state(engine)->signin_trail.token_length);
}

void provider_note_activation(
    BrowserEngine *engine, const ControllerAction *action)
{
    if (!provider_state(engine)->signin_diagnostics
        || browser_engine_youtube_signin_page_class(
               site_host_page(engine)->page.document_url) == 0u) return;
    provider_state(engine)->signin_trail.activations++;
    if (site_host_page(engine)->page.runtime == NULL)
        provider_state(engine)->signin_trail.activations_without_scripts++;
    if (action->type == CONTROLLER_ACTION_FORM_SUBMIT)
        provider_state(engine)->signin_trail.form_submits++;
    if (action->form_not_sent) provider_state(engine)->signin_trail.forms_not_sent++;
}

void provider_note_text_edit(BrowserEngine *engine)
{
    if (provider_state(engine)->signin_diagnostics
        && browser_engine_youtube_signin_page_class(
               site_host_page(engine)->page.document_url) != 0u)
        provider_state(engine)->signin_trail.text_edits++;
}

void provider_search_edited(BrowserEngine *engine)
{
    if (!provider_state(engine)->refresh_confirmed || !site_host_page(engine)->page.loaded
        || site_host_page(engine)->page.runtime != NULL
        || youtube_lite_route(site_host_page(engine)->page.document_url) != YOUTUBE_LITE_ROUTE_HOME)
        return;
    size_t length = 0;
    const char *id = document_attribute(controller_focused_node(site_host_controls(engine)), "id", &length);
    if (id == NULL || length != sizeof("yt-search") - 1u
        || memcmp(id, "yt-search", length) != 0) return;
    /* A refresh confirmed before this edit does not own the live field.
       Hold recommendations until the user explicitly chooses Refresh again. */
    provider_browsing(engine, true);
}

/* Lengths only; no field contents enter diagnostics. */
static bool browser_engine_youtube_signin_text_present(const BrowserEngine *engine)
{
    for (size_t i = 0; i < site_host_page(engine)->page.layout.control_count; i++) {
        const ControlRegion *control = &site_host_page(engine)->page.layout.controls[i];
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
    if (engine == NULL || !provider_state(engine)->signin_diagnostics) return false;
    const YoutubeLiteFeedDiagnostics *feed = &provider_state(engine)->signin_feed;
    const BrowserCookieDiagnostics *cookies = &site_host_session(engine)->cookie_diagnostics;
    uint64_t identity = youtube_lite_session_login_identity(site_host_session(engine));
    const NavigationSession *navigation = site_host_page(engine);
    const NavigationScriptStop *stop = &navigation->page.script_stop;
    const BrowserSigninTrail *trail = &provider_state(engine)->signin_trail;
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
        provider_state(engine)->signin_state, provider_state(engine)->signin_retries,
        site_host_page(engine)->scripts_enabled, site_host_page(engine)->page.runtime != NULL,
        site_host_page(engine)->page.script_degradation_observed,
        provider_state(engine)->handoff_http_status >= 100 && provider_state(engine)->handoff_http_status <= 599
            ? provider_state(engine)->handoff_http_status : 0L, provider_state(engine)->handoff_service_origin,
        site_host_page(engine)->page.script_result.dynamic_script_transport_failures,
        site_host_page(engine)->page.script_result.dynamic_script_authority_failures,
        site_host_page(engine)->page.script_result.dynamic_script_source_failures,
        site_host_budget(engine)->failure_count,
        identity != 0, identity != 0 && provider_state(engine)->login_verified == identity,
        provider_state(engine)->feed_state,
        feed->result_count, provider_state(engine)->feed_pending.html != NULL,
        provider_state(engine)->feed_build_outcome, provider_state(engine)->feed_publication_outcome,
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
        (unsigned long) (site_host_budget(engine)->current / 1024u),
        (unsigned long) (site_host_budget(engine)->peak / 1024u),
        (unsigned long) (site_host_budget(engine)->limit / 1024u),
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
    return engine != NULL && site_host_page(engine)->page.loaded
        && !browser_engine_navigation_pending(engine)
        && (browser_engine_youtube_signin_pending(engine)
            || provider_state(engine)->signin_state == YOUTUBE_SIGNIN_FAILED
            || provider_state(engine)->signin_state == YOUTUBE_SIGNIN_MANUAL)
        && browser_engine_youtube_auth_origin(site_host_page(engine)->page.document_url);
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
        provider_state(engine)->signin_state = YOUTUBE_SIGNIN_HANDOFF;
    } else if (strcmp(url, youtube_signin_entry) == 0
        || strcmp(url, YOUTUBE_LITE_ACCOUNT_CHOOSER_URL) == 0) {
        site_host_session(engine)->provider_channel = (BrowserProviderChannel) {0};
        provider_state(engine)->signin_retries = 0;
        provider_state(engine)->signin_state = YOUTUBE_SIGNIN_ACCOUNT;
        provider_state(engine)->login_events |= BROWSER_YOUTUBE_LOGIN_STARTED;
        provider_state(engine)->handoff_http_status = 0;
        provider_state(engine)->handoff_service_origin = false;
    } else if (browser_engine_youtube_signin_pending(engine)) {
        if (youtube_lite_signin_handoff_url(url)) provider_state(engine)->signin_state = YOUTUBE_SIGNIN_HANDOFF;
        else if (!browser_engine_youtube_auth_origin(url)
            && youtube_lite_route(url) == YOUTUBE_LITE_ROUTE_NONE)
            provider_state(engine)->signin_state = YOUTUBE_SIGNIN_IDLE;
    }
}

/* Native control activations. Each provider control links to a
   same-document fragment from youtube_lite.h; activating it runs the
   provider command instead of a fragment scroll. A command whose own
   conditions do not hold leaves the activation to the generic path. */
static bool browser_engine_youtube_account_command(BrowserEngine *engine,
                                                   ControllerAction *action)
{
    lxb_dom_node_t *node = controller_focused_node(site_host_controls(engine));
    bool owned = false;
    for (size_t i = 0; i < provider_state(engine)->account_node_count; i++)
        owned |= provider_state(engine)->account_nodes[i] == node;
    if (!owned) return false;
    if (provider_state(engine)->account_job == NULL) {
#ifndef __PSP__
        memset(&provider_state(engine)->account_diagnostics, 0, sizeof(provider_state(engine)->account_diagnostics));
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
        provider_state(engine)->account_action = valid
            ? (YoutubeLiteAccountAction) (value[0] - '0') : YOUTUBE_LITE_ACTION_NONE;
        provider_state(engine)->account_page = site_host_page(engine)->page.instance_id;
        if (valid) provider_state(engine)->account_job = youtube_lite_account_action_begin(
            site_host_budget(engine), site_host_session(engine), provider_state(engine)->account_action,
            target, video, browser_engine_config(engine)->navigation_timeout_ms);
        provider_state(engine)->account_state = provider_state(engine)->account_job != NULL
            ? BROWSER_YOUTUBE_FEED_LOADING : youtube_lite_session_signed_in(site_host_session(engine))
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
    if (provider_state(engine)->signout_node == NULL
        || controller_focused_node(site_host_controls(engine)) != provider_state(engine)->signout_node)
        return false;
    provider_clear_work(engine);
    site_host_session(engine)->provider_channel = (BrowserProviderChannel) {0};
    (void) browser_session_cookie_clear_domain(site_host_session(engine), "https://youtube.com/");
    (void) browser_session_cookie_clear_named(site_host_session(engine), "https://google.com/",
                                              browser_engine_google_signin_cookie);
    provider_state(engine)->login_verified = false;
    provider_state(engine)->signin_state = YOUTUBE_SIGNIN_IDLE;
    provider_state(engine)->login_events = BROWSER_YOUTUBE_LOGIN_SIGNED_OUT;
    provider_state(engine)->feed_state = BROWSER_YOUTUBE_FEED_IDLE;
    provider_state(engine)->like_state = BROWSER_YOUTUBE_FEED_IDLE;
    snprintf(action->url, sizeof(action->url), "https://www.youtube.com/");
    return true;
}

static void browser_engine_youtube_sync_like_owner(BrowserEngine *engine)
{
    if (provider_state(engine)->like_page != site_host_page(engine)->page.instance_id
        || (provider_state(engine)->like_state == BROWSER_YOUTUBE_FEED_CURRENT
            && !youtube_lite_owner_current(site_host_session(engine), &provider_state(engine)->like_owner))) {
        youtube_lite_feed_destroy(provider_state(engine)->like_job);
        provider_state(engine)->like_job = NULL;
        provider_state(engine)->like_page = site_host_page(engine)->page.instance_id;
        provider_state(engine)->like_state = BROWSER_YOUTUBE_FEED_IDLE;
        provider_state(engine)->like_owner = (YoutubeLiteOwner) {0};
    }
}

static bool browser_engine_youtube_rating_command(BrowserEngine *engine,
                                                  ControllerAction *action,
                                                  lxb_dom_node_t *control)
{
    if (control == NULL
        || controller_focused_node(site_host_controls(engine)) != control) return false;
    bool liked = controller_focused_node(site_host_controls(engine)) == provider_state(engine)->like_node;
    browser_engine_youtube_sync_like_owner(engine);
    if (provider_state(engine)->like_job == NULL
        && (provider_state(engine)->like_state != BROWSER_YOUTUBE_FEED_CURRENT
            || provider_state(engine)->like_selected != liked)) {
#ifndef __PSP__
        memset(&provider_state(engine)->rating_diagnostics, 0, sizeof(provider_state(engine)->rating_diagnostics));
#endif
        char id[YOUTUBE_VIDEO_ID_CAPACITY];
        bool signed_in = youtube_lite_session_signed_in(site_host_session(engine));
        if (signed_in && youtube_lite_watch_video_id(site_host_page(engine)->page.document_url, id))
            provider_state(engine)->like_job = youtube_lite_rating_begin(site_host_budget(engine),
                site_host_session(engine), id, liked, browser_engine_config(engine)->navigation_timeout_ms);
        provider_state(engine)->like_selected = liked;
        provider_state(engine)->like_state = provider_state(engine)->like_job != NULL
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
        engine, action, provider_state(engine)->like_node);
}

static bool browser_engine_youtube_unlike_command(BrowserEngine *engine,
                                                  ControllerAction *action)
{
    return browser_engine_youtube_rating_command(
        engine, action, provider_state(engine)->unlike_node);
}

static void browser_engine_youtube_sync_topics_owner(BrowserEngine *engine)
{
    uint64_t generation = site_host_page(engine)->page.instance_id;
    if (provider_state(engine)->topics_page == generation) return;
    provider_clear_work(engine);
    provider_state(engine)->topics_page = generation;
    provider_state(engine)->topics_attempted = false;
    provider_state(engine)->refresh_confirmed = false;
    provider_state(engine)->feed_state = BROWSER_YOUTUBE_FEED_IDLE;
    const NavigationEntry *entry = navigation_current(site_host_page(engine));
    provider_state(engine)->browsing = (provider_state(engine)->browsing_page == generation
                                && provider_state(engine)->browsing)
        || (entry != NULL && entry->scroll_y > 0)
        || provider_result_focused(engine);
}

static bool browser_engine_youtube_refresh_command(BrowserEngine *engine,
                                                   ControllerAction *action)
{
    /* Refresh can be pressed before the first idle turn. Establish its page
       owner before arming it so generation setup will not discard it. */
    browser_engine_youtube_sync_topics_owner(engine);
    provider_state(engine)->refresh_confirmed = true;
    provider_state(engine)->header_attempts = 0;
    if (provider_state(engine)->feed_pending.html == NULL && provider_state(engine)->feed_job == NULL
        && provider_state(engine)->topics_job == NULL) provider_state(engine)->topics_attempted = false;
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
} SiteProviderStateCommand;

static const SiteProviderStateCommand browser_engine_youtube_commands[] = {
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
bool provider_activate(BrowserEngine *engine,
                                            ControllerAction *action,
                                            bool activated, bool *finished)
{
#ifdef TILEFINCH_DISABLE_YOUTUBE
    return false;
#endif
    if (!activated) return false;
    if (action->type != CONTROLLER_ACTION_NAVIGATE) {
        /* This popup starts below the video. Reveal the first item when
           opening it; closing it must leave focus on the summary. */
        if (provider_state(engine)->controls_page
            && provider_state(engine)->controls_page == site_host_page(engine)->page.instance_id
            && site_host_page(engine)->page.runtime == NULL) {
            BrowserController *controls = site_host_controls(engine);
            lxb_dom_node_t *node = controller_focused_node(controls);
            if (node && node->local_name == LXB_TAG_SUMMARY && node->parent
                && node->next && node->next->first_child
                && document_attribute(node, "data-yt-popup", NULL)
                && lxb_dom_element_has_attribute(lxb_dom_interface_element(node->parent),
                    (const lxb_char_t *) "open", 4u)) {
                lxb_dom_node_t *first = node->next->first_child;
                if (first->local_name == LXB_TAG_A)
                    (void) controller_focus_node(controls, first);
            }
        }
        return false;
    }
    const char *fragment = strchr(action->url, '#');
    if (fragment == NULL) return false;
    const SiteProviderStateCommand *command = NULL;
    for (size_t i = 0; i < sizeof(browser_engine_youtube_commands)
                               / sizeof(browser_engine_youtube_commands[0]); i++) {
        if (strcmp(fragment, browser_engine_youtube_commands[i].fragment) == 0) {
            command = &browser_engine_youtube_commands[i];
            break;
        }
    }
    if (command == NULL
        || (command->route != YOUTUBE_LITE_ROUTE_NONE
            && youtube_lite_route(site_host_page(engine)->page.document_url) != command->route)
        || (command->native_controls
            && (site_host_page(engine)->page.runtime != NULL
                || provider_state(engine)->controls_page != site_host_page(engine)->page.instance_id))
        || !navigation_url_is_same_document(site_host_page(engine), action->url)
        || !command->run(engine, action)) return false;
    *finished = browser_engine_finish_input(engine, true);
    return true;
}

void provider_rebind(BrowserEngine *engine)
{
    browser_engine_bind_youtube_controls(engine);
    /* This is the same operation, not a fresh navigation. */
    provider_state(engine)->topics_page = site_host_page(engine)->page.instance_id;
    provider_state(engine)->browsing_page = site_host_page(engine)->page.instance_id;
}

/* Header and feed publications share one transactional receiver. A header
   update retains the existing main body, entered search, scroll and focus. */
static bool browser_engine_publish_youtube_home(BrowserEngine *engine,
    YoutubeLiteDocument *document, bool preserve_focus)
{
    size_t search_length = 0;
    lxb_dom_node_t *search_node = NULL;
    for (size_t i = 0; i < site_host_page(engine)->page.layout.control_count; i++) {
        lxb_dom_node_t *node = site_host_page(engine)->page.layout.controls[i].node;
        size_t length = 0;
        const char *id = document_attribute(node, "id", &length);
        if (id != NULL && length == 9u && memcmp(id, "yt-search", 9u) == 0) {
            search_node = node; break;
        }
    }
    const char *search = search_node == NULL ? NULL : document_control_value(search_node, &search_length);
    if (search == NULL && search_node != NULL) search = document_attribute(search_node, "value", &search_length);
    if (!youtube_lite_home_set_search_value(document, search == NULL ? "" : search, search_length)) return false;
    return site_host_replace(engine, document->html, document->html_length,
                             preserve_focus, provider_rebind);
}

static bool browser_engine_refresh_youtube_header(BrowserEngine *engine, bool *visual_changed)
{
    if (!provider_state(engine)->header_dirty || site_host_controls(engine)->pointer_down_active
        || provider_state(engine)->header_attempts >= 2) return false;
    bool signed_in = browser_engine_youtube_login_verified(engine);
    if (provider_state(engine)->account_header == signed_in) {
        provider_state(engine)->header_dirty = false; return false;
    }
    provider_state(engine)->header_attempts++;
    DocumentBodySnapshot body = {0};
    YoutubeLiteDocument document = {0};
    size_t class_length = 0;
    const char *body_class = document_attribute(document_body_node(&site_host_page(engine)->page.document), "class", &class_length);
    bool compact = body_class != NULL && class_length == 15u && memcmp(body_class, "compact-results", 15u) == 0;
    bool published = document_body_snapshot_capture(&site_host_page(engine)->page.document, &body)
        && youtube_lite_home_rebuild_header(site_host_budget(engine), signed_in, compact,
            site_host_session(engine)->provider_channel_switching, body.markup, body.length, &document)
        && browser_engine_publish_youtube_home(engine, &document, true);
    youtube_lite_document_destroy(&document);
    document_body_snapshot_destroy(&body);
    if (published) {
        provider_state(engine)->header_dirty = false;
        if (visual_changed != NULL) *visual_changed = true;
    }
    return true;
}

static bool browser_engine_run_youtube_topics(BrowserEngine *engine,
                                             bool *visual_changed)
{
    if (!browser_engine_render_shell(engine) || !browser_engine_render_shell(engine)->frames_rendered) return false;
    browser_engine_youtube_sync_topics_owner(engine);
    /* The page that asks before Sign out is not a feed. */
    if (youtube_lite_signout_confirmation(site_host_page(engine)->page.document_url))
        return false;
    const char *host = strstr(site_host_page(engine)->page.document_url, "://");
    const char *path = host == NULL ? NULL : strchr(host + 3, '/');
    bool subscriptions = path != NULL && strcspn(path, "?#") == 19u
        && memcmp(path, "/feed/subscriptions", 19u) == 0;
    if (!provider_state(engine)->topics_attempted
        && provider_state(engine)->feed_job == NULL && provider_state(engine)->topics_job == NULL) {
        bool authenticated = youtube_lite_session_signed_in(site_host_session(engine));
        provider_state(engine)->topics_attempted = true;
        provider_state(engine)->feed_state = BROWSER_YOUTUBE_FEED_LOADING;
        if (authenticated || browser_engine_youtube_signin_pending(engine)) {
            provider_state(engine)->feed_build_outcome = 1;
            provider_state(engine)->feed_publication_outcome = 0;
            provider_state(engine)->signin_feed = (YoutubeLiteFeedDiagnostics) {0};
            if (browser_engine_youtube_signin_pending(engine)) provider_state(engine)->signin_state = YOUTUBE_SIGNIN_VERIFYING;
#ifndef __PSP__
            provider_state(engine)->history_metadata = 0u;
#endif
            provider_state(engine)->feed_job = youtube_lite_feed_begin(site_host_budget(engine),
                site_host_session(engine), subscriptions, provider_state(engine)->compact_results,
                browser_engine_config(engine)->navigation_timeout_ms);
        } else if (!subscriptions && (provider_state(engine)->topics || provider_state(engine)->refresh_confirmed)) {
            char error[128] = {0};
            provider_state(engine)->topics_job = youtube_lite_load_begin_configured(
                site_host_budget(engine), site_host_session(engine),
                "https://www.youtube.com/?tilefinch_topics=1",
                provider_state(engine)->compact_results, YOUTUBE_LITE_MAXIMUM_SOURCE_BYTES,
                browser_engine_config(engine)->navigation_timeout_ms, error, sizeof(error));
        }
        if (provider_state(engine)->feed_job == NULL && provider_state(engine)->topics_job == NULL)
            provider_state(engine)->feed_state = subscriptions && !authenticated
                ? BROWSER_YOUTUBE_FEED_SIGN_IN_REQUIRED : authenticated
                || provider_state(engine)->topics || provider_state(engine)->refresh_confirmed
                ? BROWSER_YOUTUBE_FEED_FAILED : BROWSER_YOUTUBE_FEED_IDLE;
        if ((authenticated || browser_engine_youtube_signin_pending(engine)) && provider_state(engine)->feed_job == NULL) {
            provider_state(engine)->signin_feed.failure = YOUTUBE_FEED_FAILURE_ADMISSION;
            provider_state(engine)->feed_build_outcome = 3;
        }
        if (browser_engine_youtube_signin_pending(engine) && provider_state(engine)->feed_job == NULL) {
            provider_state(engine)->signin_state = YOUTUBE_SIGNIN_FAILED;
            provider_state(engine)->login_events |= BROWSER_YOUTUBE_LOGIN_FAILED;
        }
    }
    FetchPumpQuota quota = {
        .maximum_body_callbacks = 1, .maximum_body_bytes = 16u * 1024u,
        .maximum_time_us = browser_engine_config(engine)->idle_work_budget_us
    };
    bool working = provider_state(engine)->feed_job != NULL || provider_state(engine)->topics_job != NULL;
    if (working) {
        YoutubeLiteLoadStatus status = provider_state(engine)->feed_job != NULL
            ? youtube_lite_feed_pump(provider_state(engine)->feed_job, &quota)
            : youtube_lite_load_pump(provider_state(engine)->topics_job, &quota);
        uint64_t authenticated_identity = youtube_lite_feed_authenticated_identity(provider_state(engine)->feed_job);
        uint64_t rejected_identity = youtube_lite_feed_rejected_identity(provider_state(engine)->feed_job);
        if (rejected_identity != 0 && provider_state(engine)->login_verified == rejected_identity) {
            provider_state(engine)->login_verified = 0;
            provider_state(engine)->signin_state = YOUTUBE_SIGNIN_FAILED;
            provider_state(engine)->login_events |= BROWSER_YOUTUBE_LOGIN_FAILED;
            provider_state(engine)->header_dirty = true;
            provider_state(engine)->header_attempts = 0;
        }
        /* The provider says this jar's account is signed out. A login saved
           for it holds the same dead cookies (a restored one is never
           verified first), so report a sign-out and the frontend removes
           it, once per identity. A sign-in attempt reports its own failure. */
        if (rejected_identity != 0
            && rejected_identity != provider_state(engine)->login_rejected
            && rejected_identity == youtube_lite_session_login_identity(site_host_session(engine))
            && !browser_engine_youtube_signin_pending(engine)) {
            provider_state(engine)->login_rejected = rejected_identity;
            provider_state(engine)->login_events |= BROWSER_YOUTUBE_LOGIN_SIGNED_OUT
                | BROWSER_YOUTUBE_LOGIN_REJECTED;
        }
        if (authenticated_identity != 0 && authenticated_identity
                == youtube_lite_session_login_identity(site_host_session(engine))) {
            bool completing_attempt = browser_engine_youtube_signin_pending(engine);
            provider_state(engine)->signin_state = YOUTUBE_SIGNIN_VERIFIED;
            if (completing_attempt || provider_state(engine)->login_verified != authenticated_identity) {
                provider_state(engine)->login_verified = authenticated_identity;
                provider_state(engine)->login_events |= BROWSER_YOUTUBE_LOGIN_VERIFIED;
                provider_state(engine)->header_dirty = true;
                provider_state(engine)->header_attempts = 0;
            }
        }
        if (provider_state(engine)->signin_diagnostics && provider_state(engine)->feed_job != NULL)
            (void) youtube_lite_feed_diagnostics(provider_state(engine)->feed_job, &provider_state(engine)->signin_feed);
        if (status == YOUTUBE_LITE_LOAD_PENDING) {
            (void) browser_engine_refresh_youtube_header(engine, visual_changed);
            if (browser_engine_youtube_status_paint(engine) && visual_changed != NULL)
                *visual_changed = true;
            return true;
        }
        bool received = status == YOUTUBE_LITE_LOAD_SUCCEEDED
            && (provider_state(engine)->feed_job != NULL
                ? youtube_lite_feed_take_document(provider_state(engine)->feed_job,
                                                   &provider_state(engine)->feed_pending)
                : youtube_lite_load_take_document(provider_state(engine)->topics_job,
                                                   &provider_state(engine)->feed_pending));
        if (provider_state(engine)->feed_job != NULL)
            provider_state(engine)->feed_build_outcome = received ? 2u : 3u;
        /* take_document checked the session. Keep the same binding while
           the reader browses existing results before accepting a refresh. */
        if (received && authenticated_identity)
            provider_state(engine)->feed_owner = youtube_lite_owner(site_host_session(engine));
#ifndef __PSP__
        provider_state(engine)->history_metadata = youtube_lite_feed_history_metadata(provider_state(engine)->feed_job);
#endif
        youtube_lite_feed_destroy(provider_state(engine)->feed_job);
        provider_state(engine)->feed_job = NULL;
        youtube_lite_load_destroy(provider_state(engine)->topics_job);
        provider_state(engine)->topics_job = NULL;
        provider_state(engine)->feed_state = received ? BROWSER_YOUTUBE_FEED_READY
                                              : BROWSER_YOUTUBE_FEED_FAILED;
        if (!received && browser_engine_youtube_signin_pending(engine)) {
            provider_state(engine)->signin_state = YOUTUBE_SIGNIN_FAILED;
            provider_state(engine)->login_events |= BROWSER_YOUTUBE_LOGIN_FAILED;
        }
    }
    const NavigationEntry *current = navigation_current(site_host_page(engine));
    if (provider_state(engine)->feed_owner.login != 0
        && !youtube_lite_owner_current(site_host_session(engine), &provider_state(engine)->feed_owner)) {
        youtube_lite_document_destroy(&provider_state(engine)->feed_pending);
        provider_state(engine)->feed_owner = (YoutubeLiteOwner) {0};
        provider_state(engine)->refresh_confirmed = false;
        provider_state(engine)->feed_state = BROWSER_YOUTUBE_FEED_FAILED;
        provider_state(engine)->feed_publication_outcome = 3;
        provider_state(engine)->signin_feed.failure = YOUTUBE_FEED_FAILURE_SESSION_CHANGED;
    }
    if (current != NULL && current->scroll_y > 0)
        provider_browsing(engine, false);
    if (provider_state(engine)->feed_pending.html != NULL)
        provider_state(engine)->feed_publication_outcome = provider_state(engine)->browsing ? 4u : 1u;
    if (provider_state(engine)->feed_pending.html != NULL
        && !site_host_controls(engine)->pointer_down_active
        && (!provider_state(engine)->browsing || provider_state(engine)->refresh_confirmed)) {
        YoutubeLiteDocument *document = &provider_state(engine)->feed_pending;
        bool committed = browser_engine_publish_youtube_home(engine, document, false);
        provider_state(engine)->feed_publication_outcome = committed ? 2u : 3u;
        provider_state(engine)->feed_state = committed ? BROWSER_YOUTUBE_FEED_CURRENT : BROWSER_YOUTUBE_FEED_FAILED;
        if (committed && visual_changed != NULL) *visual_changed = true;
        youtube_lite_document_destroy(document);
        provider_state(engine)->feed_owner = (YoutubeLiteOwner) {0};
        provider_state(engine)->refresh_confirmed = false;
    }
    if (browser_engine_youtube_status_paint(engine) && visual_changed != NULL)
        *visual_changed = true;
    return browser_engine_refresh_youtube_header(engine, visual_changed) || working;
}

static bool browser_engine_run_youtube_account(BrowserEngine *engine, bool *visual_changed)
{
    if (provider_state(engine)->account_page != site_host_page(engine)->page.instance_id) {
        youtube_lite_feed_destroy(provider_state(engine)->account_job);
        provider_state(engine)->account_job = NULL;
        provider_state(engine)->account_page = site_host_page(engine)->page.instance_id;
        provider_state(engine)->account_state = BROWSER_YOUTUBE_FEED_IDLE;
    }
    bool working = provider_state(engine)->account_job != NULL;
    if (working) {
        FetchPumpQuota quota = {.maximum_body_callbacks = 1, .maximum_body_bytes = 16u * 1024u,
            .maximum_time_us = browser_engine_config(engine)->idle_work_budget_us};
        YoutubeLiteLoadStatus status = youtube_lite_feed_pump(provider_state(engine)->account_job, &quota);
#ifndef __PSP__
        (void) youtube_lite_account_diagnostics(provider_state(engine)->account_job,
            &provider_state(engine)->account_diagnostics);
#endif
        if (status != YOUTUBE_LITE_LOAD_PENDING) {
            provider_state(engine)->account_state = status == YOUTUBE_LITE_LOAD_SUCCEEDED
                ? BROWSER_YOUTUBE_FEED_CURRENT : BROWSER_YOUTUBE_FEED_FAILED;
            youtube_lite_feed_destroy(provider_state(engine)->account_job);
            provider_state(engine)->account_job = NULL;
        }
    }
    if (provider_state(engine)->account_painted_state != provider_state(engine)->account_state
        || provider_state(engine)->account_layout_generation != site_host_page(engine)->incremental_relayouts
        || provider_state(engine)->account_shell != browser_engine_render_shell_serial(engine)) {
        static const char *const done[] = {"", "Added to playlist.", "Removed from playlist.", "Subscribed.", "Unsubscribed."};
        const char *label = provider_state(engine)->account_state == BROWSER_YOUTUBE_FEED_LOADING ? "Updating..."
            : provider_state(engine)->account_state == BROWSER_YOUTUBE_FEED_CURRENT ? done[provider_state(engine)->account_action]
            : provider_state(engine)->account_state == BROWSER_YOUTUBE_FEED_FAILED ? "Not confirmed. Select again to retry."
            : provider_state(engine)->account_state == BROWSER_YOUTUBE_FEED_SIGN_IN_REQUIRED ? "Sign in to use this action."
            : "";
        if (browser_engine_youtube_notice_paint(engine, "yt-library-status", tilefinch_ui_text(label))
            && visual_changed != NULL) *visual_changed = true;
        provider_state(engine)->account_painted_state = provider_state(engine)->account_state;
        provider_state(engine)->account_layout_generation = site_host_page(engine)->incremental_relayouts;
        provider_state(engine)->account_shell = browser_engine_render_shell_serial(engine);
    }
    return working;
}

static bool browser_engine_run_youtube_like(BrowserEngine *engine, bool *visual_changed)
{
    browser_engine_youtube_sync_like_owner(engine);
    bool working = provider_state(engine)->like_job != NULL;
    if (working) {
        FetchPumpQuota quota = {.maximum_body_callbacks = 1, .maximum_body_bytes = 16u * 1024u,
            .maximum_time_us = browser_engine_config(engine)->idle_work_budget_us};
        YoutubeLiteLoadStatus status = youtube_lite_feed_pump(provider_state(engine)->like_job, &quota);
        if (status != YOUTUBE_LITE_LOAD_PENDING) {
#ifndef __PSP__
            (void) youtube_lite_rating_diagnostics(provider_state(engine)->like_job,
                &provider_state(engine)->rating_diagnostics);
#endif
            provider_state(engine)->like_state = status == YOUTUBE_LITE_LOAD_SUCCEEDED
                ? BROWSER_YOUTUBE_FEED_CURRENT : BROWSER_YOUTUBE_FEED_FAILED;
            provider_state(engine)->like_owner = status == YOUTUBE_LITE_LOAD_SUCCEEDED
                ? youtube_lite_owner(site_host_session(engine)) : (YoutubeLiteOwner) {0};
            youtube_lite_feed_destroy(provider_state(engine)->like_job);
            provider_state(engine)->like_job = NULL;
        }
    }
    if (provider_state(engine)->like_painted_state != provider_state(engine)->like_state
        || provider_state(engine)->like_layout_generation != site_host_page(engine)->incremental_relayouts
        || provider_state(engine)->like_shell != browser_engine_render_shell_serial(engine)) {
        static const char *const labels[] = {"", "Saving like...",
            "", "Video liked.", "Like failed - select Like to retry.", "Sign in to like this video."};
        static const char *const unlike_labels[] = {"", "Removing like...",
            "", "Like removed.", "Unlike failed - select Unlike to retry.", "Sign in to unlike this video."};
        if (browser_engine_youtube_notice_paint(engine, "yt-like-status",
                tilefinch_ui_text((provider_state(engine)->like_selected ? labels : unlike_labels)[provider_state(engine)->like_state]))
            && visual_changed != NULL) *visual_changed = true;
        provider_state(engine)->like_painted_state = provider_state(engine)->like_state;
        provider_state(engine)->like_layout_generation = site_host_page(engine)->incremental_relayouts;
        provider_state(engine)->like_shell = browser_engine_render_shell_serial(engine);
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
        && !browser_engine_navigation_pending(engine) && site_host_page(engine)->page.loaded
        && browser_engine_youtube_auth_origin(site_host_page(engine)->page.document_url)
        && site_host_page(engine)->scripts_enabled && site_host_page(engine)->document_scripts_enabled
        && site_host_page(engine)->page.runtime == NULL
        && site_host_page(engine)->page.script_degradation_observed))
        return BROWSER_YOUTUBE_RECOVERY_NONE;
    if (provider_state(engine)->signin_retries != 0) {
        provider_state(engine)->signin_state = YOUTUBE_SIGNIN_FAILED;
        provider_state(engine)->login_events |= BROWSER_YOUTUBE_LOGIN_FAILED;
        return BROWSER_YOUTUBE_RECOVERY_DECLINED;
    }
    /* Never discard an identifier/password the user has already entered. */
    if (browser_engine_youtube_signin_text_present(engine)) {
        provider_state(engine)->signin_state = YOUTUBE_SIGNIN_MANUAL;
        provider_state(engine)->login_events |= BROWSER_YOUTUBE_LOGIN_FAILED;
        return BROWSER_YOUTUBE_RECOVERY_DECLINED;
    }
    /* Retry the stable GET entry once after the predecessor is gone.
       Never replay a password POST, single-use URL, or saved input. */
    provider_state(engine)->signin_retries++;
    provider_state(engine)->login_events |= BROWSER_YOUTUBE_LOGIN_RECOVERING;
    provider_state(engine)->signin_state = YOUTUBE_SIGNIN_RECOVERING;
#ifdef TILEFINCH_TEST_FAULTS
    bool refused = tilefinch_test_faults()->refuse_provider_signin_recovery;
    tilefinch_test_faults()->refuse_provider_signin_recovery = false;
    if (refused) {
        provider_state(engine)->signin_state = YOUTUBE_SIGNIN_FAILED;
        provider_state(engine)->login_events |= BROWSER_YOUTUBE_LOGIN_FAILED;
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
        provider_state(engine)->signin_state = YOUTUBE_SIGNIN_FAILED;
        provider_state(engine)->login_events |= BROWSER_YOUTUBE_LOGIN_FAILED;
    }
}

/* Discovery is optional: a slow response must not monopolize idle turns
   ahead of fonts, images or tile preparation. Keep pumping it once per
   turn, while still allowing the other bounded continuations to run. */
bool provider_pump(BrowserEngine *engine,
                                              bool *visual_changed)
{
#ifdef TILEFINCH_DISABLE_YOUTUBE
    return false;
#endif
    if (browser_engine_navigation_pending(engine) || !site_host_page(engine)->page.loaded)
        return false;
    YoutubeLiteRoute route = youtube_lite_route(site_host_page(engine)->page.document_url);
    if (route == YOUTUBE_LITE_ROUTE_NONE) return false;
    uint64_t generation = site_host_page(engine)->generation;
    bool working = route == YOUTUBE_LITE_ROUTE_HOME
        ? browser_engine_run_youtube_topics(engine, visual_changed)
        : route == YOUTUBE_LITE_ROUTE_WATCH && browser_engine_run_youtube_like(engine, visual_changed);
    if (generation == site_host_page(engine)->generation && !browser_engine_navigation_pending(engine))
        working |= browser_engine_run_youtube_account(engine, visual_changed);
    return working;
}

/* Facade hooks: the only provider touches in the generic navigation, commit,
   finish and cancel paths of browser_engine_navigation.c. */
void provider_on_navigation_begin(
    BrowserEngine *engine, const char *url, bool signin_recovery)
{
    /* Internal recovery preserves its one-retry budget. Explicit Continue or
       Sign in always starts a fresh attempt, even after a recovery page. */
    if (!signin_recovery) browser_engine_note_youtube_signin_navigation(engine, url);
}

/* The sign-in handoff commits as the YouTube home page it lands on. */
static const char *provider_commit_url(const char *url)
{
    static const char youtube_home[] = "https://www.youtube.com/";
    return youtube_lite_signin_handoff_url(url) ? youtube_home : url;
}

void provider_on_commit(BrowserEngine *engine,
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
void provider_note_landing(
    BrowserEngine *engine, BrowserNavigationJobStatus outcome,
    const FetchChainFacts *handoff_chain, long handoff_http_status)
{
    BrowserSigninTrail *trail = &provider_state(engine)->signin_trail;
    if (trail->post_pending) {
        trail->post_pending = false;
        trail->post_outcome = (unsigned) outcome;
        /* After a hand-over to a site adapter the session's chain is the
           adapter's load's (or nothing): the chain the POST followed is the
           one the dropped load kept (browser_engine_handoff_chain). */
        trail->post_http_status = handoff_chain != NULL
            ? handoff_http_status : site_host_page(engine)->last_http_status;
        trail->post_landing = browser_engine_youtube_signin_page_class(
            site_host_page(engine)->page.document_url);
        trail->post_chain = handoff_chain != NULL
            ? *handoff_chain : site_host_page(engine)->last_chain;
        trail->post_failed_host = browser_engine_youtube_host_class(
            trail->post_chain.failed_host);
        trail->post_chain.failed_host[0] = '\0';
    }
    bool accounts_request = provider_state(engine)->accounts_request;
    provider_state(engine)->accounts_request = false;
    if (outcome != BROWSER_NAVIGATION_JOB_SUCCEEDED) return;
    unsigned reason = 0u;
    SiteIdentityAccountsRefusal refusal = site_identity_accounts_refusal(
        accounts_request, site_host_page(engine)->page.document_url,
        site_host_page(engine)->last_http_status, &reason);
    if (refusal == SITE_IDENTITY_ACCOUNTS_ACCEPTED) return;
    if (provider_state(engine)->signin_diagnostics) {
        trail->refusals++;
        trail->refusal_class = (unsigned) refusal;
        trail->refusal_reason = reason;
    }
    if (refusal != SITE_IDENTITY_ACCOUNTS_REJECTED) return;
    provider_state(engine)->login_events |= BROWSER_YOUTUBE_LOGIN_REFUSED;
    if (browser_engine_youtube_signin_pending(engine))
        provider_state(engine)->signin_state = YOUTUBE_SIGNIN_FAILED;
}

void provider_on_finish(
    BrowserEngine *engine, BrowserNavigationJobStatus outcome,
    const SiteAdapterLoadMetrics *adapter, const FetchChainFacts *chain, long response)
{
    if (adapter != NULL && provider_state(engine)->signin_diagnostics
        && adapter->handoff_http_status != 0) {
        provider_state(engine)->handoff_http_status = adapter->handoff_http_status;
        provider_state(engine)->handoff_service_origin = adapter->handoff_service_origin;
    }
    provider_note_landing(engine, outcome, chain, response);
    if (!browser_engine_youtube_signin_pending(engine)) return;
    if (outcome == BROWSER_NAVIGATION_JOB_CANCELLED) {
        provider_state(engine)->signin_state = YOUTUBE_SIGNIN_CANCELLED;
    } else if (outcome == BROWSER_NAVIGATION_JOB_FAILED) {
        provider_state(engine)->signin_state = YOUTUBE_SIGNIN_FAILED;
        provider_state(engine)->login_events |= BROWSER_YOUTUBE_LOGIN_FAILED;
    }
}

/* Stops the provider's network jobs and returns how many were running. */
size_t provider_cancel(BrowserEngine *engine)
{
    size_t cancelled = (provider_state(engine)->topics_job != NULL ? 1u : 0u)
        + (provider_state(engine)->feed_job != NULL ? 1u : 0u)
        + (provider_state(engine)->like_job != NULL ? 1u : 0u)
        + (provider_state(engine)->account_job != NULL ? 1u : 0u);
    provider_clear_work(engine);
    return cancelled;
}

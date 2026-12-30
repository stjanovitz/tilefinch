#include "browser_engine_internal.h"
#include "browser_engine_probes.h"

#ifdef TILEFINCH_TEST_FAULTS
static uint64_t browser_engine_test_recovery_elapsed_us;

void browser_engine_test_set_recovery_elapsed_us(uint64_t elapsed_us)
{
    browser_engine_test_recovery_elapsed_us = elapsed_us;
}
#endif

#ifdef TILEFINCH_PSP_VALIDATION_LOG
static bool browser_validation_basic_history_full_layout;

void browser_engine_validation_basic_history_full_layout(bool enabled)
{
    browser_validation_basic_history_full_layout = enabled;
}
#endif

/* Reading position is private to the two presentations of one history entry. */
typedef struct {
    struct BrowserBasicPosition source;
    struct BrowserBasicPosition prior;
    BrowserBasicViewFocus focus;
    BrowserBasicTextAnchor anchors[2];
    uint64_t url;
    bool same_entry;
    bool unchanged_since_arrival;
} BrowserBasicSwitchPosition;

static uint64_t browser_engine_basic_key(const char *key, size_t length);

static struct BrowserBasicPosition browser_engine_basic_current_position(
    const BrowserEngine *engine, const NavigationEntry *entry)
{
    const ViewportContext *viewport = &engine->navigation.viewport;
    return (struct BrowserBasicPosition) {
        .focus = (uintptr_t) controller_focused_node(&engine->controller),
        .scroll_px = viewport_css_to_device(viewport, entry->scroll_y),
        .scroll_css = entry->scroll_y,
        .scale_numerator = viewport->scale_numerator,
        .scale_denominator = viewport->scale_denominator,
        .focus_visible = browser_engine_history_focus_visible(engine, entry->scroll_y),
        .valid = true
    };
}

static int browser_engine_basic_position_scroll(
    const struct BrowserBasicPosition *position, const ViewportContext *viewport)
{
    return position->scale_numerator == viewport->scale_numerator
        && position->scale_denominator == viewport->scale_denominator
        ? position->scroll_css : viewport_device_to_css(viewport, position->scroll_px);
}

static BrowserBasicSwitchPosition browser_engine_basic_position_capture(
    const BrowserEngine *engine)
{
    BrowserBasicSwitchPosition saved = {0};
    const NavigationSession *nav = &engine->navigation;
    const NavigationEntry *entry = navigation_current(nav);
    if (entry == NULL || entry->url == NULL || !browser_engine_input_ready(engine))
        return saved;
    saved.source = browser_engine_basic_current_position(engine, entry);
    saved.url = browser_engine_basic_key(
        entry->url, strnlen(entry->url, NAVIGATION_URL_LIMIT));
    saved.same_entry = saved.url != 0
        && navigation_page_current(nav, engine->basic_position.page_id)
        && engine->basic_position.position == entry->script_history_position
        && engine->basic_position.url == saved.url;
    bool basic = nav->page.basic_presentation;
    if (saved.same_entry) saved.prior = engine->basic_position.view[!basic];
    const struct BrowserBasicPosition *arrival = &engine->basic_position.arrival;
    saved.unchanged_since_arrival = saved.prior.valid && arrival->valid
        && entry->scroll_y == browser_engine_basic_position_scroll(arrival, &nav->viewport)
        && saved.source.focus == arrival->focus;
    if (!saved.unchanged_since_arrival) {
        saved.focus = browser_engine_capture_basic_focus(engine, basic);
        if (entry->scroll_y > 0) {
            browser_engine_basic_text_anchors(engine, entry->scroll_y, saved.anchors);
            for (size_t i = 0; i < 2u; i++) {
                if (saved.anchors[i].text[0] != '\0')
                    saved.anchors[i].y = viewport_css_to_device(&nav->viewport,
                        saved.anchors[i].y - entry->scroll_y);
            }
        }
    }
    return saved;
}

static void browser_engine_basic_position_restore(
    BrowserEngine *engine, bool basic, const BrowserBasicSwitchPosition *saved)
{
    if (!saved->source.valid) return;
    NavigationSession *nav = &engine->navigation;
    const NavigationEntry *entry = navigation_current(nav);
    if (entry == NULL) return;
    int target = browser_engine_basic_position_scroll(
        saved->prior.valid ? &saved->prior : &saved->source, &nav->viewport);
    bool focused = false;
    if (!saved->unchanged_since_arrival) {
        focused = browser_engine_restore_basic_focus(engine, basic, saved->focus);
        if (saved->source.scroll_css == 0) target = 0;
        else if (!focused || !saved->source.focus_visible) {
            for (size_t i = 0; i < 2u; i++) {
                const BrowserBasicTextAnchor *anchor = &saved->anchors[i];
                if (anchor->text[0] == '\0') continue;
                int y;
                int offset = viewport_device_to_css(&nav->viewport, anchor->y);
                if (!browser_engine_match_text_anchor(engine, anchor->text,
                        browser_engine_basic_position_scroll(&saved->source, &nav->viewport)
                            + offset,
                        true, &y)) continue;
                target = y - offset;
                break;
            }
        }
    }
    int maximum = viewport_max_scroll_css(&nav->viewport, nav->page.layout.height);
    if (target < 0) target = 0;
    if (target > maximum) target = maximum;
    if (target != entry->scroll_y) (void) navigation_set_scroll(nav, target);
    if (focused && saved->source.focus_visible) {
        /* Reveal only a validated counterpart previously visible to the
           user. Scrolling while an old focus is off-screen does not snap
           back to it on the other side of the switch. */
        (void) controller_reveal_focus(&engine->controller);
    } else if (!focused && saved->prior.focus != 0) {
        /* An omitted/folded action cannot be fabricated. Restore the
           destination's own focus when returning to its saved position. */
        int prior_scroll = browser_engine_basic_position_scroll(
            &saved->prior, &nav->viewport);
        if (saved->unchanged_since_arrival || entry->scroll_y == prior_scroll) {
            (void) controller_restore_focus_node(&engine->controller,
                (lxb_dom_node_t *) saved->prior.focus);
        }
    }
    browser_engine_store_current_focus(engine);
    if (!saved->same_entry) memset(&engine->basic_position, 0,
                                   sizeof(engine->basic_position));
    engine->basic_position.page_id = nav->page.instance_id;
    engine->basic_position.position = entry->script_history_position;
    engine->basic_position.url = saved->url;
    engine->basic_position.view[!basic] = saved->source;
    engine->basic_position.arrival =
        browser_engine_basic_current_position(engine, entry);
}

static bool browser_engine_basic_switch_tree(
    NavigationPage *page, bool basic, lxb_dom_node_t **changed);
static void browser_engine_basic_rollback_tree(
    NavigationPage *page, bool basic, lxb_dom_node_t *changed);

/* The source images have already been sized by the authoritative author
   layout. This proof concerns only the native Basic projection. A fresh
   document can move or replace the saved link, so an early band is enough
   only when it contains the exact old ordinal, identity and reading screen. */
static bool browser_engine_basic_history_band_exact(
    BrowserEngine *engine, const PageViewState *view)
{
    NavigationSession *nav = &engine->navigation;
    const LayoutDocument *layout = &nav->page.layout;
    int64_t bottom = (int64_t) view->scroll_y + nav->viewport.css_height;
    if (view->scroll_y < 0 || bottom > layout->content_limit_y
        || (layout->preview_moved && bottom > layout->preview_moved_top))
        return false;
    if (view->focus_kind == CONTROLLER_FOCUS_NONE) return true;
    size_t raw = SIZE_MAX;
    lxb_dom_node_t *node = browser_engine_semantic_focus(
        engine, view->focus_kind, view->focus_index, &raw);
    if (node == NULL || browser_engine_focus_identity(nav, view->focus_kind, raw)
        != view->focus_identity) return false;
    /* Links need not have boxes of their own. The recorded link/control
       arrays have the same cut certificate as block boxes. */
    int y, height;
    if (view->focus_kind == CONTROLLER_FOCUS_LINK) {
        if (raw >= layout->preview_cut_link_count) return false;
        y = layout->links[raw].y;
        height = layout->links[raw].height;
    } else {
        if (raw >= layout->preview_cut_control_count) return false;
        y = layout->controls[raw].y;
        height = layout->controls[raw].height;
    }
    return height > 0 && y < bottom && (int64_t) y + height > view->scroll_y;
}

typedef enum {
    PRESENT_CSS, PRESENT_ZOOM, PRESENT_RESIZE, PRESENT_NORMAL, PRESENT_BASIC_SHEET,
    PRESENT_ACTIVATE_BASIC, PRESENT_ACTIVATE_READER
} PresentationIntent;

typedef struct {
    PresentationIntent intent;
    lxb_dom_node_t *focus;
    lxb_dom_node_t *changed_tree;
#ifdef TILEFINCH_HOST_VIEWS
    uint16_t *frame;
    size_t pixels;
#endif
} PresentationCommit;

static bool activate_reader_projection(BrowserEngine *engine);

/* The same document can have different actionable trees. Retire inspected
   targets only on a successful switch, never on rollback or restyle. */
static void reading_tree_changed(BrowserEngine *engine)
{
    ++engine->view_controller.turn;
    browser_engine_find_clear(engine);
    browser_engine_release_outline(engine);
}

static bool presents_basic(PresentationIntent intent)
{
    return intent == PRESENT_BASIC_SHEET || intent == PRESENT_ACTIVATE_BASIC;
}

/* Keep the old controller and layout until every fallible admission step
   passes. Activation can retire scripts, so it must come last. */
static bool finish_presentation(BrowserEngine *engine,
    NavigationUserCssTransaction *transaction, const PresentationCommit *commit)
{
    NavigationSession *nav = &engine->navigation;
    if (!browser_engine_prepare_candidate_shell(engine, nav)
#ifdef TILEFINCH_HOST_VIEWS
        || (commit->frame && !tile_cache_set_frame(&engine->candidate_render,
                                                   commit->frame, commit->pixels))
#endif
        || (commit->intent == PRESENT_ACTIVATE_BASIC
            && !browser_engine_activate_basic_view(engine))
        || (commit->intent == PRESENT_ACTIVATE_READER
            && !activate_reader_projection(engine))) {
        browser_engine_abort_candidate_shell(engine);
        browser_engine_basic_rollback_tree(&nav->page,
            presents_basic(commit->intent), commit->changed_tree);
        (void) navigation_apply_user_css_rollback(nav, transaction);
        return false;
    }
    if (commit->focus)
        (void) controller_restore_focus_node(&engine->candidate_controller,
                                             commit->focus);
    navigation_commit_presentation(nav, transaction,
                                   browser_engine_commit_candidate_shell, engine);
    engine->heading_return_owner = 0;
    return true;
}

/* The device adapter owns a fixed-size surface. Swapping its axes neither
   reallocates it nor changes its tile quota. Candidate admission binds the
   same backing pixels and never draws into them before commit. */
bool browser_engine_transpose_view(BrowserEngine *engine)
{
    if (!engine || engine->state != BROWSER_ENGINE_ACTIVE || !engine->framebuffer ||
        !engine->controller_ready || browser_engine_navigation_pending(engine) ||
        engine->candidate_shell_prepared || engine->candidate_render.budget) return false;
#ifdef TILEFINCH_LIBRARY_DISPLAY
    if (engine->frame_held) return false;
#endif
    BrowserDeviceProfile *device = &engine->config.device;
    int width = device->framebuffer_height, height = device->framebuffer_width;
    if (height > TILEFINCH_MAX_HEIGHT || width > TILEFINCH_MAX_WIDTH) return false;
    lxb_dom_node_t *focus = controller_focused_node(&engine->controller);
    NavigationUserCssTransaction *transaction = navigation_resize_begin(
        &engine->navigation, width, height);
    if (!transaction || !finish_presentation(engine, transaction,
            &(PresentationCommit){.intent = PRESENT_RESIZE, .focus = focus})) return false;
    device->framebuffer_width = device->navigation_viewport_width = width;
    engine->navigation.device_viewport_height = device->framebuffer_height = height;
    browser_engine_clear_error(engine);
    return true;
}

#ifdef TILEFINCH_HOST_VIEWS
bool browser_engine_resize_view(BrowserEngine *engine, int width, int height)
{
    BrowserConfig resized;
#ifdef TILEFINCH_LIBRARY_DISPLAY
    if (engine != NULL && engine->frame_held) return false;
#endif
    if (!engine || engine->state != BROWSER_ENGINE_ACTIVE || !engine->framebuffer ||
        browser_engine_navigation_pending(engine) || engine->candidate_shell_prepared ||
        engine->candidate_render.budget || !browser_config_init_embedded(
            &resized, width, height, engine->config.memory_limit, false)) return false;
    BrowserDeviceProfile *device = &engine->config.device;
    if (width == device->framebuffer_width && height == device->framebuffer_height)
        return true;
    Budget *budget = ENGINE_MEMORY(engine);
    size_t count = (size_t)width * height;
    uint16_t *frame = budget_calloc_category(budget, BUDGET_CATEGORY_RENDER, count, sizeof(*frame));
    if (!frame) return false;
    NavigationSession *nav = &engine->navigation;
    if (nav->page.loaded) {
        lxb_dom_node_t *focused = controller_focused_node(&engine->controller);
        NavigationUserCssTransaction *transaction = navigation_resize_begin(nav, width, height);
        if (!transaction) goto refused;
        /* Candidate rendering is not published until all admission checks pass. */
        size_t old_capacity = engine->config.tile_capacity;
        engine->config.tile_capacity = resized.tile_capacity;
        if (!finish_presentation(engine, transaction, &(PresentationCommit) {
                .intent = PRESENT_RESIZE, .focus = focused, .frame = frame,
                .pixels = count})) {
            engine->config.tile_capacity = old_capacity;
            goto refused;
        }
    }
    device->framebuffer_width = device->navigation_viewport_width = width;
    nav->device_viewport_height = device->framebuffer_height = height;
    device->maximum_tile_capacity = engine->config.tile_capacity = resized.tile_capacity;
    budget_free(budget, engine->framebuffer);
    engine->framebuffer = frame;
    engine->framebuffer_pixels = count;
#ifdef TILEFINCH_LIBRARY_DISPLAY
    tf_damage_reset(&engine->damage);
#endif
    browser_engine_clear_error(engine);
    return true;
refused:
    budget_free(budget, frame);
    return false;
}
#endif

static bool browser_engine_apply_presentation_transaction(
    BrowserEngine *engine, const char *css, size_t length,
    unsigned zoom_percent, PresentationIntent intent)
{
    bool basic = presents_basic(intent);
    bool restoring_basic = engine != NULL && basic
        && engine->navigation_work.history_move
        && engine->navigation_work.restore.state.basic_view
        && engine->navigation_work.load == NULL
        && engine->navigation_work.adapter == NULL;
    if (engine == NULL || engine->state != BROWSER_ENGINE_ACTIVE
        || !engine->navigation_ready || (css == NULL && length != 0)
        || (!restoring_basic && browser_engine_navigation_pending(engine))
        || engine->candidate_shell_prepared
        || engine->candidate_render.budget != NULL) {
        return false;
    }
    NavigationSession *navigation = &engine->navigation;
    bool changing_basic = basic != navigation->page.basic_presentation;
    bool was_reader = browser_engine_reader_view_active(engine);
    lxb_dom_node_t *focused_node = engine->controller_ready
        ? controller_focused_node(&engine->controller) : NULL;
    BrowserBasicSwitchPosition position = {0};
    if (changing_basic && !restoring_basic)
        position = browser_engine_basic_position_capture(engine);
    lxb_dom_node_t *changed_tree = NULL;
    if (changing_basic && !browser_engine_basic_switch_tree(
            &navigation->page, basic, &changed_tree)) return false;
    /* A native, unchanged reading position can use a certified first band.
       Otherwise the complete native-sheet path also avoids author CSS. */
    const BrowserHistoryView *saved = &engine->navigation_work.restore;
    const PageViewState *restore = &saved->state;
    const NavigationEntry *history = restoring_basic
        ? navigation_current(navigation) : NULL;
    bool history_band = history != NULL && changing_basic
        && navigation->page.runtime == NULL
        && history->scroll_y == restore->scroll_y
        /* Disclosures are read from the whole DOM. A changed disclosure
           goes through the full relayout before focus is restored. */
        && (saved->control_count == 0
            || (saved->control_count == 1
                && saved->controls[0].value_length
                    == NAVIGATION_HISTORY_CONTROL_DISCLOSURES))
        && (restore->focus_kind == CONTROLLER_FOCUS_NONE
            || (restore->basic_focus_visible && restore->focus_identity != 0))
#ifdef TILEFINCH_PSP_VALIDATION_LOG
        && !browser_validation_basic_history_full_layout
#endif
        ;
    bool allow_preview = history_band || (!restoring_basic && (changing_basic
        ? (!position.source.focus_visible || position.unchanged_since_arrival)
            && (position.prior.focus == 0 || position.prior.focus_visible)
            && position.prior.scroll_px < 4 * navigation->viewport.device_height
        : focused_node == NULL));
    NavigationUserCssTransaction *transaction = basic
        ? navigation_apply_basic_presentation_begin(navigation, css, length,
                                                     allow_preview, history_band)
        : intent != PRESENT_CSS
        ? navigation_apply_presentation_begin(
              navigation, css, length, zoom_percent)
        : navigation_apply_user_css_begin(navigation, css, length);
    if (transaction != NULL && history_band
        && navigation->page.layout_provisional
        && !browser_engine_basic_history_band_exact(engine, restore)) {
        /* Do not keep a throwaway band alongside the complete candidate.
           The raw transaction is intact and nothing has been published. */
        (void) navigation_apply_user_css_rollback(navigation, transaction);
        transaction = navigation_apply_basic_presentation_begin(
            navigation, css, length, false, false);
    }
    if (transaction == NULL) {
        browser_engine_basic_rollback_tree(&navigation->page, basic, changed_tree);
        return false;
    }
    TF_PROBE(browser_engine_basic_history_band(
        engine, restoring_basic, history_band, history));

    if (!finish_presentation(engine, transaction, &(PresentationCommit) {
            .intent = intent, .focus = changing_basic ? NULL : focused_node,
            .changed_tree = changed_tree})) return false;
    if (basic || !length || intent == PRESENT_NORMAL) engine->reader_view_owner = 0;
    if (changed_tree != NULL) {
        PocDocument *document = &navigation->page.document;
        if (!document_refresh(document)) document_note_connected_mutation(document);
        navigation->page.layout.image_content_generation = document->content_generation;
        (void) navigation_accept_native_resource_fingerprint(navigation);
    }
    if (changing_basic && !restoring_basic)
        browser_engine_basic_position_restore(engine, basic, &position);
    if (changing_basic || was_reader != browser_engine_reader_view_active(engine))
        reading_tree_changed(engine);
    browser_engine_clear_error(engine);
    return true;
}

bool browser_engine_apply_user_css(
    BrowserEngine *engine, const char *css, size_t length)
{
    return browser_engine_apply_presentation_transaction(
        engine, css, length, 0u, PRESENT_CSS);
}

bool browser_engine_set_page_zoom(BrowserEngine *engine, unsigned percent)
{
    if (engine == NULL || engine->state != BROWSER_ENGINE_ACTIVE
        || !engine->navigation_ready) return false;
    return navigation_set_page_zoom(&engine->navigation, percent);
}

unsigned browser_engine_page_zoom(const BrowserEngine *engine)
{
    return engine == NULL || !engine->navigation_ready
            || engine->navigation.page_zoom_percent == 0u
        ? VIEWPORT_PAGE_ZOOM_DEFAULT : engine->navigation.page_zoom_percent;
}

bool browser_engine_apply_page_zoom(BrowserEngine *engine, unsigned percent)
{
    if (engine == NULL || engine->state != BROWSER_ENGINE_ACTIVE
        || !engine->navigation_ready
        || browser_engine_navigation_pending(engine)) return false;
    NavigationSession *navigation = &engine->navigation;
    if (navigation_presentation_unchanged(
            navigation, navigation->user_css, navigation->user_css_length,
            percent))
        return navigation_set_page_zoom(navigation, percent);
    return browser_engine_apply_presentation(
        engine, navigation->user_css, navigation->user_css_length, percent);
}

bool browser_engine_apply_presentation(
    BrowserEngine *engine, const char *css, size_t length,
    unsigned zoom_percent)
{
    if (!viewport_page_zoom_valid(zoom_percent)) return false;
    /* A zoom change that leaves the page's viewport and sheet as they are
       (a desktop-width page zoomed out) is only remembered. The same zoom
       always relays out: callers use that to pick up other changes, such
       as a newly installed glyph pack. */
    if (engine != NULL && engine->state == BROWSER_ENGINE_ACTIVE
        && engine->navigation_ready
        && !browser_engine_navigation_pending(engine)
        && zoom_percent != browser_engine_page_zoom(engine)
        && navigation_presentation_unchanged(&engine->navigation, css,
                                             length, zoom_percent))
        return navigation_set_page_zoom(&engine->navigation, zoom_percent);
    return browser_engine_apply_presentation_transaction(
        engine, css, length, zoom_percent, PRESENT_ZOOM);
}

/* Reader and Basic views, blank-page and Basic-view recovery, and the
   declared media card. */

static bool browser_engine_reader_root_matches(
    const PocDocument *document, lxb_dom_node_t *root, ReaderPageKind kind)
{
    if (document == NULL || root == NULL || kind == READER_PAGE_RAW
        || root->type != LXB_DOM_NODE_TYPE_ELEMENT
        || root->parent != document_body_node(document)) return false;
    size_t name_length = 0;
    const char *name = document_element_name(root, &name_length);
    size_t marker_length = 0;
    const char *marker = document_attribute(
        root, "data-tilefinch-reader-root", &marker_length);
    const char *expected = reader_page_kind_name(kind);
    size_t expected_length = strlen(expected);
    return name != NULL && name_length == 4u
        && strncasecmp(name, "main", 4u) == 0
        && marker != NULL && marker_length == expected_length
        && memcmp(marker, expected, expected_length) == 0;
}

/* Discover only the root just appended by the synchronous native extractor.
   Once that identity is retained, every later lookup goes through the stored
   pointer/weak handle and never searches an author-controlled marker. */
static lxb_dom_node_t *browser_engine_discover_reader_root(
    PocDocument *document, ReaderPageKind kind)
{
    lxb_dom_node_t *body = document_body_node(document);
    lxb_dom_node_t *root = body == NULL ? NULL : body->last_child;
    return browser_engine_reader_root_matches(document, root, kind)
        ? root : NULL;
}

static bool browser_engine_retain_reader_root(
    NavigationPage *page, lxb_dom_node_t *root, ReaderPageKind kind)
{
    if (page == NULL || root == NULL) return false;
    long handle = page->runtime == NULL ? 0
        : script_runtime_node_weak_handle(page->runtime, root);
    if (page->runtime != NULL && handle == 0) return false;
    page->reader_root = root;
    page->reader_root_kind = kind;
    page->reader_root_handle = handle;
    return true;
}

lxb_dom_node_t *browser_engine_resolve_reader_root(
    NavigationPage *page, ReaderPageKind kind)
{
    if (page == NULL || page->reader_root == NULL
        || page->reader_root_kind != kind) return NULL;
    lxb_dom_node_t *root = page->runtime == NULL
        ? (page->reader_root_handle == 0 ? page->reader_root : NULL)
        : (page->reader_root_handle == 0 ? NULL
            : script_runtime_node_handle_resolve_connected(
                  page->runtime, page->reader_root_handle));
    return root == page->reader_root
        && browser_engine_reader_root_matches(&page->document, root, kind)
        ? root : NULL;
}

static lxb_dom_node_t *browser_engine_detached_basic_root(
    const NavigationPage *page)
{
    return page->runtime == NULL && page->reader_root_handle == 0
        && page->reader_root_kind == READER_PAGE_BASIC
        && page->reader_root != NULL && page->reader_root->parent == NULL
        ? page->reader_root : NULL;
}

/* Author CSS can override the hidden attribute, and a hidden child still
   changes author :last-child matching. Keep the exact scriptless projection
   off the author tree while in Normal view, retaining its form/focus nodes.
   Both edits here are just native tree links; failed layout/shell admission
   reverses them before returning to the incumbent. */
static bool browser_engine_basic_switch_tree(
    NavigationPage *page, bool basic, lxb_dom_node_t **changed)
{
    lxb_dom_node_t *body = document_body_node(&page->document);
    if (basic) {
        *changed = browser_engine_detached_basic_root(page);
        return *changed == NULL || (body != NULL
            && lxb_dom_node_append_child(body, *changed) == LXB_DOM_EXCEPTION_OK);
    }
    /* A caller can abandon the CSS step before activating Basic. Leave that
       live realm's weak-handle topology alone; do not block its return to
       the original stylesheet if the root did not survive activation. */
    if (page->runtime != NULL) return true;
    *changed = browser_engine_resolve_reader_root(page, READER_PAGE_BASIC);
    if (*changed != NULL) lxb_dom_node_remove(*changed);
    return true;
}

static void browser_engine_basic_rollback_tree(
    NavigationPage *page, bool basic, lxb_dom_node_t *changed)
{
    if (changed == NULL) return;
    if (basic) lxb_dom_node_remove(changed);
    else (void) lxb_dom_node_append_child(document_body_node(&page->document), changed);
}

static lxb_dom_node_t *browser_engine_establish_reader_root(
    NavigationPage *page, ReaderPageKind kind)
{
    lxb_dom_node_t *root = browser_engine_resolve_reader_root(page, kind);
    if (root != NULL) return root;
    /* Commit-time candidates are deliberately kept outside the author DOM
       while delayed hydration settles. Their weak handle reserves exact
       provenance before any author turn; connect only that same private root
       at the native activation boundary. */
    if (page != NULL && page->reader_root != NULL
        && page->reader_root_kind == kind
        && page->reader_root->parent == NULL) {
        lxb_dom_node_t *retained = page->runtime == NULL
            ? (page->reader_root_handle == 0 ? page->reader_root : NULL)
            : (page->reader_root_handle == 0 ? NULL
                : script_runtime_node_handle_resolve(
                      page->runtime, page->reader_root_handle));
        if (retained == page->reader_root
            && reader_document_connect_prepared_view(
                   &page->document, retained, kind)) {
            return browser_engine_resolve_reader_root(page, kind);
        }
        return NULL;
    }
    /* A nonempty provenance record that no longer resolves means that exact
       native root was detached or altered. Fail closed; never let a public
       marker elsewhere in the author DOM replace it. */
    if (page == NULL || page->reader_root != NULL
        || page->reader_root_handle != 0
        || page->reader_root_kind != READER_PAGE_RAW) return NULL;
    root = browser_engine_discover_reader_root(&page->document, kind);
    if (root == NULL) return NULL;
    /* Callers reserve handle capacity before the extractor mutates the DOM.
       Registration uses a fixed bridge table and cannot allocate, so failure
       here indicates an invalid lifecycle rather than a recoverable partial
       admission. Do not publish any provenance in that case. */
    return browser_engine_retain_reader_root(page, root, kind)
        ? root : NULL;
}

typedef enum {
    BROWSER_READER_ALIAS_PREPARE = 0,
    BROWSER_READER_ALIAS_DEFERRED
} BrowserReaderAliasPhase;

static void browser_engine_rebind_reader_visual_images(
    TileCache *cache, bool ready, const LayoutDocument *source_layout,
    const ImageAliasResult *alias_result, const ImageResources *images)
{
    if (cache == NULL || !ready || source_layout == NULL
        || alias_result == NULL || images == NULL
        || !cache->owns_visual_layout
        || cache->source_layout != source_layout
        || cache->layout != &cache->visual_layout) return;
    (void) layout_rebind_image_resources(
        &cache->visual_layout, (uintptr_t) alias_result->previous_items,
        alias_result->previous_count, images);
}

static void browser_engine_alias_reader_images(
    BrowserEngine *engine, NavigationSession *navigation,
    lxb_dom_node_t *reader_root, BrowserReaderAliasPhase phase)
{
    if (engine == NULL || navigation == NULL || reader_root == NULL) return;
    NavigationPage *page = &navigation->page;
    if (page->images.count != 0u) {
        ImageAliasResult alias_result =
            images_alias_existing_document_subtree(
                &page->stylesheet, &page->images, reader_root,
                page->resource_base_url, page->document_url,
                page->referrer_policy,
                engine->config.resources.maximum_images);
        if (alias_result.previous_items != NULL) {
            (void) layout_rebind_image_resources(
                &page->layout, (uintptr_t) alias_result.previous_items,
                alias_result.previous_count, &page->images);
            /* A scaled viewport keeps a cloned display list. Relocate only
               caches tied to this exact source layout; an in-flight candidate
               normally owns unrelated image resources. */
            browser_engine_rebind_reader_visual_images(
                &engine->render, engine->render_ready, &page->layout,
                &alias_result, &page->images);
            browser_engine_rebind_reader_visual_images(
                &engine->candidate_render, engine->candidate_render_ready,
                &page->layout, &alias_result, &page->images);
        }
        if (alias_result.aliased != 0u
            && phase == BROWSER_READER_ALIAS_PREPARE
            && page->deferred_image_job != NULL) {
            /* Preparation aliases only resources whose layout transaction is
               already committed. A deferred completion instead advances this
               boundary after its immediately-following relayout succeeds. */
            images_priority_load_commit_progress(
                page->deferred_image_job);
        }
        images_alias_result_release(&page->images, &alias_result);
        layout_reuse_cache_update_images(
            page->layout_reuse, &page->images);
    }
    if (phase == BROWSER_READER_ALIAS_PREPARE) {
        /* The Reader clone is a trusted native DOM mutation. Deferred alias
           publication changes only the resource table, so it does not need
           another document fingerprint scan. */
        (void) navigation_accept_native_resource_fingerprint(navigation);
    }
}

void browser_engine_image_table_moved(
    void *opaque, NavigationSession *navigation, uintptr_t previous_base,
    size_t previous_count, const uint8_t *remap)
{
    BrowserEngine *engine = opaque;
    if (engine == NULL || navigation == NULL) return;
    TileCache *caches[] = {&engine->render, &engine->candidate_render};
    for (size_t i = 0; i < sizeof(caches) / sizeof(caches[0]); i++) {
        TileCache *cache = caches[i];
        if (cache->owns_visual_layout
            && cache->source_layout == &navigation->page.layout
            && cache->layout == &cache->visual_layout) {
            if (remap != NULL)
                (void) layout_remap_image_resources(&cache->visual_layout,
                    remap, previous_count, &navigation->page.images);
            else
                (void) layout_rebind_image_resources(&cache->visual_layout,
                    previous_base, previous_count, &navigation->page.images);
        }
    }
}

void browser_engine_deferred_reader_images_ready(
    void *opaque, NavigationSession *navigation)
{
    BrowserEngine *engine = opaque;
    if (engine == NULL || navigation == NULL
        || !navigation->page.reader_analysis.prepared
        || navigation->page.reader_analysis.kind == READER_PAGE_RAW) return;
    lxb_dom_node_t *reader_root = browser_engine_resolve_reader_root(
        &navigation->page, navigation->page.reader_analysis.kind);
    browser_engine_alias_reader_images(
        engine, navigation, reader_root, BROWSER_READER_ALIAS_DEFERRED);
}

bool browser_engine_prepare_reader(
    BrowserEngine *engine, ReaderDocumentAnalysis *analysis)
{
    if (analysis != NULL) *analysis = (ReaderDocumentAnalysis) {0};
    if (engine == NULL || !engine->navigation.page.loaded) return false;
    ReaderDocumentAnalysis *stored =
        &engine->navigation.page.reader_analysis;
    /* Basic and Reader share one hidden extracted-root slot. Never reinterpret
       a prepared Basic tree as a Reader article or append a second clone. */
    if (stored->prepared && stored->kind == READER_PAGE_BASIC) {
        if (analysis != NULL) *analysis = *stored;
        return false;
    }
    bool prepared_now = !stored->prepared;
    if (prepared_now
        && !script_runtime_node_handle_capacity_available(
               engine->navigation.page.runtime)) {
        ReaderDocumentAnalysis refused = {
            .prepared = true, .bounded_out = true
        };
        if (analysis != NULL) *analysis = refused;
        return false;
    }
    /* The extraction fixes its node bound once. Between builds, prefer
       article content to speculative tiles and the old view's style cache.
       Keep the live realm, display list and visible screen intact. */
    NavigationPage *page = &engine->navigation.page;
    if (prepared_now && engine->render_ready && !engine->render.frame_work.pending
        && engine->navigation_work.load == NULL) {
        size_t bound = reader_extract_node_bound(page->document.budget);
        if (bound < READER_EXTRACT_NODE_CEILING_PUBLIC
            && page->document.node_count > bound) {
            (void) script_runtime_trim_pool(page->runtime);
            (void) tile_cache_reclaim_optional(&engine->render);
            if (page->document.node_count > reader_extract_node_bound(page->document.budget))
                (void) navigation_yield_layout_reuse(&engine->navigation, SIZE_MAX);
        }
    }
    if (prepared_now
        && !reader_document_prepare_with_layout(
               &engine->navigation.page.document,
               &engine->navigation.page.stylesheet,
               &engine->navigation.page.layout, stored)) return false;
    lxb_dom_node_t *reader_root = stored->kind != READER_PAGE_RAW
        ? browser_engine_establish_reader_root(
              &engine->navigation.page, stored->kind)
        : NULL;
    if (prepared_now && stored->kind != READER_PAGE_RAW
        && reader_root == NULL) {
        ReaderPageKind failed_kind = stored->kind;
        (void) reader_document_discard_prepared_view(
            &engine->navigation.page.document, failed_kind);
        *stored = (ReaderDocumentAnalysis) {0};
    }
    if (reader_root != NULL) {
        browser_engine_alias_reader_images(
            engine, &engine->navigation, reader_root,
            BROWSER_READER_ALIAS_PREPARE);
    }
    if (analysis != NULL) *analysis = *stored;
    /* Preparation is also the admission boundary used by frontends before
       applying Reader CSS. A successfully analyzed RAW page has no semantic
       Reader tree; report that as unavailable so a manual request cannot
       broadly restyle an error, login, or application shell. The stored
       analysis remains available through browser_engine_reader_analysis(). */
    return stored->kind != READER_PAGE_RAW && reader_root != NULL;
}

bool browser_engine_analyze_reader(
    BrowserEngine *engine, ReaderDocumentAnalysis *analysis)
{
    if (analysis != NULL) *analysis = (ReaderDocumentAnalysis) {0};
    if (engine == NULL || analysis == NULL
        || !engine->navigation.page.loaded) return false;
    /* A connected extracted root is already authoritative. Report its stored
       analysis without rewalking source; otherwise keep this probe strictly
       temporary so low-confidence auto mode cannot block a later Basic view. */
    const ReaderDocumentAnalysis *stored =
        &engine->navigation.page.reader_analysis;
    if (stored->prepared && stored->kind != READER_PAGE_RAW) {
        *analysis = *stored;
        return browser_engine_establish_reader_root(
                   &engine->navigation.page, stored->kind) != NULL;
    }
    return reader_document_analyze_with_stylesheet(
        &engine->navigation.page.document,
        &engine->navigation.page.stylesheet, analysis);
}

/* A fresh Basic view came out shortened by its memory-scaled bound while
   the page's live scripts hold at least 1 MiB of heap (another 1,024 nodes
   once freed). */
#define BROWSER_BASIC_RECLAIM_MIN_HEAP (1024u * 1024u)
static bool browser_engine_basic_view_can_reclaim(const BrowserEngine *engine)
{
    const NavigationPage *page = &engine->navigation.page;
    if (page->runtime == NULL
        || reader_extract_node_bound(page->document.budget)
               >= READER_EXTRACT_NODE_CEILING_PUBLIC) return false;
    size_t held = script_runtime_heap_used(page->runtime);
    for (size_t frame = 0; frame < page->frame_count; frame++)
        if (page->frames[frame]->runtime != NULL)
            held += script_runtime_heap_used(page->frames[frame]->runtime);
    return held >= BROWSER_BASIC_RECLAIM_MIN_HEAP;
}

static bool browser_engine_has_script_degradation(
    const NavigationSession *navigation);

static bool browser_engine_basic_script_shell(
    const ReaderDocumentAnalysis *analysis)
{
    return analysis->kind == READER_PAGE_BASIC && analysis->retained_forms == 0u
        && analysis->visible_text_bytes < SCRIPT_HEAVY_SHELL_TEXT_BYTES;
}

bool browser_engine_prepare_basic_view(
    BrowserEngine *engine, ReaderDocumentAnalysis *analysis)
{
    if (analysis != NULL) *analysis = (ReaderDocumentAnalysis) {0};
    if (engine == NULL || !engine->navigation.page.loaded) return false;
    ReaderDocumentAnalysis *stored =
        &engine->navigation.page.reader_analysis;
    if (stored->prepared && stored->kind == READER_PAGE_BASIC) {
        lxb_dom_node_t *root = browser_engine_resolve_reader_root(
            &engine->navigation.page, READER_PAGE_BASIC);
        if (analysis != NULL) *analysis = *stored;
        return root != NULL || browser_engine_detached_basic_root(
            &engine->navigation.page) != NULL;
    }
    /* An installed Reader tree owns the one extracted presentation slot.
       Switching back to raw CSS is reversible; creating two hidden clones is
       deliberately not. */
    if (stored->prepared && stored->kind != READER_PAGE_RAW) {
        if (analysis != NULL) *analysis = *stored;
        return false;
    }
    if (!script_runtime_node_handle_capacity_available(
            engine->navigation.page.runtime)) {
        if (analysis != NULL) {
            *analysis = (ReaderDocumentAnalysis) {
                .prepared = true, .bounded_out = true
            };
        }
        return false;
    }
    ReaderDocumentAnalysis prepared = {0};
    bool degraded = browser_engine_has_script_degradation(&engine->navigation);
    bool scripts_stopped = false;
    bool can_reclaim = browser_engine_basic_view_can_reclaim(engine);
    const LayoutDocument *source_layout =
        script_runtime_has_pending_mutations(engine->navigation.page.runtime)
            ? NULL : &engine->navigation.page.layout;
    if (!(can_reclaim ? reader_document_prepare_basic_for_reclaim
                       : reader_document_prepare_basic_complete_with_layout)(
            &engine->navigation.page.document,
            &engine->navigation.page.stylesheet,
            source_layout, &prepared)) {
        if (analysis != NULL) *analysis = prepared;
        return false;
    }
    if (can_reclaim && prepared.extraction_truncated
        && !prepared.bounded_out && prepared.kind == READER_PAGE_BASIC) {
        /* Shown, this view retires the page's scripts anyway; their heap is
           what shortened it. Stop them first (as Stop page scripts does)
           and prepare again with the room they held, so a script-heavy
           page's view is not cut at the floor. Nothing was presented yet,
           and the raw page stays usable if the second preparation fails. */
        if (browser_engine_stop_page_scripts(engine)) {
            prepared = (ReaderDocumentAnalysis) {0};
            if (!reader_document_prepare_basic_complete_with_layout(
                    &engine->navigation.page.document,
                    &engine->navigation.page.stylesheet,
                    source_layout, &prepared)) {
                if (analysis != NULL) {
                    *analysis = prepared;
                    analysis->scripts_stopped = true;
                }
                return false;
            }
            scripts_stopped = true;
        } else {
            if (analysis != NULL) *analysis = (ReaderDocumentAnalysis) {
                .prepared = true, .bounded_out = true
            };
            return false;
        }
    }
    prepared.script_shell = degraded && browser_engine_basic_script_shell(&prepared);
    if (analysis != NULL) {
        *analysis = prepared;
        analysis->scripts_stopped = scripts_stopped;
    }
    /* A Basic view shortened by its emit bound is admitted (and labeled);
       an omitted action is not. */
    if (prepared.kind != READER_PAGE_BASIC || prepared.bounded_out)
        return false;
    lxb_dom_node_t *root = browser_engine_establish_reader_root(
        &engine->navigation.page, READER_PAGE_BASIC);
    if (root == NULL) {
        (void) reader_document_discard_prepared_view(
            &engine->navigation.page.document, READER_PAGE_BASIC);
        return false;
    }
    *stored = prepared;
    browser_engine_alias_reader_images(
        engine, &engine->navigation, root,
        BROWSER_READER_ALIAS_PREPARE);
    return true;
}

static bool browser_engine_activate_extracted_view(
    BrowserEngine *engine, ReaderPageKind kind)
{
    if (engine == NULL || !engine->navigation.page.loaded) return false;
    NavigationPage *page = &engine->navigation.page;
    if (!page->reader_analysis.prepared
        || page->reader_analysis.kind != kind) return false;
    lxb_dom_node_t *root = browser_engine_resolve_reader_root(page, kind);
    if (root == NULL) return false;
    /* Freeze only after frontend CSS has succeeded so a failed presentation
       transaction leaves a functioning raw page and realm untouched. No
       author turn occurs between synchronous prepare, CSS application, and
       this exact-root validation. This makes the native clone's :last-child
       presentation and delegated actions stable for both Reader and Basic. */
    navigation_retire_current_page_scripts(&engine->navigation);
    bool realms_retired = page->runtime == NULL;
    for (size_t frame = 0; frame < page->frame_count; frame++)
        realms_retired = realms_retired
            && page->frames[frame]->runtime == NULL;
    return realms_retired && page->reader_root == root
        && page->reader_root_handle == 0 && page->reader_root_kind == kind;
}

static bool activate_reader_projection(BrowserEngine *engine)
{
    if (engine == NULL) return false;
    ReaderPageKind kind = engine->navigation.page.reader_analysis.kind;
    if (kind != READER_PAGE_ARTICLE && kind != READER_PAGE_LISTING
        && kind != READER_PAGE_WATCH) return false;
    if (!browser_engine_activate_extracted_view(engine, kind)) return false;
    engine->reader_view_owner = engine->navigation.page.instance_id;
    return true;
}

bool browser_engine_activate_reader_view(BrowserEngine *engine)
{
    bool active = browser_engine_reader_view_active(engine);
    if (!activate_reader_projection(engine)) return false;
    if (!active) reading_tree_changed(engine);
    return true;
}

bool browser_engine_activate_basic_view(BrowserEngine *engine)
{
    return browser_engine_activate_extracted_view(
        engine, READER_PAGE_BASIC);
}

bool browser_engine_apply_basic_presentation(
    BrowserEngine *engine, const char *css, size_t length)
{
    return engine != NULL && length != 0
        && (browser_engine_resolve_reader_root(
                &engine->navigation.page, READER_PAGE_BASIC) != NULL
            || browser_engine_detached_basic_root(
                &engine->navigation.page) != NULL)
        && browser_engine_apply_presentation_transaction(
               engine, css, length, VIEWPORT_PAGE_ZOOM_DEFAULT, PRESENT_BASIC_SHEET);
}

/* Do not keep the combined sheet on the stack during extraction. */
static TILEFINCH_OUT_OF_LINE bool browser_engine_reading_sheet(
    BrowserEngine *engine, const BrowserReadingStyle *style, bool relayout, bool activate)
{
    if (!style || (unsigned)style->mode > BROWSER_READING_READER) return false;
    unsigned font_percent = style->font_percent;
    /* The Reader/Basic sheet may use its whole limit (the generic
       content-shape sheet nearly does), and the cosmetic and cookie-notice
       sheets are appended after it: size for all three, or every extracted
       presentation fails on the default content-blocker settings. */
    char css[SITE_ADAPTER_READER_CSS_LIMIT
             + CONTENT_BLOCKER_COSMETIC_CSS_LIMIT
             + CONTENT_BLOCKER_COOKIE_CSS_LIMIT + 2u];
    size_t length = 0;
    if (style->mode != BROWSER_READING_NORMAL) {
        char adapter[32];
        if (!site_adapter_reader_css(
                style->url,
                style->serif
                    ? SITE_ADAPTER_READER_FONT_SERIF
                    : SITE_ADAPTER_READER_FONT_SANS,
                font_percent, css, sizeof(css), adapter, sizeof(adapter))) {
            return false;
        }
        length = strlen(css);
    } else if (font_percent != 100u) {
        int written = snprintf(
            css, sizeof(css), "html{font-size:%u%%!important}",
            font_percent);
        if (written < 0 || (size_t) written >= sizeof(css)) return false;
        length = (size_t) written;
    } else {
        css[0] = '\0';
    }
    if (style->cosmetic) {
        if (length != 0) {
            if (length + 1u >= sizeof(css)) return false;
            css[length++] = '\n';
        }
        size_t cosmetic_length = 0;
        if (!content_blocker_cosmetic_css(
                css + length, sizeof(css) - length, &cosmetic_length))
            return false;
        length += cosmetic_length;
    }
    if (style->hide_cookie_banner) {
        if (length != 0) {
            if (length + 1u >= sizeof(css)) return false;
            css[length++] = '\n';
        }
        size_t cookie_length = 0;
        if (!content_blocker_cookie_banner_css(
                css + length, sizeof(css) - length, &cookie_length))
            return false;
        length += cookie_length;
    }
    unsigned zoom = style->mode != BROWSER_READING_NORMAL
        || !viewport_page_zoom_valid(style->normal_zoom)
        ? VIEWPORT_PAGE_ZOOM_DEFAULT : style->normal_zoom;
    if (!relayout)
        return browser_engine_set_user_css(engine, css, length)
            && browser_engine_set_page_zoom(engine, zoom);
    bool basic = style->mode == BROWSER_READING_BASIC;
    if (activate) {
        PresentationIntent intent = basic ? PRESENT_ACTIVATE_BASIC
            : style->mode == BROWSER_READING_READER ? PRESENT_ACTIVATE_READER
            : PRESENT_NORMAL;
        return (intent == PRESENT_NORMAL || length != 0)
            && browser_engine_apply_presentation_transaction(engine, css, length,
                                                              zoom, intent);
    }
    return basic ? browser_engine_apply_basic_presentation(engine, css, length)
                 : browser_engine_apply_presentation(engine, css, length, zoom);
}

bool browser_engine_set_reading_style(BrowserEngine *engine,
    const BrowserReadingStyle *style, bool relayout)
{
    return browser_engine_reading_sheet(engine, style, relayout, false);
}

bool browser_engine_change_reading_mode(BrowserEngine *engine,
    const BrowserReadingStyle *style, ReaderDocumentAnalysis *analysis)
{
    if (analysis) *analysis = (ReaderDocumentAnalysis){0};
    if (!style || !browser_engine_page_loaded(engine)
        || browser_engine_navigation_pending(engine)) return false;
    BrowserReadingMode current = browser_engine_basic_view_active(engine)
        ? BROWSER_READING_BASIC : browser_engine_reader_view_active(engine)
        ? BROWSER_READING_READER : BROWSER_READING_NORMAL;
    if (style->mode == current) return true;
    if (current != BROWSER_READING_NORMAL && style->mode != BROWSER_READING_NORMAL)
        return false;
    char anchor[BROWSER_TEXT_ANCHOR_LIMIT + 1];
    int y;
    bool anchored = (style->mode == BROWSER_READING_READER || current == BROWSER_READING_READER)
        && browser_engine_capture_text_anchor(engine, anchor, &y);
    if (style->mode == BROWSER_READING_BASIC && !browser_engine_prepare_basic_view(engine, analysis))
        return false;
    if (style->mode == BROWSER_READING_READER && !browser_engine_prepare_reader(engine, analysis))
        return false;
    if (!browser_engine_reading_sheet(engine, style, true, true)) return false;
    (void)browser_engine_rebind_focus(engine);
    if (anchored) (void)browser_engine_restore_text_anchor(engine, anchor, y);
    return true;
}

static uint64_t browser_engine_basic_key(const char *key, size_t length)
{
    if (key == NULL || length == 0 || length >= NAVIGATION_URL_LIMIT) return 0;
    uint64_t hash = UINT64_C(14695981039346656037);
    for (size_t i = 0; i < length; i++)
        hash = (hash ^ (unsigned char) key[i]) * UINT64_C(1099511628211);
    return hash == 0 ? 1 : hash;
}

static uint64_t browser_engine_basic_focus_id(lxb_dom_node_t *node, bool basic)
{
    if (node == NULL) return 0;
    size_t length = 0;
    const char *key = document_attribute(node, "id", &length);
    if (basic && length != 0) {
        static const char prefix[] = READER_EXTRACTED_ANCHOR_PREFIX;
        size_t size = sizeof(prefix) - 1u;
        if (length > size && memcmp(key, prefix, size) == 0) {
            key += size;
            length -= size;
        } else {
            key = NULL;
            length = 0;
        }
    }
    return browser_engine_basic_key(key, length);
}

static uint64_t browser_engine_basic_action_key(
    lxb_dom_node_t *node, ControllerFocusKind kind)
{
    size_t length = 0;
    if (kind == CONTROLLER_FOCUS_LINK) {
        const char *href = document_attribute(node, "href", &length);
        return browser_engine_basic_key(href, length);
    }
    if (browser_engine_history_sensitive_control(node)
        || document_attribute(node, "form", NULL) != NULL
        || document_attribute(node, "formaction", NULL) != NULL) return 0;
    const char *name = document_attribute(node, "name", &length);
    uint64_t key = browser_engine_basic_key(name, length);
    if (key == 0) return 0;
    lxb_dom_node_t *form = controller_control_form_owner(node);
    if (form == NULL) return 0;
    const char *method = document_attribute(form, "method", &length);
    if (length != 0 && (length != 3u || strncasecmp(method, "get", 3u) != 0))
        return 0;
    key ^= node->local_name;
    key = browser_engine_history_hash_attribute(key, node, "type");
    return key == 0 ? 0 : browser_engine_history_hash_attribute(key, form, "action");
}

/* Consult the label only for repeated destinations. Ignore whitespace and
   inline wrapper boundaries, which the Basic projection may flatten. */
static uint64_t browser_engine_basic_link_label(lxb_dom_node_t *link)
{
    char label[128];
    size_t count = 0;
    lxb_dom_node_t *node = link->first_child;
    unsigned steps = 0;
    while (node != NULL && node != link && steps++ < 96u) {
        size_t length = 0;
        const char *text = node->type == LXB_DOM_NODE_TYPE_TEXT
            ? document_text_data(node, &length)
            : document_node_is_tag(node, LXB_TAG_IMG)
                ? document_attribute(node, "alt", &length) : NULL;
        if (text != NULL && length <= sizeof(label)) {
            for (size_t i = 0; i < length; i++) {
                if ((unsigned char) text[i] <= ' ') continue;
                if (count == sizeof(label)) return 0;
                label[count++] = text[i];
            }
        } else if (text != NULL) return 0;
        if (node->first_child != NULL) node = node->first_child;
        else {
            while (node != link && node->next == NULL && steps++ < 96u)
                node = node->parent;
            if (node != link && steps <= 96u) node = node->next;
        }
    }
    return steps < 96u ? browser_engine_basic_key(label, count) : 0;
}

BrowserBasicViewFocus browser_engine_capture_basic_focus(
    const BrowserEngine *engine, bool basic)
{
    if (!browser_engine_input_ready(engine)) return (BrowserBasicViewFocus){0};
    ControllerFocusKind kind = engine->controller.focus_kind;
    if (kind != CONTROLLER_FOCUS_LINK && kind != CONTROLLER_FOCUS_CONTROL)
        return (BrowserBasicViewFocus){0};
    lxb_dom_node_t *node = controller_focused_node(&engine->controller);
    if (node == NULL) return (BrowserBasicViewFocus){0};
    return (BrowserBasicViewFocus) {
        .generation = engine->navigation.page.instance_id,
        .kind = kind,
        .identity = browser_engine_basic_focus_id(node, basic),
        .action = browser_engine_basic_action_key(node, kind),
        .label = kind == CONTROLLER_FOCUS_LINK
            ? browser_engine_basic_link_label(node) : 0
    };
}

bool browser_engine_restore_basic_focus(BrowserEngine *engine, bool basic,
                                       BrowserBasicViewFocus saved)
{
    if (!browser_engine_input_ready(engine)
        || (saved.identity == 0 && saved.action == 0)
        || !navigation_page_current(&engine->navigation, saved.generation)) return false;
    const LayoutDocument *layout = &engine->navigation.page.layout;
    size_t count = saved.kind == CONTROLLER_FOCUS_LINK ? layout->link_count
        : saved.kind == CONTROLLER_FOCUS_CONTROL ? layout->control_count : 0u;
    lxb_dom_node_t *found = NULL, *previous = NULL;
    unsigned best_rank = 0;
    bool ambiguous = false;
    for (size_t i = 0; i < count; i++) {
        lxb_dom_node_t *node = saved.kind == CONTROLLER_FOCUS_LINK
            ? layout->links[i].node : layout->controls[i].node;
        if (node == NULL || node == previous) continue; /* Wrapped link. */
        previous = node;
        unsigned rank = 0;
        if (saved.identity != 0
            && browser_engine_basic_focus_id(node, basic) == saved.identity)
            rank = 3;
        else if (saved.action != 0
                 && browser_engine_basic_action_key(node, saved.kind) == saved.action) {
            uint64_t label = saved.label == 0 ? 0
                : browser_engine_basic_link_label(node);
            if (label == 0) rank = 1;
            else if (label == saved.label) rank = 2;
        }
        if (rank > best_rank) {
            best_rank = rank;
            found = node;
            ambiguous = false;
        } else if (rank != 0 && rank == best_rank && node != found)
            ambiguous = true;
    }
    return !ambiguous && found != NULL
        && controller_restore_focus_node(&engine->controller, found);
}

bool browser_engine_page_is_visually_blank(const BrowserEngine *engine)
{
    return engine != NULL && engine->state == BROWSER_ENGINE_ACTIVE
        && engine->navigation_ready
        && engine->navigation.page.loaded
        && navigation_layout_is_visually_blank(
               &engine->navigation.page.layout);
}

static bool browser_engine_has_script_degradation(
    const NavigationSession *navigation)
{
    if (navigation == NULL || !navigation->page.loaded) return false;
    const ScriptResult *result = &navigation->page.script_result;
    bool heap_rejected = navigation->page.runtime != NULL
        && script_runtime_heap_rejections(navigation->page.runtime) != 0u;
    /* A realm stopped for memory (navigation_assess_script_memory) no longer
       exposes its allocator counter; that retirement sets
       script_degradation_observed. */
    return navigation->page.script_degradation_observed
        || result->scripts_failed != 0u
        || result->external_scripts_failed != 0u
        || result->dynamic_scripts_failed != 0u
        || result->dynamic_scripts_quota_rejected != 0u
        || result->host_compile_rejections != 0u
        || result->host_compile_watchdog_aborts != 0u
        || result->uncaught_callback_errors != 0u
        || result->interrupted || heap_rejected;
}

static bool browser_engine_recovery_elapsed(
    const BrowserEngine *engine, uint64_t interval_us)
{
#ifdef TILEFINCH_TEST_FAULTS
    if (browser_engine_test_recovery_elapsed_us != 0u)
        return engine != NULL
            && browser_engine_test_recovery_elapsed_us >= interval_us;
#endif
    if (engine == NULL || engine->navigation.page.committed_us == 0u)
        return false;
    uint64_t now_us = browser_engine_recovery_now_us();
    return now_us >= engine->navigation.page.committed_us
        && now_us - engine->navigation.page.committed_us >= interval_us;
}

static bool browser_engine_recovery_wall_settled(
    const BrowserEngine *engine)
{
    return browser_engine_recovery_elapsed(engine, BROWSER_RECOVERY_SETTLE_US);
}

static bool browser_engine_media_node_name_is(
    lxb_dom_node_t *node, const char *wanted)
{
    size_t length = 0u;
    const char *name = document_element_name(node, &length);
    return name != NULL && length == strlen(wanted)
        && strncasecmp(name, wanted, length) == 0;
}

static lxb_dom_node_t *browser_engine_media_walk_next(
    lxb_dom_node_t *root, lxb_dom_node_t *node)
{
    if (node->first_child != NULL) return node->first_child;
    while (node != NULL && node != root) {
        if (node->next != NULL) return node->next;
        node = node->parent;
    }
    return NULL;
}

static bool browser_engine_media_card_connected(
    BrowserEngine *engine, lxb_dom_node_t *wanted)
{
    if (engine == NULL || wanted == NULL) return false;
    PocDocument *document = &engine->navigation.page.document;
    lxb_dom_node_t *root = document->html == NULL ? NULL
        : lxb_dom_interface_node(document->html);
    /* Exact provenance makes a bounded ancestry check sufficient. Unlike a
       prefix DOM walk, it still recognizes the one native card if author
       mutation moves it behind more than 16K siblings. */
    size_t depth = 0u;
    for (lxb_dom_node_t *node = wanted;
         node != NULL && depth++ < 16384u; node = node->parent) {
        if (node == root) return true;
    }
    return false;
}

static bool browser_engine_media_set_attribute(
    lxb_dom_node_t *node, const char *name, const char *value)
{
    return node != NULL && name != NULL && value != NULL
        && lxb_dom_element_set_attribute(
               lxb_dom_interface_element(node),
               (const lxb_char_t *) name, strlen(name),
               (const lxb_char_t *) value, strlen(value)) != NULL;
}

/* A media reference page media can open: not empty and not a blob:
   (Media Source or Blob object) URL, which only the page's own script
   player could feed. */
static bool browser_engine_media_reference_openable(
    const char *reference, size_t length)
{
    while (length != 0u && isspace((unsigned char) reference[0])) {
        reference++;
        length--;
    }
    return length != 0u
        && !(length >= 5u && strncasecmp(reference, "blob:", 5u) == 0);
}

/* Whether an author media element offers something page media can open:
   its src, or a <source> child's (bounded like activation's child scan).
   A player that never attached a source, or attached only a Media Source,
   offers nothing. */
bool browser_engine_author_media_openable(lxb_dom_node_t *media)
{
    size_t length = 0u;
    const char *source = document_attribute(media, "src", &length);
    if (source != NULL && length != 0u)
        return browser_engine_media_reference_openable(source, length);
    size_t children = 0u;
    for (lxb_dom_node_t *child = media->first_child;
         child != NULL && children < 16u; child = child->next) {
        if (child->type != LXB_DOM_NODE_TYPE_ELEMENT) continue;
        children++;
        if (!browser_engine_media_node_name_is(child, "source")) continue;
        source = document_attribute(child, "src", &length);
        if (source != NULL
            && browser_engine_media_reference_openable(source, length))
            return true;
    }
    return false;
}

/* One bounded walk: author media that covers the declared video (the page
   offers its own, so no card), else, on a stopped page, the laid-out image
   showing the declared thumbnail (the card wraps it), else NULL (a
   synthetic card at body top).
   Author video or audio page media can open covers it on any page. A
   laid-out author video with nothing to open (no source, or only blob:)
   covers it only on a stopped page (degraded, no author work pending):
   activating it builds the declared stream (controller_build_media_action),
   and no live player is left to intercept that activation. On a page
   still running, even a degraded one, the author's live player
   takes the activation and calls a play() with nothing to open, so the
   card is offered; and a live page's own nodes are never wrapped, since
   its framework may later move or remove them by their old parent. */
static lxb_dom_node_t *browser_engine_find_declared_media_anchor(
    BrowserEngine *engine, const MediaDeclaredVideo *declared,
    bool stopped, bool *author_video)
{
    if (author_video != NULL) *author_video = false;
    if (engine == NULL || declared == NULL) return NULL;
    PocDocument *document = &engine->navigation.page.document;
    lxb_dom_node_t *root = document->html == NULL ? NULL
        : lxb_dom_interface_node(document->html);
    if (root == NULL) return NULL;
    char declared_thumbnail[NAVIGATION_URL_LIMIT];
    bool have_thumbnail = stopped && declared->thumbnail_url[0] != '\0'
        && fetch_resolve_url(
               engine->navigation.page.resource_base_url,
               declared->thumbnail_url, declared_thumbnail,
               sizeof(declared_thumbnail));
    lxb_dom_node_t *matching_image = NULL;
    size_t nodes = 0u;
    for (lxb_dom_node_t *node = root;
         node != NULL && nodes++ < 16384u;
         node = browser_engine_media_walk_next(root, node)) {
        if (node->type != LXB_DOM_NODE_TYPE_ELEMENT) continue;
        if (browser_engine_media_node_name_is(node, "video")
            || browser_engine_media_node_name_is(node, "audio")) {
            if (document_is_declared_video_card(document, node)) continue;
            bool covers = browser_engine_author_media_openable(node);
            if (!covers && stopped
                && browser_engine_media_node_name_is(node, "video")) {
                const LayoutNodeBox *box = layout_box_for_node(
                    &engine->navigation.page.layout, node);
                covers = box != NULL && box->width > 0 && box->height > 0;
            }
            if (!covers) continue;
            if (author_video != NULL) *author_video = true;
            return node;
        }
        if (!have_thumbnail || matching_image != NULL
            || !browser_engine_media_node_name_is(node, "img")) continue;
        const LayoutNodeBox *box = layout_box_for_node(
            &engine->navigation.page.layout, node);
        if (box == NULL || box->width <= 0 || box->height <= 0) continue;
        size_t source_length = 0u;
        const char *source = document_attribute(node, "src", &source_length);
        if (source == NULL || source_length == 0u
            || source_length >= NAVIGATION_URL_LIMIT) continue;
        char raw[NAVIGATION_URL_LIMIT];
        char resolved[NAVIGATION_URL_LIMIT];
        memcpy(raw, source, source_length);
        raw[source_length] = '\0';
        if (fetch_resolve_url(
                engine->navigation.page.resource_base_url, raw,
                resolved, sizeof(resolved))
            && strcmp(resolved, declared_thumbnail) == 0) {
            matching_image = node;
        }
    }
    return matching_image;
}

static void browser_engine_remove_media_card(
    lxb_dom_node_t *card, lxb_dom_node_t *wrapped_image)
{
    if (card == NULL) return;
    lxb_dom_node_t *parent = card->parent;
    if (wrapped_image != NULL && parent != NULL) {
        if (wrapped_image->parent == card) lxb_dom_node_remove(wrapped_image);
        (void) lxb_dom_node_insert_before_spec(parent, wrapped_image, card);
    }
    if (card->parent != NULL) lxb_dom_node_remove(card);
    lxb_dom_node_destroy_deep(card);
}

static bool browser_engine_accept_media_layout(
    void *opaque, const LayoutDocument *next)
{
    BrowserEngine *engine = opaque;
    if (!engine->render_ready) return true;
    if (browser_engine_test_consume_render_shell_refusal()
        || !tile_cache_replace_layout(&engine->render, next)) return false;
    /* Navigation immediately promotes next in place, without more
       fallible work. Never retain a pointer to its stack staging area. */
    engine->render.source_layout = &engine->navigation.page.layout;
    if (!engine->render.owns_visual_layout)
        engine->render.layout = engine->render.source_layout;
    return true;
}

static bool browser_engine_commit_media_card(
    BrowserEngine *engine, lxb_dom_node_t *card,
    lxb_dom_node_t *wrapped_image)
{
    PocDocument *document = &engine->navigation.page.document;
    NavigationPage *page = &engine->navigation.page;
    /* Publish exact native provenance before layout observes the new node.
       The public marker remains useful for diagnostics and authored CSS, but
       is never an authority boundary. */
    document->declared_video_card_node = card;
    bool document_refreshed = document_refresh(document);
    if (document_refreshed && wrapped_image == NULL) {
        lxb_dom_node_t *nodes[] = {card};
        /* A new poster can move the table even if layout later fails. */
        navigation_bind_page_images_moved(&engine->navigation);
        /* Poster refusal is soft: the browser-colored card and play glyph
           remain useful. A successful exact-node refresh is still charged to
           the ordinary page image budget and policy pipeline. */
        if (images_refresh_external_nodes(
                document, &page->stylesheet, &page->images,
                nodes, 1u, engine->navigation.budget,
                page->resource_base_url, page->document_url,
                page->referrer_policy, engine->navigation.maximum_images,
                engine->navigation.maximum_image_bytes,
                engine->navigation.maximum_image_file_bytes,
                engine->navigation.maximum_decoded_image_bytes,
                engine->navigation.resource_timeout_ms,
                page->resource_scheduler,
                engine->navigation.browser_session)) {
            engine->navigation.images = &page->images;
            layout_reuse_cache_update_images(
                page->layout_reuse, &page->images);
        }
    }
    if (!document_refreshed || !navigation_relayout_native_edit(
            &engine->navigation, browser_engine_accept_media_layout, engine)) {
        lxb_dom_node_t *nodes[] = {card};
        images_discard_nodes(&page->images, nodes, 1u,
                             engine->navigation.maximum_images);
        layout_reuse_cache_update_images(
            page->layout_reuse, &page->images);
        if (document->declared_video_card_node == card)
            document->declared_video_card_node = NULL;
        browser_engine_remove_media_card(card, wrapped_image);
        (void) document_refresh(document);
        (void) navigation_accept_native_resource_fingerprint(
            &engine->navigation);
        return false;
    }
    if (engine->render_ready) {
        engine->render_shell_serial++;
        browser_engine_note_layout_rendered(engine);
        engine->render_focus_paint_generation = engine->navigation.focus_paint_generation;
    }
    if (engine->controller_ready)
        (void) controller_rebind_focus(&engine->controller);
    return true;
}

static BrowserDeclaredMediaCard browser_engine_media_card_refused(BrowserEngine *engine)
{
    /* Allocation, mutation-journal and shell preparation refusals are
       transient.  Only a document-derived absence (such as no body)
       may latch UNAVAILABLE for this content generation. A page still
       loaded is asked again a bounded number of times, each after
       another settle window: the frontend stops asking once it hears
       UNAVAILABLE. */
    engine->declared_media_reason = "refused";
    if (engine->navigation.page.loaded) {
        const uint64_t generation = engine->navigation.page.instance_id;
        if (engine->declared_media_refusal_page != generation) {
            engine->declared_media_refusal_page = generation;
            engine->declared_media_refusals = 0u;
        }
        if (engine->declared_media_refusals
                < BROWSER_MEDIA_CARD_REFUSAL_RETRIES) {
            engine->declared_media_refusals++;
            engine->declared_media_recovery_page = generation;
            engine->declared_media_recovery_first_runtime_tick =
                engine->navigation.page.script_result.runtime_ticks;
            return BROWSER_DECLARED_MEDIA_CARD_DEFERRED;
        }
    }
    return BROWSER_DECLARED_MEDIA_CARD_UNAVAILABLE;
}

BrowserDeclaredMediaCard browser_engine_prepare_declared_media_card(
    BrowserEngine *engine)
{
    if (engine == NULL) return BROWSER_DECLARED_MEDIA_CARD_NONE;
    if (engine->state != BROWSER_ENGINE_ACTIVE
        || !engine->navigation_ready || !engine->navigation.page.loaded) {
        engine->declared_media_reason = "not-loaded";
        return BROWSER_DECLARED_MEDIA_CARD_NONE;
    }
    if (engine->declared_media_card_page
            == engine->navigation.page.instance_id
        && engine->navigation.page.document.declared_video_card_node
               == engine->declared_media_card
        && browser_engine_media_card_connected(
               engine, engine->declared_media_card))
        return BROWSER_DECLARED_MEDIA_CARD_INSTALLED;
    if (engine->navigation.page.document.declared_video_card_node
            == engine->declared_media_card) {
        engine->navigation.page.document.declared_video_card_node = NULL;
    }
    engine->declared_media_card = NULL;
    engine->declared_media_card_page = 0u;
    PocDocument *document = &engine->navigation.page.document;
    if (engine->declared_media_outcome_page
            == engine->navigation.page.instance_id
        && engine->declared_media_outcome_content_generation
               == document->content_generation
        && (engine->declared_media_outcome
                == BROWSER_DECLARED_MEDIA_CARD_NONE
            || engine->declared_media_outcome
                == BROWSER_DECLARED_MEDIA_CARD_UNAVAILABLE)) {
        return engine->declared_media_outcome;
    }
    /* A healthy page is considered too, but only when its parser kept a
       declaration (media_declared_video_keep_parsed/_closed: cheap evidence
       already paid for). Every other healthy page returns here without a
       walk, a deferral or an allocation. */
    bool degraded = browser_engine_has_script_degradation(&engine->navigation);
    if (!degraded && document->declared_video_cache == NULL) {
        engine->declared_media_reason = "no-declaration";
        engine->declared_media_recovery_page = 0u;
        return BROWSER_DECLARED_MEDIA_CARD_NONE;
    }
    if (script_runtime_has_pending_author_work(
            engine->navigation.page.runtime)) {
        const uint64_t generation = engine->navigation.page.instance_id;
        const size_t runtime_tick =
            engine->navigation.page.script_result.runtime_ticks;
        if (engine->declared_media_recovery_page != generation) {
            engine->declared_media_recovery_page = generation;
            engine->declared_media_recovery_first_runtime_tick = runtime_tick;
            /* Basic and media-card recovery inspect the same unsettled page.
               Let the first observer seed both clocks so an undeclared page
               does not pay two consecutive settle windows. A healthy page
               has no Basic recovery to seed: if it degrades later, that
               recovery's window starts then. */
            if (degraded
                && engine->basic_view_recovery_page != generation) {
                engine->basic_view_recovery_page = generation;
                engine->basic_view_recovery_first_runtime_tick = runtime_tick;
            }
        }
        size_t first_tick =
            engine->declared_media_recovery_first_runtime_tick;
        size_t settled_ticks = runtime_tick >= first_tick
            ? runtime_tick - first_tick : BROWSER_BLANK_READER_SETTLE_TICKS;
        /* A page that never goes quiet (timers, polling, a fetch that never
           ends) still gets its answer: the tick window is capped by
           BROWSER_MEDIA_CARD_SETTLE_CAP_US of wall time since commit. */
        if (settled_ticks < BROWSER_BLANK_READER_SETTLE_TICKS
            && !browser_engine_recovery_elapsed(
                   engine, BROWSER_MEDIA_CARD_SETTLE_CAP_US))
            return BROWSER_DECLARED_MEDIA_CARD_DEFERRED;
    }
    if (!browser_engine_recovery_wall_settled(engine))
        return BROWSER_DECLARED_MEDIA_CARD_DEFERRED;


    /* Discovery and resolved-thumbnail walks are deliberately last. During
       the settle window this function is called once per dirty frame, so
       even a cached first scan would be wasted work on a page whose author
       runtime may still recover. */
    /* A page that declares only its player page gets the card too: Play
       opens that page to play from (the embed hop). */
    const MediaDeclaredVideo *declared = media_declared_video_or_embed_cached(
        &engine->navigation.page.document);
    /* Degradation alone does not mean the page stopped: a page whose
       bundle loaded but some of whose chunks failed (dynamic_scripts_failed)
       still runs its application, timers and player. Only a degraded page
       with no pending author work left is treated as stopped: its laid-out
       author video may stand in for the card (activation reaches the
       native fallback) and its thumbnail image may be wrapped. A page
       still running is treated like a healthy one. */
    bool stopped = degraded && !script_runtime_has_pending_author_work(
        engine->navigation.page.runtime);
    if (declared == NULL) {
        engine->declared_media_reason = "no-declaration";
        engine->declared_media_outcome_page =
            engine->navigation.page.instance_id;
        engine->declared_media_outcome_content_generation =
            document->content_generation;
        engine->declared_media_outcome = BROWSER_DECLARED_MEDIA_CARD_NONE;
        return BROWSER_DECLARED_MEDIA_CARD_NONE;
    }
    /* Only our own edit can be undone. Wait for normal layout, with the
       same retry bound as a refused edit, even on a constantly dirty page. */
    if (engine->navigation.style_rebuild_required
        || script_runtime_has_pending_mutations(engine->navigation.page.runtime))
        return browser_engine_media_card_refused(engine);
    bool author_video = false;
    lxb_dom_node_t *anchor = browser_engine_find_declared_media_anchor(
        engine, declared, stopped, &author_video);
    if (author_video) {
        engine->declared_media_reason = "author-media";
        engine->declared_media_outcome_page =
            engine->navigation.page.instance_id;
        engine->declared_media_outcome_content_generation =
            document->content_generation;
        engine->declared_media_outcome = BROWSER_DECLARED_MEDIA_CARD_NONE;
        return BROWSER_DECLARED_MEDIA_CARD_NONE;
    }

    lxb_dom_node_t *body = document_body_node(document);
    if (body == NULL) {
        engine->declared_media_reason = "no-body";
        engine->declared_media_outcome_page =
            engine->navigation.page.instance_id;
        engine->declared_media_outcome_content_generation =
            document->content_generation;
        engine->declared_media_outcome = BROWSER_DECLARED_MEDIA_CARD_UNAVAILABLE;
        return BROWSER_DECLARED_MEDIA_CARD_UNAVAILABLE;
    }
    BudgetAllocationOwner previous = document_allocation_owner_enter(document);
    const char *tag = anchor == NULL ? "video" : "div";
    lxb_dom_element_t *element = lxb_dom_document_create_element(
        &document->html->dom_document, (const lxb_char_t *) tag,
        strlen(tag), NULL);
    lxb_dom_node_t *card = element == NULL ? NULL
        : lxb_dom_interface_node(element);
    bool okay = card != NULL
        && browser_engine_media_set_attribute(
               card, "data-tilefinch-declared-media-card",
               anchor == NULL ? "synthetic" : "thumbnail")
        && browser_engine_media_set_attribute(card, "role", "button")
        && browser_engine_media_set_attribute(
               card, "aria-label",
               declared->title[0] == '\0'
                   ? "Play declared video in Tilefinch"
                   : declared->title)
        && browser_engine_media_set_attribute(
               card, "title",
               declared->title[0] == '\0'
                   ? "Play video" : declared->title);
    if (okay && declared->duration[0] != '\0') {
        char clock[MEDIA_DECLARED_VIDEO_DURATION_CAPACITY];
        const char *duration = declared->duration;
        size_t digits = strspn(duration, "0123456789");
        /* Open Graph uses decimal seconds; don't print them as a raw
           number next to the title. Leave other authored labels alone. */
        if (digits != 0u && digits <= 8u && duration[digits] == '\0') {
            unsigned seconds = (unsigned) strtoul(duration, NULL, 10);
            if (seconds >= 3600u)
                snprintf(clock, sizeof(clock), "%u:%02u:%02u",
                         seconds / 3600u, seconds / 60u % 60u, seconds % 60u);
            else
                snprintf(clock, sizeof(clock), "%u:%02u",
                         seconds / 60u, seconds % 60u);
            duration = clock;
        }
        okay = browser_engine_media_set_attribute(
            card, "data-tilefinch-media-duration", duration);
    }
    if (okay && anchor == NULL) {
        /* The synthetic card has no author-supplied slot. Keep its poster
           proportional in a PSP-sized box, and put that box below any
           pinned page bar that would cover it at the top of the document. */
        const NavigationSession *navigation = &engine->navigation;
        int covered_top, covered_bottom;
        controller_page_obstructions(
            &navigation->page.layout, 0, navigation->viewport.css_width,
            navigation->viewport.css_height, &covered_top, &covered_bottom);
        const LayoutNodeBox *body_box = layout_box_for_node(
            &navigation->page.layout, body);
        if (body_box != NULL && body_box->y > 0)
            covered_top = covered_top > body_box->y
                ? covered_top - body_box->y : 0;
        char card_style[224];
        snprintf(card_style, sizeof(card_style),
                 "display:block;width:96%%;height:135px;max-height:50vh;"
                 "object-fit:contain;box-sizing:border-box;"
                 "margin:%dpx auto 8px;border:2px solid #547696;"
                 "border-radius:8px;background:#162431",
                 covered_top + 8);
        okay = browser_engine_media_set_attribute(card, "controls", "controls")
            && browser_engine_media_set_attribute(card, "style", card_style)
            && (declared->thumbnail_url[0] == '\0'
                || (!stopped && budget_remaining(document->budget)
                                     < BROWSER_MEDIA_CARD_POSTER_HEADROOM)
                || browser_engine_media_set_attribute(
                       card, "poster", declared->thumbnail_url));
        if (okay) okay = body->first_child == NULL
            ? lxb_dom_node_append_child(body, card) == LXB_DOM_EXCEPTION_OK
            : lxb_dom_node_insert_before_spec(
                  body, card, body->first_child) == LXB_DOM_EXCEPTION_OK;
    } else if (okay) {
        lxb_dom_node_t *parent = anchor->parent;
        okay = parent != NULL
            && browser_engine_media_set_attribute(
                card, "style",
                "display:inline-block;position:relative;max-width:100%;"
                "box-sizing:border-box;border:2px solid #547696;"
                "border-radius:8px;background:#162431")
            && lxb_dom_node_insert_before_spec(parent, card, anchor)
                   == LXB_DOM_EXCEPTION_OK
            && lxb_dom_node_append_child(card, anchor)
                   == LXB_DOM_EXCEPTION_OK;
    }
    if (!okay && card != NULL)
        browser_engine_remove_media_card(card, anchor);
    document_allocation_owner_leave(document, previous);
    if (!okay || !browser_engine_commit_media_card(engine, card, anchor))
        return browser_engine_media_card_refused(engine);
    engine->declared_media_reason = "installed";
    engine->declared_media_card = card;
    engine->declared_media_card_page = engine->navigation.page.instance_id;
    engine->declared_media_outcome_page = engine->navigation.page.instance_id;
    engine->declared_media_outcome_content_generation =
        document->content_generation;
    engine->declared_media_outcome = BROWSER_DECLARED_MEDIA_CARD_INSTALLED;
    return BROWSER_DECLARED_MEDIA_CARD_INSTALLED;
}

BrowserBlankReaderRecovery browser_engine_prepare_blank_reader_recovery(
    BrowserEngine *engine, ReaderDocumentAnalysis *analysis)
{
    if (analysis != NULL) *analysis = (ReaderDocumentAnalysis) {0};
    if (engine == NULL || engine->state != BROWSER_ENGINE_ACTIVE
        || !engine->navigation_ready
        || !browser_engine_page_is_visually_blank(engine)
        || !browser_engine_has_script_degradation(&engine->navigation)) {
        if (engine != NULL) engine->blank_reader_recovery_page = 0u;
        return BROWSER_BLANK_READER_RECOVERY_NONE;
    }
    if (script_runtime_has_pending_author_work(
            engine->navigation.page.runtime)) {
        const uint64_t generation = engine->navigation.page.instance_id;
        const size_t runtime_tick =
            engine->navigation.page.script_result.runtime_ticks;
        if (engine->blank_reader_recovery_page != generation) {
            engine->blank_reader_recovery_page = generation;
            engine->blank_reader_recovery_first_runtime_tick = runtime_tick;
        }
        const size_t first_tick =
            engine->blank_reader_recovery_first_runtime_tick;
        const size_t settled_ticks = runtime_tick >= first_tick
            ? runtime_tick - first_tick : BROWSER_BLANK_READER_SETTLE_TICKS;
        /* Give delayed hydration an ordinary bounded settle window. A
           permanent interval or self-scheduling animation must not suppress
           both semantic recovery and the native recovery surface forever. */
        if (settled_ticks < BROWSER_BLANK_READER_SETTLE_TICKS)
            return BROWSER_BLANK_READER_RECOVERY_DEFERRED;
    }
    /* Runtime ticks and elapsed wall time are independent settle evidence;
       accumulate them concurrently rather than making a recurring page wait
       one complete window and only then begin the other. */
    if (!browser_engine_recovery_wall_settled(engine))
        return BROWSER_BLANK_READER_RECOVERY_DEFERRED;
    engine->blank_reader_recovery_page = 0u;
    ReaderDocumentAnalysis *stored =
        &engine->navigation.page.reader_analysis;
    if (!stored->prepared
        && !script_runtime_node_handle_capacity_available(
               engine->navigation.page.runtime)) {
        if (analysis != NULL) {
            *analysis = (ReaderDocumentAnalysis) {
                .prepared = true, .bounded_out = true
            };
        }
        return BROWSER_BLANK_READER_RECOVERY_UNAVAILABLE;
    }
    if (!stored->prepared
        && !reader_document_prepare_complete_with_layout(
               &engine->navigation.page.document,
               &engine->navigation.page.stylesheet,
               &engine->navigation.page.layout, stored)) {
        return BROWSER_BLANK_READER_RECOVERY_UNAVAILABLE;
    }
    ReaderDocumentAnalysis prepared = *stored;
    if (prepared.bounded_out || prepared.extraction_truncated) {
        if (analysis != NULL) *analysis = prepared;
        /* Strict automatic recovery deliberately installed no tree. Do not
           let that analysis-only result suppress a later explicit Reader
           request, whose bounded/truncated presentation is still useful and
           visibly labeled as shortened. */
        *stored = (ReaderDocumentAnalysis) {0};
        return BROWSER_BLANK_READER_RECOVERY_UNAVAILABLE;
    }
    lxb_dom_node_t *reader_root = prepared.kind == READER_PAGE_RAW
        ? NULL : browser_engine_establish_reader_root(
              &engine->navigation.page, prepared.kind);
    bool available = reader_root != NULL;
    if (prepared.kind != READER_PAGE_RAW && reader_root == NULL) {
        (void) reader_document_discard_prepared_view(
            &engine->navigation.page.document, prepared.kind);
        *stored = (ReaderDocumentAnalysis) {0};
    }
    if (reader_root != NULL) {
        browser_engine_alias_reader_images(
            engine, &engine->navigation, reader_root,
            BROWSER_READER_ALIAS_PREPARE);
    }
    if (analysis != NULL) *analysis = prepared;
    return available ? BROWSER_BLANK_READER_RECOVERY_AVAILABLE
                     : BROWSER_BLANK_READER_RECOVERY_UNAVAILABLE;
}

static bool browser_engine_has_visible_action_target(
    const BrowserEngine *engine)
{
    if (engine == NULL || !engine->navigation.page.loaded) return false;
    const LayoutDocument *layout = &engine->navigation.page.layout;
    for (size_t i = 0; i < layout->link_count; i++) {
        const LinkRegion *link = &layout->links[i];
        if (link->node != NULL && link->width > 0 && link->height > 0)
            return true;
    }
    for (size_t i = 0; i < layout->control_count; i++) {
        const ControlRegion *control = &layout->controls[i];
        if (control->node != NULL
            && control->width > 0 && control->height > 0) return true;
    }
    return false;
}

bool browser_engine_page_memory_recovery_due(const BrowserEngine *engine)
{
    /* A page being replaced is not recovered: a navigation away from it
       (the embed hop retires its realm on purpose) is already pending, and
       a recovery sheet raised now would cover the page that commits. */
    if (browser_engine_navigation_pending(engine)) return false;
    if (browser_engine_page_script_memory_failed(engine)) return true;
    if (engine == NULL || engine->state != BROWSER_ENGINE_ACTIVE
        || !engine->navigation_ready || !engine->navigation.page.loaded
        || engine->navigation.page.runtime == NULL
        || (script_runtime_heap_rejections(engine->navigation.page.runtime)
                == 0u
            && navigation_page_late_compile_memory_refusals(
                   &engine->navigation.page) == 0u)) return false;
    /* A live realm refused heap, or a script that came after the page's
       content refused its compile: the page keeps its partly-run scripts
       unless it shows little, by the same predicate the Basic offer itself
       applies to a degraded page whose scripts were not stopped for
       memory. */
    return browser_engine_page_is_visually_blank(engine)
        || !browser_engine_has_visible_action_target(engine);
}

BrowserBasicViewRecovery browser_engine_prepare_basic_view_recovery(
    BrowserEngine *engine, ReaderDocumentAnalysis *analysis)
{
    if (analysis != NULL) *analysis = (ReaderDocumentAnalysis) {0};
    /* Refused or stopped for memory before the content was built (a later
       refusal is judged by the page's content below, like any degradation). */
    bool memory_limited = engine != NULL
        && (engine->navigation.page.script_memory_limited
            || engine->navigation.page.script_result.host_compile_memory_refusals
                   > navigation_page_late_compile_memory_refusals(
                         &engine->navigation.page));
    if (engine == NULL || engine->state != BROWSER_ENGINE_ACTIVE
        || !engine->navigation_ready
        || browser_engine_navigation_pending(engine)
        || !browser_engine_has_script_degradation(&engine->navigation)
        /* Only after the realm has stopped. An early compile failure in a
           live app can leave a painted but uninitialized shell. */
        || (memory_limited && engine->navigation.page.runtime == NULL
            && reader_layout_has_static_content(&engine->navigation.page.layout))
        || (!memory_limited && !browser_engine_page_is_visually_blank(engine)
            && browser_engine_has_visible_action_target(engine))) {
        if (engine != NULL) engine->basic_view_recovery_page = 0u;
        return BROWSER_BASIC_VIEW_RECOVERY_NONE;
    }
    ReaderDocumentAnalysis *stored =
        &engine->navigation.page.reader_analysis;
    if (stored->prepared && stored->kind == READER_PAGE_BASIC) {
        lxb_dom_node_t *root = browser_engine_resolve_reader_root(
            &engine->navigation.page, READER_PAGE_BASIC);
        if (analysis != NULL) *analysis = *stored;
        return root == NULL
            ? BROWSER_BASIC_VIEW_RECOVERY_UNAVAILABLE
            : BROWSER_BASIC_VIEW_RECOVERY_AVAILABLE;
    }
    if (stored->prepared && stored->kind != READER_PAGE_RAW) {
        if (analysis != NULL) *analysis = *stored;
        return BROWSER_BASIC_VIEW_RECOVERY_NONE;
    }
    if (script_runtime_has_pending_author_work(
            engine->navigation.page.runtime)) {
        const uint64_t generation = engine->navigation.page.instance_id;
        const size_t runtime_tick =
            engine->navigation.page.script_result.runtime_ticks;
        if (engine->basic_view_recovery_page != generation) {
            engine->basic_view_recovery_page = generation;
            engine->basic_view_recovery_first_runtime_tick = runtime_tick;
        }
        size_t first_tick =
            engine->basic_view_recovery_first_runtime_tick;
        size_t settled_ticks = runtime_tick >= first_tick
            ? runtime_tick - first_tick : BROWSER_BLANK_READER_SETTLE_TICKS;
        if (settled_ticks < BROWSER_BLANK_READER_SETTLE_TICKS)
            return BROWSER_BASIC_VIEW_RECOVERY_DEFERRED;
    }
    if (!browser_engine_recovery_wall_settled(engine))
        return BROWSER_BASIC_VIEW_RECOVERY_DEFERRED;
    engine->basic_view_recovery_page = 0u;
    if (!script_runtime_node_handle_capacity_available(
            engine->navigation.page.runtime)) {
        if (analysis != NULL) {
            *analysis = (ReaderDocumentAnalysis) {
                .prepared = true, .bounded_out = true
            };
        }
        return BROWSER_BASIC_VIEW_RECOVERY_UNAVAILABLE;
    }
    ReaderDocumentAnalysis prepared = {0};
    bool can_reclaim = browser_engine_basic_view_can_reclaim(engine);
    if (!(can_reclaim ? reader_document_prepare_basic_for_reclaim
                       : reader_document_prepare_basic_complete_with_layout)(
            &engine->navigation.page.document,
            &engine->navigation.page.stylesheet,
            script_runtime_has_pending_mutations(engine->navigation.page.runtime)
                ? NULL : &engine->navigation.page.layout, &prepared)) {
        if (analysis != NULL) *analysis = prepared;
        return BROWSER_BASIC_VIEW_RECOVERY_UNAVAILABLE;
    }
    prepared.script_shell = browser_engine_basic_script_shell(&prepared);
    if (analysis != NULL) *analysis = prepared;
    if (prepared.kind != READER_PAGE_BASIC || prepared.bounded_out) {
        return BROWSER_BASIC_VIEW_RECOVERY_UNAVAILABLE;
    }
    /* Offering Basic must not stop a live realm. Nor should a pressure-cut
       probe become the cached view used after the user's acceptance. */
    if (can_reclaim && prepared.extraction_truncated)
        return BROWSER_BASIC_VIEW_RECOVERY_AVAILABLE;
    lxb_dom_node_t *root = browser_engine_establish_reader_root(
        &engine->navigation.page, READER_PAGE_BASIC);
    if (root == NULL) {
        (void) reader_document_discard_prepared_view(
            &engine->navigation.page.document, READER_PAGE_BASIC);
        return BROWSER_BASIC_VIEW_RECOVERY_UNAVAILABLE;
    }
    *stored = prepared;
    browser_engine_alias_reader_images(
        engine, &engine->navigation, root,
        BROWSER_READER_ALIAS_PREPARE);
    return BROWSER_BASIC_VIEW_RECOVERY_AVAILABLE;
}

void browser_engine_set_reader_candidate_mode(BrowserEngine *engine,
                                              bool enabled)
{
    if (engine != NULL && engine->navigation_ready) {
        if (!enabled) engine->reader_view_owner = 0;
        navigation_set_reader_candidate_mode(&engine->navigation, enabled);
    }
}

bool browser_engine_reader_analysis(
    const BrowserEngine *engine, ReaderDocumentAnalysis *analysis)
{
    if (engine == NULL || analysis == NULL
        || !engine->navigation.page.reader_analysis.prepared) return false;
    *analysis = engine->navigation.page.reader_analysis;
    return true;
}

const char *browser_engine_declared_media_card_reason(
    const BrowserEngine *engine)
{
    return engine == NULL || engine->declared_media_reason == NULL
        ? "none" : engine->declared_media_reason;
}

static bool browser_engine_media_descends(lxb_dom_node_t *node,
                                          lxb_dom_node_t *scope)
{
    size_t depth = 0u;
    for (; node != NULL && depth++ < 64u; node = node->parent)
        if (node == scope) return true;
    return false;
}

/* The first focus target with area (controls, then links) that is `scope`
   itself (`exact`) or lies inside it. */
static lxb_dom_node_t *browser_engine_media_focus_inside(
    const LayoutDocument *layout, lxb_dom_node_t *scope, bool exact)
{
    for (size_t i = 0; i < layout->control_count; i++) {
        const ControlRegion *region = &layout->controls[i];
        if (region->node == NULL || region->width <= 0 || region->height <= 0)
            continue;
        if (exact ? region->node == scope
                  : browser_engine_media_descends(region->node, scope))
            return region->node;
    }
    if (exact) return NULL;
    for (size_t i = 0; i < layout->link_count; i++) {
        const LinkRegion *region = &layout->links[i];
        if (region->node == NULL || region->width <= 0 || region->height <= 0)
            continue;
        if (browser_engine_media_descends(region->node, scope))
            return region->node;
    }
    return NULL;
}

/* `media` itself when it is a focus target, else the first focus target of
   its nearest enclosing element that has one (its player's control). */
static lxb_dom_node_t *browser_engine_media_focus_for(
    const LayoutDocument *layout, lxb_dom_node_t *media, bool *player)
{
    *player = false;
    lxb_dom_node_t *own = browser_engine_media_focus_inside(
        layout, media, true);
    if (own != NULL) return own;
    size_t depth = 0u;
    for (lxb_dom_node_t *scope = media->parent;
         scope != NULL && scope->type == LXB_DOM_NODE_TYPE_ELEMENT
         && depth++ < 64u;
         scope = scope->parent) {
        if (browser_engine_media_node_name_is(scope, "body")
            || browser_engine_media_node_name_is(scope, "html")) break;
        lxb_dom_node_t *inside = browser_engine_media_focus_inside(
            layout, scope, false);
        if (inside != NULL) {
            *player = true;
            return inside;
        }
    }
    return NULL;
}

BrowserPageMediaTarget browser_engine_page_media_target(
    BrowserEngine *engine, lxb_dom_node_t **focus_target)
{
    if (focus_target != NULL) *focus_target = NULL;
    if (engine == NULL || engine->state != BROWSER_ENGINE_ACTIVE
        || !engine->navigation_ready || !engine->navigation.page.loaded)
        return BROWSER_PAGE_MEDIA_NONE;
    const PocDocument *document = &engine->navigation.page.document;
    const LayoutDocument *layout = &engine->navigation.page.layout;
    lxb_dom_node_t *target = document->declared_video_card_node == NULL
        ? NULL : browser_engine_media_focus_inside(
                     layout, document->declared_video_card_node, true);
    if (target != NULL) {
        if (focus_target != NULL) *focus_target = target;
        return BROWSER_PAGE_MEDIA_CARD;
    }
    /* The card gate's order: the first author media in document order
       that page media can open, else the first author media at all. */
    lxb_dom_node_t *root = document->html == NULL ? NULL
        : lxb_dom_interface_node(document->html);
    lxb_dom_node_t *openable = NULL, *element = NULL;
    size_t nodes = 0u;
    for (lxb_dom_node_t *node = root;
         node != NULL && openable == NULL && nodes++ < 16384u;
         node = browser_engine_media_walk_next(root, node)) {
        if (node->type != LXB_DOM_NODE_TYPE_ELEMENT
            || document_is_declared_video_card(document, node)
            || (!browser_engine_media_node_name_is(node, "video")
                && !browser_engine_media_node_name_is(node, "audio")))
            continue;
        if (browser_engine_author_media_openable(node)) openable = node;
        else if (element == NULL) element = node;
    }
    lxb_dom_node_t *media = openable != NULL ? openable : element;
    bool player = false;
    target = media == NULL ? NULL
        : browser_engine_media_focus_for(layout, media, &player);
    if (target == NULL) return BROWSER_PAGE_MEDIA_NONE;
    if (focus_target != NULL) *focus_target = target;
    if (openable != NULL)
        return player ? BROWSER_PAGE_MEDIA_AUTHOR_PLAYER
                      : BROWSER_PAGE_MEDIA_AUTHOR;
    return player ? BROWSER_PAGE_MEDIA_ELEMENT_PLAYER
                  : BROWSER_PAGE_MEDIA_ELEMENT;
}

bool browser_engine_focus_on_page_media(BrowserEngine *engine)
{
    if (engine == NULL || !engine->controller_ready
        || (engine->controller.focus_kind != CONTROLLER_FOCUS_CONTROL
            && engine->controller.focus_kind != CONTROLLER_FOCUS_LINK))
        return false;
    lxb_dom_node_t *focused = engine->controller.focus_node;
    if (focused == NULL) return false;
    /* An author media element builds the native media action itself
       (controller_build_media_action), whatever Play's first choice is. */
    if (engine->controller.focus_kind == CONTROLLER_FOCUS_CONTROL
        && (document_is_declared_video_card(
                &engine->navigation.page.document, focused)
            || browser_engine_media_node_name_is(focused, "video")
            || browser_engine_media_node_name_is(focused, "audio")))
        return true;
    lxb_dom_node_t *target = NULL;
    return browser_engine_page_media_target(engine, &target)
               != BROWSER_PAGE_MEDIA_NONE
        && target == focused;
}

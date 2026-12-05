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

static bool browser_engine_basic_focus_visible(const BrowserEngine *engine,
                                                int scroll);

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
        .focus_visible = browser_engine_basic_focus_visible(engine, entry->scroll_y),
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

static bool browser_engine_basic_focus_visible(const BrowserEngine *engine,
                                                int scroll)
{
    int y, height;
    return controller_focused_rect(&engine->controller, NULL, &y, NULL, &height)
        && (int64_t) y + height > scroll
        && y < (int64_t) scroll + engine->navigation.viewport.css_height;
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
        && engine->basic_position.generation == nav->generation
        && engine->basic_position.history_index == nav->history_index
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
    engine->basic_position.generation = nav->generation;
    engine->basic_position.history_index = nav->history_index;
    engine->basic_position.url = saved->url;
    engine->basic_position.view[!basic] = saved->source;
    engine->basic_position.arrival =
        browser_engine_basic_current_position(engine, entry);
}

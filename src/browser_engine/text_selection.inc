/* The native picker works on the active presentation's retained text.
   Walk only as the cursor moves, without copying the DOM or indexing all
   page words. Ignore fixed bars, form values, shadows and clipped scrollers. */
static bool selection_run(const LayoutDocument *layout, size_t at, int width)
{
    const DrawCommand *c = &layout->commands[at];
    return c->type == DRAW_TEXT && c->text && c->text_length && c->text_length <= 4096
        && c->opacity_scale && c->width > 0 && c->height > 0 && c->x < width
        && (int64_t)c->x + c->width > 0 && (int64_t)c->y + c->height > 0
        && !draw_command_is_text_shadow(c) && !draw_command_text_find_excluded(c)
        && !(c->radius & LAYOUT_TEXT_CONTROL)
        && (!layout->command_flags || !(layout->command_flags[at] &
            (LAYOUT_COMMAND_UNTILED | LAYOUT_COMMAND_DYNAMIC_OVERFLOW)));
}

bool browser_engine_link_label(const BrowserEngine *engine,
                               const BrowserPageTarget *target, PageHeading *label)
{
    if (!label || !current_link(engine, target)) return false;
    return outline_label(target_link(engine, target->index)->node, label);
}

bool browser_engine_context_target(const BrowserEngine *e, bool pointing, int x, int y,
                                   BrowserPageTarget *out)
{
    if (!out || !browser_engine_input_ready(e) || browser_engine_navigation_pending(e))
        return false;
    const BrowserController *c = &e->controller;
    const LayoutDocument *layout = &e->navigation.page.layout;
    size_t at = c->focus_index;
    ControllerFocusKind kind = pointing ? controller_inspect_at(c, x, y, &at) : c->focus_kind;
    if (kind == CONTROLLER_FOCUS_LINK) return link_token(e, pointing ? at + 1 : 0, out);
    uint64_t doc = browser_engine_document_id(e);
    if (kind == CONTROLLER_FOCUS_CONTROL && at < layout->control_count) {
        const ControlRegion *control = &layout->controls[at];
        ControllerTextInputInfo info;
        if (!controller_control_input_info(control, &info) || !info.editable
            || !info.voice_allowed) return false;
        *out = (BrowserPageTarget){doc, e->navigation.incremental_relayouts,
            (uintptr_t)control->node, at, BROWSER_TARGET_FIELD};
        return true;
    }
    if (!pointing || kind == CONTROLLER_FOCUS_CONTROL) return false;
    const NavigationEntry *entry = navigation_current(&e->navigation);
    if (!entry) return false;
    int left = viewport_device_to_css(&layout->viewport, x);
    int64_t top = (int64_t)viewport_device_to_css(&layout->viewport, y) + entry->scroll_y;
    for (size_t i = layout->count; i-- > 0;) {
        const DrawCommand *cmd = &layout->commands[i];
        if (cmd->type != DRAW_TEXT || top < cmd->y || top - cmd->y >= cmd->height
            || left < cmd->x || (int64_t)left - cmd->x >= cmd->width
            || !selection_run(layout, i, layout->viewport.css_width)) continue;
        *out = (BrowserPageTarget){doc, layout->text_fingerprint,
            (uintptr_t)cmd->text, i, BROWSER_TARGET_TEXT};
        return true;
    }
    return false;
}

static bool selection_space(const char *p, size_t n)
{
    return (unsigned char)*p <= 32 || (n == 2 && !memcmp(p, "\xc2\xa0", 2));
}

/* Find the next whole word or single character cluster, in either
   direction. Always walk UTF-8 forward, even when finding a predecessor. */
static bool selection_unit(const DrawCommand *c, unsigned at, unsigned boundary,
                           bool forward, bool fine, SelectionUnit *out)
{
    bool have = false;
    for (unsigned i = forward ? boundary : 0; i < c->text_length;) {
        unsigned first = i;
        size_t len = layout_text_cluster_length(c->text + i, c->text_length - i);
        if (!len) break;
        i += (unsigned)len;
        if (selection_space(c->text + first, len)) continue;
        if (!forward && first >= boundary) break;
        while (!fine && i < c->text_length && (forward || i < boundary)) {
            len = layout_text_cluster_length(c->text + i, c->text_length - i);
            if (!len || selection_space(c->text + i, len)) break;
            i += (unsigned)len;
        }
        *out = (SelectionUnit){at, first, i};
        have = true;
        if (forward) break;
    }
    return have;
}

static int selection_advance(const LayoutDocument *layout, const DrawCommand *c, unsigned n)
{
    if (!n) return 0;
    if (n == c->text_length) return c->width;
    DrawTextFace face = draw_command_text_face(layout, c);
    int fixed = font_text_width_for_family_at_size_fixed_mode(face.face, face.metric_family,
        c->text, n, draw_command_text_font_size_fixed(c), face.synthetic_bold,
        face.bold_face, !draw_command_text_kerning_none(c));
    if (fixed < 0) return (int)((int64_t)c->width * n / c->text_length);
    int spacing = draw_command_text_letter_spacing_fixed(c);
    int64_t advance = fixed;
    if (spacing) for (unsigned i = 0; i < n; i++)
        if (((unsigned char)c->text[i] & 192) != 128) advance += spacing;
    advance = (advance + 32) / 64;
    return advance < 0 ? 0 : advance > c->width ? c->width : (int)advance;
}

static bool selection_rect(PageSelection *s, const ViewportContext *vp,
                           int x, int y, int width, int height)
{
    int64_t r = (int64_t)x + width, b = (int64_t)y + height - s->preview.scroll;
    if (r <= 0 || x >= vp->css_width || b <= 0 || (int64_t)y - s->preview.scroll >= vp->css_height)
        return true;
    if (s->preview.count == PAGE_SELECTION_RECTS) return false;
    int left = viewport_css_to_device(vp, x < 0 ? 0 : x);
    int top = viewport_css_to_device(vp, y < s->preview.scroll ? 0 : y - s->preview.scroll);
    int right = viewport_css_to_device(vp, r > vp->css_width ? vp->css_width : (int)r);
    int bottom = viewport_css_to_device(vp, b > vp->css_height ? vp->css_height : (int)b);
    s->preview.rects[s->preview.count++] = (TilefinchRect){left, top, right > left ? right-left : 1,
                                         bottom > top ? bottom-top : 1};
    return true;
}

static bool selection_span(PageSelection *s, const NavigationSession *nav, SelectionUnit u)
{
    const LayoutDocument *layout = &nav->page.layout;
    const DrawCommand *c = &layout->commands[u.run];
    if (layout_bidi_command_for_index(layout, u.run)) {
        PageFindMatch range = {.start = {u.run, u.first}, .end = {u.run, u.end}};
        PageFindIndex one = {.matches = &range, .match_count = 1};
        PageFindRect rects[PAGE_FIND_RECT_LIMIT];
        size_t n = page_find_match_rects(&one, layout, 0, rects, PAGE_FIND_RECT_LIMIT);
        for (size_t i = 0; i < n; i++)
            if (!selection_rect(s, &nav->viewport, rects[i].x, rects[i].y,
                                rects[i].width, rects[i].height)) return false;
        return n != 0;
    }
    int a = selection_advance(layout, c, u.first);
    int b = selection_advance(layout, c, u.end);
    int x = c->x + (draw_command_text_rtl(c) ? c->width - b : a);
    return selection_rect(s, &nav->viewport, x, c->y, b - a, c->height);
}

static bool selection_build(const NavigationSession *nav, PageSelection *s)
{
    SelectionUnit a = s->preview.extending ? s->anchor : s->cursor, b = s->cursor;
    if (b.run < a.run || (b.run == a.run && b.first < a.first)) {
        SelectionUnit tmp = a; a = b; b = tmp;
    }
    if (b.run - a.run > 256) return false;
    const LayoutDocument *layout = &nav->page.layout;
    const DrawCommand *tip = &layout->commands[s->cursor.run];
    int top = outline_header(layout, s->preview.scroll);
    int room = nav->viewport.css_height;
    if ((int64_t)tip->y + tip->height > (int64_t)s->preview.scroll + room
        || tip->y < (int64_t)s->preview.scroll + top) {
        int max = viewport_max_scroll_css(&nav->viewport, layout->height);
        int target = tip->y - room/2;
        s->preview.scroll = target < 0 ? 0 : target > max ? max : target;
    }
    s->preview.tip_y = viewport_css_to_device(&nav->viewport, tip->y - s->preview.scroll);
    s->preview.count = 0;
    size_t used = 0;
    bool space = false;
    const DrawCommand *previous = NULL;
    for (unsigned i = a.run; i <= b.run; i++) {
        const DrawCommand *c = &layout->commands[i];
        if (!selection_run(layout, i, nav->viewport.css_width)) {
            if (c->type == DRAW_TEXT && (c->radius & LAYOUT_TEXT_CONTROL)) space = true;
            continue;
        }
        unsigned first = i == a.run ? a.first : 0;
        unsigned end = i == b.run ? b.end : c->text_length;
        if (end > c->text_length || first >= end) return false;
        /* Independent boxes (for instance adjacent navigation and article
           blocks) can have no authored whitespace. Keep inline fragments
           joined and do not invent spaces at ordinary soft wraps. */
        space |= draw_command_text_find_space_before(c) || draw_command_text_find_block_start(c)
            || (previous && llabs((int64_t)c->y - previous->y)
                 > (int64_t)c->height + previous->height);
        previous = c;
        for (unsigned j = first; j < end;) {
            size_t n = end - j >= 2 && !memcmp(c->text + j, "\xc2\xa0", 2) ? 2 : 1;
            if (selection_space(c->text+j, n)) { space = true; j += (unsigned)n; continue; }
            if (space && used) {
                if (used == PAGE_SELECTION_BYTES) return false;
                s->preview.text[used++] = ' ';
            }
            space = false;
            if (used == PAGE_SELECTION_BYTES) return false;
            s->preview.text[used++] = c->text[j++];
        }
        if (!selection_span(s, nav, (SelectionUnit){i, first, end})) return false;
    }
    s->preview.text[used] = 0;
    return used && s->preview.count;
}

static bool selection_valid_unit(const NavigationSession *nav, SelectionUnit u)
{
    const LayoutDocument *layout = &nav->page.layout;
    return u.run < layout->count && u.first < u.end
        && selection_run(layout, u.run, nav->viewport.css_width)
        && u.end <= layout->commands[u.run].text_length;
}

bool browser_engine_selection_current(const BrowserEngine *e, const PageSelection *s)
{
    return s && s->owner && browser_engine_input_ready(e) && !browser_engine_navigation_pending(e)
        && s->owner == e->navigation.page.instance_id
        && s->generation == e->navigation.incremental_relayouts
        && s->fingerprint == e->navigation.page.layout.text_fingerprint
        && selection_valid_unit(&e->navigation, s->cursor)
        && (!s->preview.extending || selection_valid_unit(&e->navigation, s->anchor));
}

bool browser_engine_selection_begin(BrowserEngine *e, PageSelection *s, int x, int y)
{
    if (!s || !browser_engine_input_ready(e) || browser_engine_navigation_pending(e)
        || !browser_engine_settle_bounded_layout(e)) return false;
    NavigationSession *nav = &e->navigation;
    const NavigationEntry *entry = navigation_current(nav);
    if (!entry) return false;
    const LayoutDocument *layout = &nav->page.layout;
    memset(s, 0, sizeof(*s));
    s->preview.start_scroll = s->preview.scroll = entry->scroll_y;
    int64_t best = INT64_MAX;
    int left = viewport_device_to_css(&nav->viewport, x);
    int top = outline_header(layout, s->preview.scroll);
    int desired = viewport_device_to_css(&nav->viewport, y);
    if (desired < top) desired = top;
    for (size_t i = 0; i < layout->count; i++) {
        const DrawCommand *c = &layout->commands[i];
        int64_t dy = (int64_t)c->y - s->preview.scroll;
        if (dy < top || dy >= nav->viewport.css_height
            || !selection_run(layout, i, nav->viewport.css_width)) continue;
        int64_t dx = left < c->x ? (int64_t)c->x - left : left - (int64_t)c->x - c->width;
        /* A pointer near the bottom of a line can be closer to the next
           line's top. Prefer the actual hit, in paint order like the hold. */
        bool hit = desired >= dy && desired - dy < c->height
            && left >= c->x && (int64_t)left - c->x < c->width;
        int64_t score = hit ? 0 : 1 + llabs(dy - desired) * 4 + (dx > 0 ? dx : 0);
        SelectionUnit first;
        if ((hit || score < best) && selection_unit(c, (unsigned)i, 0, true, false, &first)) {
            best = score;
            s->cursor = first;
        }
    }
    if (best == INT64_MAX) return false;
    const DrawCommand *c = &layout->commands[s->cursor.run];
    SelectionUnit next;
    for (unsigned i = 0; i < 128 && left > c->x + selection_advance(layout, c, s->cursor.end)
         && selection_unit(c, s->cursor.run, s->cursor.end, true, false, &next); i++)
        s->cursor = next;
    if (!selection_build(nav, s)) return false;
    s->generation = nav->incremental_relayouts;
    s->fingerprint = layout->text_fingerprint;
    s->owner = nav->page.instance_id;
    return true;
}

bool browser_engine_selection_move(BrowserEngine *e, PageSelection *s, PageSelectionMove move)
{
    if (!browser_engine_selection_current(e, s)) return false;
    s->preview.limit = false;
    if (move == SELECT_ANCHOR) {
        s->anchor = s->cursor;
        s->preview.extending = true;
        return true;
    }
    NavigationSession *nav = &e->navigation;
    const LayoutDocument *layout = &nav->page.layout;
    bool forward = move == SELECT_NEXT_WORD || move == SELECT_LINE_DOWN || move == SELECT_NEXT_LETTER;
    bool fine = move == SELECT_NEXT_LETTER || move == SELECT_PREVIOUS_LETTER;
    bool line = move == SELECT_LINE_DOWN || move == SELECT_LINE_UP;
    SelectionUnit old = s->cursor;
    int original = s->preview.scroll;
    const DrawCommand *origin = &layout->commands[old.run];
    unsigned boundary = forward ? old.end : old.first;
    /* Enter character mode at the indicated edge of a whole word. When
       shrinking the anchor word, step back over one complete cluster. */
    if (fine && (!s->preview.extending || (!forward && old.first == s->anchor.first
        && old.run == s->anchor.run))) {
        SelectionUnit last;
        if (selection_unit(origin, old.run, old.end, false, true, &last)
            && last.first > old.first) {
            if (s->preview.extending) boundary = last.first;
            else {
                s->cursor = last;
                if (!forward && !selection_unit(origin, old.run, old.first, true, true,
                                                 &s->cursor)) return false;
                return selection_build(nav, s);
            }
        }
    }
    for (int i = (int)old.run; i >= 0 && (size_t)i < layout->count; i += forward ? 1 : -1) {
        if (!selection_run(layout, (size_t)i, nav->viewport.css_width)) continue;
        const DrawCommand *c = &layout->commands[i];
        if (line && llabs((int64_t)c->y - origin->y) < (origin->height + 1)/2) continue;
        unsigned pos = (unsigned)i == old.run ? boundary : forward ? 0 : c->text_length;
        if (!selection_unit(c, (unsigned)i, pos, forward, fine, &s->cursor)) continue;
        if (!selection_build(nav, s)) {
            s->cursor = old;
            s->preview.scroll = original;
            s->preview.limit = true;
            return selection_build(nav, s);
        }
        return true;
    }
    return true;
}

bool browser_engine_selection_render(BrowserEngine *e, const PageSelection *s)
{
#ifdef TILEFINCH_LIBRARY_DISPLAY
    if (e != NULL && e->frame_held) return false;
#endif
    /* Never call navigation_set_scroll for a temporary selection preview:
       the page could react to the scroll or start a lazy image update. */
    return browser_engine_selection_current(e, s) && e->render_ready
        && !e->render.preparation_polling
        && (e->render_relayout_generation == e->navigation.incremental_relayouts
            || browser_engine_apply_layout_damage(e))
        && tile_cache_render_frame(&e->render, s->preview.scroll, e->config.device.framebuffer_width,
                                   e->config.device.framebuffer_height, NULL);
}

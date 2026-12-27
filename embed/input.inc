#ifdef TILEFINCH_LIBRARY
_Static_assert(DOCUMENT_CONTROL_VALUE_LIMIT == TILEFINCH_FIELD_BYTE_LIMIT, "SDK field limit mismatch");
#endif

bool tilefinch_view_select(TilefinchView *v, size_t anchor, size_t caret)
{
    return active(v) && !v->input.composing &&
           browser_engine_select_text(v->engine, anchor, caret);
}

bool tilefinch_view_copy_selection(TilefinchView *v, char *output, size_t capacity)
{
    ControllerTextInputInfo field;
    if (!output || !capacity) return false;
    *output = 0;
    return active(v) && browser_engine_text_input_info(v->engine, &field) &&
           field.voice_allowed &&
           browser_engine_selected_text(v->engine, output, capacity);
}

static bool field_edited(TilefinchView *v, bool edited)
{
    if (edited) (void)browser_engine_schedule_page_paint(v->engine, true, true);
    return edited;
}

/* Text an editable field refused is text it has no room for. */
static bool field_inserted(TilefinchView *v, const char *text, size_t length, bool inserted)
{
    ControllerTextInputInfo field;
    if (!inserted && active(v) && text && !memchr(text, 0, length) &&
        tilefinch_utf8_valid((const unsigned char *)text, length) &&
        browser_engine_text_input_info(v->engine, &field) && field.editable)
        return view_failure(v, TILEFINCH_OPERATION_VIEW, TILEFINCH_FAILURE_LIMIT,
                            "the field cannot hold the text");
    return field_edited(v, inserted);
}

bool tilefinch_view_begin_composition(TilefinchView *v)
{
    ControllerTextInputInfo field;
    if (!active(v) || draft_waiting(v) || v->input.composing ||
        !browser_engine_text_input_info(v->engine, &field)) return false;
    /* The commit belongs to this field alone. */
    v->input.edit_focus = browser_engine_controller_view(v->engine)->focus_serial;
    v->input.edit_doc = browser_engine_document_id(v->engine);
    v->input.composing = true;
    return true;
}

bool tilefinch_view_end_composition(TilefinchView *v, const char *commit, size_t length)
{
    if (!active(v) || !v->input.composing) return false;
    v->input.composing = false;
    if (!commit) return !length;
    const BrowserController *c = browser_engine_controller_view(v->engine);
    return !draft_waiting(v) && c && c->focus_serial == v->input.edit_focus &&
           browser_engine_document_id(v->engine) == v->input.edit_doc &&
           field_inserted(v, commit, length,
                          browser_engine_insert_composed(v->engine, commit, length));
}

bool tilefinch_view_key(TilefinchView *v, TilefinchKey key, bool shift)
{
    if (!active(v)) return false;
    if (key == TILEFINCH_KEY_ESCAPE)
        return v->input.composing ? tilefinch_view_end_composition(v, NULL, 0) : tilefinch_view_cancel(v);
    if (draft_waiting(v) || v->input.composing) return false;
    if (key == TILEFINCH_KEY_ENTER) return tilefinch_view_activate(v);
    if (key == TILEFINCH_KEY_TAB) return tilefinch_view_focus(v, !shift);
    if (key == TILEFINCH_KEY_BACKSPACE) return tilefinch_view_backspace(v);
    tilefinch_view_note_user_input(v);
    ControllerTextInputInfo field;
    ControllerCaretMove move =
        key == TILEFINCH_KEY_LEFT ? CONTROLLER_CARET_LEFT :
        key == TILEFINCH_KEY_RIGHT ? CONTROLLER_CARET_RIGHT :
        key == TILEFINCH_KEY_HOME ? CONTROLLER_CARET_START :
        key == TILEFINCH_KEY_END ? CONTROLLER_CARET_END : CONTROLLER_CARET_ALL;
    if ((key == TILEFINCH_KEY_DELETE || key == TILEFINCH_KEY_SELECT_ALL ||
         move != CONTROLLER_CARET_ALL) &&
        browser_engine_text_input_info(v->engine, &field)) {
        if (key == TILEFINCH_KEY_DELETE)
            return field_edited(v, browser_engine_delete_forward(v->engine));
        return browser_engine_move_caret(v->engine, move, shift);
    }
    bool handled;
    if (key >= TILEFINCH_KEY_UP && key <= TILEFINCH_KEY_RIGHT)
        handled = tilefinch_dispatch_page_input(v->engine, (TilefinchPageInput){
            .kind = TILEFINCH_INPUT_ARROW,
            .direction = (TilefinchDirection)(key - TILEFINCH_KEY_UP)}, NULL, NULL);
    else if (key == TILEFINCH_KEY_PAGE_UP || key == TILEFINCH_KEY_PAGE_DOWN)
        handled = browser_engine_scroll_page(v->engine, key == TILEFINCH_KEY_PAGE_UP ? -1 : 1);
    else if (key == TILEFINCH_KEY_HOME || key == TILEFINCH_KEY_END)
        handled = browser_engine_scroll_to_edge(v->engine, key == TILEFINCH_KEY_END);
    else return false;
    if (handled) (void)browser_engine_schedule_page_paint(v->engine, true, true);
    return handled;
}

bool tilefinch_view_contact(TilefinchView *v, uint64_t id, TilefinchPointer phase, int x, int y)
{
#ifdef TILEFINCH_MULTITOUCH
    if (!active(v) || (unsigned)phase > TILEFINCH_POINTER_CANCEL ||
        !browser_engine_config(v->engine)->javascript.multitouch) return false;
    uint64_t doc = browser_engine_document_id(v->engine);
    if (v->input.contacts.document != doc) v->input.contacts.mask = 0;
    unsigned slot = 0;
    while (slot < TILEFINCH_MAX_CONTACTS &&
           (!(v->input.contacts.mask & (1u << slot)) || v->input.contacts.ids[slot] != id)) ++slot;
    bool inside = x >= 0 && x < v->display.width && y >= 0 && y < v->display.height;
    if (phase == TILEFINCH_POINTER_DOWN) {
        if (!inside || !doc || slot < TILEFINCH_MAX_CONTACTS || request_blocks_input(v) ||
            (v->input.contacts.mask && v->input.contacts.scrolling)) return false;
        if (!v->input.contacts.mask) {
            memset(&v->input.contacts, 0, sizeof(v->input.contacts));
            v->input.contacts.document = doc;
            v->input.contacts.x = x;
            v->input.contacts.y = y;
            slot = 0;
        } else {
            /* Never promote a secondary contact while the gesture is live. */
            slot = 1;
            while (slot < TILEFINCH_MAX_CONTACTS && (v->input.contacts.mask & (1u << slot))) ++slot;
            if (slot == TILEFINCH_MAX_CONTACTS) return false;
            v->input.contacts.multi = true;
        }
        tilefinch_view_note_user_input(v);
        v->input.contacts.ids[slot] = id;
        v->input.contacts.mask |= 1u << slot;
    } else if (slot == TILEFINCH_MAX_CONTACTS) return false;
    if (phase == TILEFINCH_POINTER_CANCEL) { x = v->input.contacts.x; y = v->input.contacts.y; }
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (x >= v->display.width) x = v->display.width - 1;
    if (y >= v->display.height) y = v->display.height - 1;
    int dy = v->input.contacts.y - y;
    if (abs(v->input.contacts.x - x) > 5 || abs(dy) > 5) v->input.contacts.moved = true;
    if (phase == TILEFINCH_POINTER_UP || phase == TILEFINCH_POINTER_CANCEL)
        v->input.contacts.mask &= ~(1u << slot);
    if (!v->input.contacts.scrolling) {
        bool tap = phase == TILEFINCH_POINTER_UP && inside && !v->input.contacts.multi &&
                   !v->input.contacts.moved && !v->input.contacts.claimed;
        bool claimed = false, fire = false;
        if (!browser_engine_contact(v->engine, slot + 2, (ControllerPointerPhase)(phase+1),
                                    x, y, tap, &claimed, &fire)) {
            v->input.contacts.mask = 0;
            return false;
        }
        if (doc != browser_engine_document_id(v->engine)) return true;
        v->input.contacts.claimed |= claimed;
        if (fire) return activate(v);
        (void)browser_engine_schedule_page_paint(v->engine, true, true);
        if (v->input.contacts.multi || v->input.contacts.claimed || abs(dy) <= 5 ||
            phase == TILEFINCH_POINTER_CANCEL) return true;
        if (phase == TILEFINCH_POINTER_MOVE)
            (void)browser_engine_contact(v->engine, 2, CONTROLLER_POINTER_CANCEL,
                                         x, y, false, &claimed, &fire);
        v->input.contacts.scrolling = true;
    }
    v->input.contacts.y = y;
    if (dy && phase != TILEFINCH_POINTER_CANCEL)
        (void)tilefinch_view_scroll(v, dy);
    return true;
#else
    (void)v; (void)id; (void)phase; (void)x; (void)y;
    return false;
#endif
}

void tilefinch_view_cancel_contacts(TilefinchView *v)
{
#ifdef TILEFINCH_MULTITOUCH
    if (!active(v)) return;
    for (unsigned i = 0; i < TILEFINCH_MAX_CONTACTS; ++i)
        if (v->input.contacts.mask & (1u << i))
            (void)tilefinch_view_contact(v, v->input.contacts.ids[i], TILEFINCH_POINTER_CANCEL, 0, 0);
#else
    (void)v;
#endif
}

void tilefinch_view_cancel_input(TilefinchView *v)
{
    if (!active(v)) return;
    tilefinch_view_cancel_contacts(v);
    v->input.touch_down = v->input.dragging = false;
    if (v->input.pointer_doc) (void)tilefinch_view_pointer(v, TILEFINCH_POINTER_CANCEL, 0, 0);
}

bool tilefinch_view_touch(TilefinchView *v, TilefinchPointer phase, int x, int y)
{
    if (!active(v) || (unsigned)phase > TILEFINCH_POINTER_CANCEL) return false;
    uint64_t doc = browser_engine_document_id(v->engine);
    if (v->input.touch_doc != doc) v->input.touch_down = v->input.dragging = false;
    if (phase == TILEFINCH_POINTER_DOWN) {
        if (v->input.touch_down || !tilefinch_view_pointer(v, phase, x, y)) return false;
        v->input.touch_down = true;
        v->input.dragging = false;
        v->input.touch_doc = doc;
        v->input.touch_y = y;
        return true;
    }
    if (!v->input.touch_down) return false;
    if (phase != TILEFINCH_POINTER_MOVE) v->input.touch_down = false;
    if (phase == TILEFINCH_POINTER_CANCEL)
        return v->input.dragging || tilefinch_view_pointer(v, phase, 0, 0);
    int clamped = y < 0 ? 0 : y >= v->display.height ? v->display.height - 1 : y;
    int dy = v->input.touch_y - clamped;
    if (!v->input.dragging && (dy < -5 || dy > 5)) {
        (void)tilefinch_view_pointer(v, TILEFINCH_POINTER_CANCEL, 0, 0);
        v->input.dragging = true;
    }
    if (!v->input.dragging) return tilefinch_view_pointer(v, phase, x, y);
    v->input.touch_y = clamped;
    if (dy) (void)tilefinch_view_scroll(v, dy);
    return true;
}

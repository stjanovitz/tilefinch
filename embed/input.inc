/* Never retain form contents. Offsets belong to one focus generation. */
enum { FIELD_CAP = CONTROLLER_EDIT_LIMIT + 1 };
#ifdef TILEFINCH_LIBRARY
_Static_assert(CONTROLLER_EDIT_LIMIT == TILEFINCH_FIELD_BYTE_LIMIT, "SDK field limit mismatch");
#endif

static bool editing(TilefinchView *v)
{
    if (!v->editing) return false;
    const BrowserController *c = browser_engine_controller_view(v->engine);
    if (!c || c->focus_serial != v->edit_focus ||
        browser_engine_document_id(v->engine) != v->edit_doc)
        v->editing = false;
    return v->editing;
}

static bool boundary(const char *value, size_t length, size_t pos)
{
    return pos <= length && ((unsigned char)value[pos] & 0xc0) != 0x80;
}

static size_t adjacent(const char *s, size_t n, size_t at, bool left)
{
    if (left && at) { do --at; while (!boundary(s, n, at)); }
    if (!left && at < n) { do ++at; while (!boundary(s, n, at)); }
    return at;
}

bool tilefinch_view_select(TilefinchView *v, size_t anchor, size_t caret)
{
    char field[FIELD_CAP];
    size_t n;
    if (!active(v) || v->composing ||
        !browser_engine_text_value(v->engine, field, sizeof(field), &n) ||
        !boundary(field, n, anchor) || !boundary(field, n, caret)) return false;
    v->edit_focus = browser_engine_controller_view(v->engine)->focus_serial;
    v->edit_doc = browser_engine_document_id(v->engine);
    v->editing = true;
    v->anchor = anchor;
    v->caret = caret;
    return true;
}

static bool range(TilefinchView *v, char *field, size_t *n, size_t *lo, size_t *hi)
{
    if (!editing(v) || !browser_engine_text_value(v->engine, field, FIELD_CAP, n)) return false;
    *lo = v->anchor < v->caret ? v->anchor : v->caret;
    *hi = v->anchor < v->caret ? v->caret : v->anchor;
    return boundary(field, *n, *lo) && boundary(field, *n, *hi);
}

bool tilefinch_view_copy_selection(TilefinchView *v, char *output, size_t capacity)
{
    ControllerTextInputInfo field;
    char value[FIELD_CAP];
    size_t n, lo, hi;
    if (!output || !capacity) return false;
    *output = 0;
    if (!active(v) || !browser_engine_text_input_info(v->engine, &field) ||
        !field.voice_allowed || !range(v, value, &n, &lo, &hi) ||
        lo == hi || hi - lo >= capacity) return false;
    memcpy(output, value + lo, hi - lo);
    output[hi - lo] = 0;
    return true;
}

static bool splice_field(TilefinchView *v, const char *text, size_t length, bool composition)
{
    char value[FIELD_CAP];
    size_t n, lo, hi;
    if (draft_waiting(v) || !text || !range(v, value, &n, &lo, &hi)) return false;
    if (length > FIELD_CAP - 1 - (n - (hi - lo)))
        return view_failure(v, TILEFINCH_OPERATION_VIEW, TILEFINCH_FAILURE_LIMIT,
                            "edit exceeds the field byte limit");
    if (memchr(text, 0, length) || !tilefinch_utf8_valid((const unsigned char *)text, length))
        return false;
    memmove(value + lo + length, value + hi, n - hi + 1);
    memcpy(value + lo, text, length);
    if (!browser_engine_edit_text(v->engine, value, n - (hi - lo) + length,
                                  text, length, composition)) return false;
    if (editing(v)) v->caret = v->anchor = lo + length;
    (void)browser_engine_schedule_page_paint(v->engine, true, true);
    return true;
}

static bool erase_field(TilefinchView *v, bool back)
{
    char value[FIELD_CAP];
    size_t n, lo, hi;
    if (!range(v, value, &n, &lo, &hi)) return false;
    if (lo == hi) v->anchor = adjacent(value, n, lo, back);
    return v->anchor != v->caret && splice_field(v, "", 0, false);
}

bool tilefinch_view_begin_composition(TilefinchView *v)
{
    char value[FIELD_CAP];
    size_t n;
    if (!active(v) || draft_waiting(v) || v->composing) return false;
    if (!editing(v) && (!browser_engine_text_value(v->engine, value, sizeof(value), &n)
        || !tilefinch_view_select(v, n, n))) return false;
    v->composing = true;
    return true;
}

bool tilefinch_view_end_composition(TilefinchView *v, const char *commit, size_t length)
{
    if (!active(v) || !v->composing) return false;
    v->composing = false;
    return commit ? splice_field(v, commit, length, true) : !length;
}

bool tilefinch_view_key(TilefinchView *v, TilefinchKey key, bool shift)
{
    if (!active(v)) return false;
    if (key == TILEFINCH_KEY_ESCAPE)
        return v->composing ? tilefinch_view_end_composition(v, NULL, 0) : tilefinch_view_cancel(v);
    if (draft_waiting(v) || v->composing) return false;
    if (key == TILEFINCH_KEY_ENTER) return tilefinch_view_activate(v);
    if (key == TILEFINCH_KEY_TAB) return tilefinch_view_focus(v, !shift);
    if (key == TILEFINCH_KEY_BACKSPACE) return tilefinch_view_backspace(v);
    tilefinch_view_note_user_input(v);
    char text[FIELD_CAP];
    size_t n;
    if ((key == TILEFINCH_KEY_SELECT_ALL || key == TILEFINCH_KEY_DELETE ||
         key == TILEFINCH_KEY_HOME || key == TILEFINCH_KEY_END ||
         key == TILEFINCH_KEY_RIGHT || key == TILEFINCH_KEY_LEFT) &&
        browser_engine_text_value(v->engine, text, sizeof(text), &n)) {
        if (key == TILEFINCH_KEY_SELECT_ALL) return tilefinch_view_select(v, 0, n);
        if (!editing(v) && !tilefinch_view_select(v, n, n)) return false;
        if (key == TILEFINCH_KEY_DELETE) return erase_field(v, false);
        if (!boundary(text, n, v->caret)) return false;
        size_t to = key == TILEFINCH_KEY_HOME ? 0 : key == TILEFINCH_KEY_END ? n :
            adjacent(text, n, v->caret, key == TILEFINCH_KEY_LEFT);
        return tilefinch_view_select(v, shift ? v->anchor : to, to);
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

bool tilefinch_view_touch(TilefinchView *v, TilefinchPointer phase, int x, int y)
{
    if (!active(v) || (unsigned)phase > TILEFINCH_POINTER_CANCEL) return false;
    if (phase == TILEFINCH_POINTER_DOWN) {
        if (v->touch_down || !tilefinch_view_pointer(v, phase, x, y)) return false;
        v->touch_down = true;
        v->dragging = false;
        v->touch_doc = browser_engine_document_id(v->engine);
        v->touch_y = y;
        return true;
    }
    if (!v->touch_down) return false;
    if (phase != TILEFINCH_POINTER_MOVE) v->touch_down = false;
    if (v->touch_doc != browser_engine_document_id(v->engine)) {
        v->touch_down = false;
        return false;
    }
    if (phase == TILEFINCH_POINTER_CANCEL)
        return tilefinch_view_pointer(v, phase, 0, 0);
    int clamped = y < 0 ? 0 : y >= v->height ? v->height - 1 : y;
    int dy = v->touch_y - clamped;
    if (!v->dragging && (dy < -5 || dy > 5)) {
        (void)tilefinch_view_pointer(v, TILEFINCH_POINTER_CANCEL, 0, 0);
        v->dragging = true;
    }
    if (!v->dragging) return tilefinch_view_pointer(v, phase, x, y);
    v->touch_y = clamped;
    if (dy) (void)tilefinch_view_scroll(v, dy);
    return true;
}

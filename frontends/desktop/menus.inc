/* Desktop-owned commands over public, bounded SDK copies. No DOM handles. */
static void dismiss(Desktop *app)
{
    if (!app->menu.count) return;
    if (app->menu.request)
        (void)tilefinch_view_answer_request(app->view, app->menu.request, false);
    app->menu = (Menu){0};
    app->display_dirty = true;
    update_input(app);
}

static void add_row(Menu *menu, Command command, size_t index, const char *label)
{
    if (menu->count >= MENU_LIMIT) return;
    Row *row = &menu->rows[menu->count++];
    row->command = command;
    row->index = index;
    SDL_strlcpy(row->label, label, sizeof(row->label));
}

static void open_menu(Desktop *app, int x, int y)
{
    Menu *m = &app->menu;
    if (!m->count) return;
    cancel_composition(app);
    if (app->address_edit) leave_address(app);
    app->toolbar_pressed = TOOL_NONE;
    m->pressed = -1;
    m->x = SDL_clamp(x, 0, WIDTH - MENU_WIDTH);
    m->y = SDL_clamp(y, BAR, BAR + HEIGHT - m->count * ROW_HEIGHT);
    app->display_dirty = true;
    update_input(app);
}

/* Confirmations use the event loop just like the other menus. The
   non-destructive choice is selected first; Escape always declines. */
static void ask(Desktop *app, uint64_t request, Command action, uint32_t file,
                const char *stay, const char *proceed)
{
    dismiss(app);
    app->menu.request = request;
    add_row(&app->menu, KEEP, 0, stay);
    add_row(&app->menu, action, file, proceed);
    open_menu(app, (WIDTH - MENU_WIDTH) / 2, BAR + HEIGHT / 2 - ROW_HEIGHT);
}

static void context_menu(Desktop *app, TilefinchHit hit, int x, int y)
{
    TilefinchTarget t;
    if (app->loading || (!tilefinch_view_inspect(app->view, hit, x, y - BAR, &t)
        && !tilefinch_view_inspect(app->view, TILEFINCH_AT_PAGE, 0, 0, &t))) return;
    Menu *m = &app->menu;
    *m = (Menu){.ticket = t.ticket};
    if (t.actions & TILEFINCH_ACTION_TAB)
        add_row(m, QUEUE_TAB, 0, t.kind == TILEFINCH_IMAGE ? "Open image in new tab" : "Open link in new tab");
    if (t.actions & TILEFINCH_ACTION_COPY)
        add_row(m, COPY_URL, 0, t.kind == TILEFINCH_IMAGE ? "Copy image address" :
            t.kind == TILEFINCH_LINK ? "Copy link address" : "Copy page address");
    if (t.actions & TILEFINCH_ACTION_EDIT) add_row(m, EDIT_FIELD, 0, "Edit field");
    if (t.actions & TILEFINCH_ACTION_SELECT) add_row(m, COPY_TEXT, 0, "Copy word");
    open_menu(app, x, y);
}

static void tab_menu(Desktop *app)
{
    TilefinchTab tabs[TILEFINCH_TAB_LIMIT];
    size_t n = tilefinch_view_tabs(app->view, tabs, SDL_arraysize(tabs));
    Menu *m = &app->menu;
    *m = (Menu){0};
    for (size_t i = 0; i < n && i < SDL_arraysize(tabs); i++) {
        char label[288];
        SDL_snprintf(label, sizeof(label), "%s%s", tabs[i].pending ? "Loading: " :
            tabs[i].active ? "Current: " : tabs[i].queued ? "New: " : "",
            tabs[i].title[0] ? tabs[i].title : "Untitled");
        add_row(m, SHOW_TAB, i, label);
        if (tabs[i].active) m->selected = (int)i;
    }
    m->can_close = n > 1 && !app->loading;
    if (!app->loading && n < SDL_arraysize(tabs)) add_row(m, NEW_TAB, 0, "+ New tab");
    if (app->downloads) add_row(m, DOWNLOADS, 0, "Downloads");
    open_menu(app, WIDTH - MENU_WIDTH - 4, BAR);
}

static void change_tab(Desktop *app, Command cmd, size_t index)
{
    if (app->loading) return;
    cancel_composition(app);
    if (app->address_edit) leave_address(app);
    bool ok;
    if (cmd == NEW_TAB && !tilefinch_view_tabs(app->view, NULL, 0))
        ok = show_home(app, NULL);
    else if (cmd == CLOSE_TAB) ok = tilefinch_view_close_tab(app->view, index);
    else if (cmd == NEW_TAB) ok = tilefinch_view_new_tab(app->view, home_url);
    else ok = tilefinch_view_switch_tab(app->view, index);
    TilefinchSnapshot s;
    if (ok && tilefinch_view_snapshot(app->view, &s)) {
        app->loading = s.navigation == TILEFINCH_NAV_LOADING;
        sync_page(app);
    }
    app->notice = ok ? (app->loading ? "Loading tab..." : NULL) : "Tab unavailable";
    app->display_dirty = true;
    update_input(app);
}

static void tab_shortcut(Desktop *app, SDL_Keycode key, bool reverse)
{
    if (key == SDLK_T) { change_tab(app, NEW_TAB, 0); return; }
    TilefinchTab rows[TILEFINCH_TAB_LIMIT];
    size_t n = tilefinch_view_tabs(app->view, rows, SDL_arraysize(rows));
    if (n < 2 || n > SDL_arraysize(rows)) return;
    for (size_t i = 0; i < n; ++i) if (rows[i].active) {
        if (key == SDLK_W) change_tab(app, CLOSE_TAB, i);
        else change_tab(app, SHOW_TAB, (i + (reverse ? n - 1 : 1)) % n);
        return;
    }
}

static void run_row(Desktop *app, bool close)
{
    Menu *m = &app->menu;
    const Row row = m->rows[m->selected];
    uint64_t ticket = m->ticket;
    uint64_t request = m->request;
    if (row.command != KEEP) m->request = 0;
    dismiss(app);
    if (row.command == KEEP) return;
    if (row.command == DISCARD_DRAFT) {
        if (!tilefinch_view_answer_request(app->view, request, true))
            app->notice = "Could not leave page";
        update_input(app);
        return;
    }
    if (row.command == SAVE_FILE || row.command == SAVE_MEDIA) {
        if (!accept_download(app, request, row.command == SAVE_MEDIA)) {
            (void)tilefinch_view_answer_request(app->view, request, false);
            app->notice = "Could not queue download";
        }
        return;
    }
    if (row.command == DELETE_FILE || row.command == DISCARD_PARTIAL) {
        bool ok = row.command == DELETE_FILE ? tilefinch_view_delete_download(app->view, row.index)
                                             : tilefinch_view_cancel_download(app->view, row.index);
        app->notice = ok ? "Removed" : "Cannot remove download";
        return;
    }
    if (row.command == NEW_TAB || row.command == SHOW_TAB) {
        change_tab(app, close ? CLOSE_TAB : row.command, row.index);
        return;
    }
    if (row.command == DOWNLOADS) {
        download_menu(app);
        return;
    }
    if (row.command == PAUSE_FILE || row.command == START_FILE || row.command == COPY_PATH) {
        transfer_action(app, row.command, row.index, false);
        return;
    }
    TilefinchTarget t;
    bool ok = tilefinch_view_resolve_target(app->view, ticket, &t);
    const char *notice = "Copied";
    if (ok && row.command == QUEUE_TAB) {
        size_t index;
        ok = tilefinch_view_queue_target(app->view, ticket, &index);
        notice = "Opened in background tab";
    } else if (ok && row.command == COPY_URL)
        ok = (t.actions & TILEFINCH_ACTION_COPY) && SDL_SetClipboardText(t.url);
    else if (ok && row.command == EDIT_FIELD) {
        ok = tilefinch_view_edit_target(app->view, ticket);
        notice = NULL;
    } else if (ok && row.command == COPY_TEXT) {
        TilefinchSelection selection;
        ok = tilefinch_view_select_target(app->view, ticket)
            && tilefinch_view_selection_preview(app->view, &selection, NULL)
            && !selection.limit && selection.text[0] && SDL_SetClipboardText(selection.text);
        tilefinch_view_selection_end(app->view);
    }
    app->notice = ok ? notice : "Action no longer available";
    update_input(app);
}

static void menu_pointer(Desktop *app, int x, int y, bool move, bool down)
{
    Menu *m = &app->menu;
    int row = x >= 0 && x < MENU_WIDTH && y >= 0 && y < m->count * ROW_HEIGHT
        ? y / ROW_HEIGHT : -1;
    bool close = row >= 0 && m->can_close && m->rows[row].command == SHOW_TAB
        && x >= MENU_WIDTH - ROW_HEIGHT;
    if (row >= 0 && m->selected != row) {
        m->selected = row;
        app->display_dirty = true;
    }
    if (move) return;
    if (down) {
        m->pressed = row;
        m->closing = close;
    } else if (row >= 0 && row == m->pressed && close == m->closing) run_row(app, close);
    else if (m->pressed != -1 || row < 0) dismiss(app);
}

static bool paint_menu(Desktop *app)
{
    Menu *m = &app->menu;
    if (!m->count) return true;
    int h = ROW_HEIGHT * m->count;
    if (!app->popup)
        app->popup = SDL_CreateTexture(app->renderer, SDL_PIXELFORMAT_RGB565,
            SDL_TEXTUREACCESS_STREAMING, MENU_WIDTH, ROW_HEIGHT * MENU_LIMIT);
    void *raw;
    int pitch;
    SDL_Rect rect = {0, 0, MENU_WIDTH, h};
    if (!app->popup || !SDL_LockTexture(app->popup, &rect, &raw, &pitch)) return false;
    for (int i = 0; i < m->count; i++) {
        bool close = m->can_close && m->rows[i].command == SHOW_TAB;
        uint16_t *p = (uint16_t *)raw + i * ROW_HEIGHT * (pitch / 2);
        fill(p, pitch / 2, 0, 0, MENU_WIDTH, ROW_HEIGHT, i == m->selected ? 0x2351 : 0x2147);
        toolbar_text(app, p, pitch / 2, 12, 8, MENU_WIDTH - (close ? ROW_HEIGHT : 8),
                     m->rows[i].label, false);
        if (close) toolbar_text(app, p, pitch / 2, MENU_WIDTH - 22,
            MENU_WIDTH - ROW_HEIGHT, MENU_WIDTH, "×", false);
    }
    SDL_UnlockTexture(app->popup);
    SDL_FRect src = {0, 0, MENU_WIDTH, h}, dst = {m->x, m->y, MENU_WIDTH, h};
    return SDL_RenderTexture(app->renderer, app->popup, &src, &dst);
}

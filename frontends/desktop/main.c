#include <tilefinch/embed.h>

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include <stdio.h>
#include <string.h>
#ifdef DESKTOP_MEDIA
#include "player.h"
#endif

enum {
    WIDTH = TILEFINCH_DEFAULT_WIDTH, HEIGHT = TILEFINCH_DEFAULT_HEIGHT, BAR = 36,
    FONT_PX = 15, BASELINE = 23, ADDRESS_X = 79, ADDRESS_END = 680,
    ROW_HEIGHT = BAR, MENU_WIDTH = 340, MENU_LIMIT = 12,
    MIB = 1024 * 1024, SMOKE_TIMEOUT_MS = 5000
};
static const char local_url[] = "https://embedder.test/";
static const char home_url[] = "https://tilefinch.local/home";
/* Mouse-oriented counterpart of the clean-profile PSP Home in
   psp_app_surfaces.c. No profile, device status, or PSP-only controls. */
static const char home_html[] =
    "<!doctype html><meta charset=utf-8><title>Tilefinch Home</title>"
    "<meta name=viewport content='width=device-width, initial-scale=1'>"
    "<style>body{margin:32px;background:#101830;color:#f2f5ff}"
    "p{color:#bed0e5}nav a{display:inline-block;margin:8px 14px 8px 0;"
    "padding:16px;color:#f2f5ff;background:#263c59;width:190px;"
    "text-decoration:none;border-radius:8px}nav a:focus,nav a:hover{background:#3b5579}"
    "small{display:block;margin-top:8px;color:#c4d4ec}</style>"
    "<h1>Tilefinch</h1><p>Search or open an address above or pick a site.</p>"
    "<nav aria-label='Home shortcuts'>"
    "<a href='https://m.youtube.com/'>YouTube<small>Browse video</small></a>"
    "<a href='https://en.wikipedia.org/'>Wikipedia<small>Articles and search</small></a>"
    "</nav>";
typedef enum { QUEUE_TAB, COPY_URL, EDIT_FIELD, COPY_TEXT, SHOW_TAB, NEW_TAB, CLOSE_TAB,
               DOWNLOADS, PAUSE_FILE, START_FILE, COPY_PATH,
               KEEP, DISCARD_DRAFT, SAVE_FILE, SAVE_MEDIA, DELETE_FILE, DISCARD_PARTIAL } Command;
typedef struct { Command command; size_t index; char label[288]; } Row;
typedef struct {
    Row rows[MENU_LIMIT];
    int x, y, count, pressed, selected;
    uint64_t ticket, request;
    bool can_close, closing;
} Menu;

typedef struct {
    Menu menu;
    TilefinchView *view;
    SDL_Window *window;
    SDL_Renderer *renderer;
    SDL_Texture *texture, *toolbar, *popup;
    SDL_PixelFormat format;
    bool running, quit_requested, display_dirty, shown, loading, address_edit, finding;
    char find_status[80];
    char address[TILEFINCH_URL_CAPACITY];
    char current[TILEFINCH_URL_CAPACITY];
    size_t cursor, anchor, address_length;
    unsigned sleep_ms;
    int pan;
    int toolbar_pressed;
    bool address_drag, composing, downloads, restoring, smoke_test;
    SDL_TouchID screen;
    const char *session;
    const char *local_fixture;
    const char *notice;
    uint16_t displayed_status;
    unsigned smoke_phase, frames;
#ifdef DESKTOP_MEDIA
    DesktopPlayer player;
    const char *local_media;
    uint64_t media_document, media_report;
    bool media_ended;
#endif
} Desktop;

enum { TOOL_NONE, TOOL_BACK, TOOL_FORWARD, TOOL_ADDRESS, TOOL_TABS, TOOL_GO };

static TilefinchTabSource tab_source(void *user, const char *url, const char **data, size_t *bytes)
{
    Desktop *app = user;
    if (!strcmp(url, home_url)) {
        *data = home_html;
        *bytes = sizeof(home_html) - 1;
        return TILEFINCH_TAB_HTML;
    }
    if (!strcmp(url, local_url)) {
        *data = app->local_fixture;
        return *data ? TILEFINCH_TAB_FILE : TILEFINCH_TAB_REFUSE;
    }
    return TILEFINCH_TAB_NETWORK;
}

static void sync_page(Desktop *app)
{
    char url[TILEFINCH_URL_CAPACITY];
    (void) tilefinch_view_location(app->view, url, sizeof(url));
    if (strcmp(url, app->current) != 0) {
        memcpy(app->current, url, strlen(url) + 1);
        app->display_dirty = true;
    }
}

static void update_input(Desktop *app)
{
    TilefinchViewState state;
    bool accept = !app->menu.count && (app->address_edit ||
        (tilefinch_view_state(app->view, &state) && state.editable));
    if (accept == SDL_TextInputActive(app->window)) return;
    if (accept) (void) SDL_StartTextInput(app->window);
    else (void) SDL_StopTextInput(app->window);
}

static void cancel_composition(Desktop *app)
{
    if (!app->composing) return;
    (void)tilefinch_view_end_composition(app->view, NULL, 0);
    app->composing = false;
}

static void edit_address(Desktop *app, bool select_all)
{
    if (!app->address_edit) {
        cancel_composition(app);
        app->address_length = strlen(app->current);
        memcpy(app->address, app->current, app->address_length + 1);
        app->cursor = app->anchor = app->address_length;
        app->pan = 0;
    }
    if (select_all) {
        app->cursor = app->address_length;
        app->anchor = 0;
    }
    app->address_edit = true;
    app->display_dirty = true;
    update_input(app);
}

static void leave_address(Desktop *app)
{
    app->finding = app->address_edit = app->address_drag = false;
    app->pan = 0;
    app->display_dirty = true;
    update_input(app);
}

static void nav_started(Desktop *app, bool started)
{
    if (started) app->loading = true;
    app->notice = started ? "Loading... Esc to cancel" : "Could not start navigation";
    app->display_dirty = true;
}

static void open_url(Desktop *app, const char *url)
{
    if (SDL_strncasecmp(url, "https://", 8) != 0 &&
        SDL_strncasecmp(url, "http://", 7) != 0) {
        app->notice = "Enter an http:// or https:// address";
        app->display_dirty = true;
        return;
    }
    nav_started(app, tilefinch_view_navigate(app->view, url));
}

static bool show_home(Desktop *app)
{
    /* An explicit Home command replaces the page (and its open picker).
       Ordinary URL navigation deliberately waits for a pending answer. */
    bool ok = tilefinch_view_load_html(app->view, home_url, home_html, sizeof(home_html) - 1u);
    if (ok) {
        app->notice = NULL;
        sync_page(app);
    }
    return ok;
}

static void submit_address(Desktop *app, const char *text, bool interactive)
{
    char url[TILEFINCH_URL_CAPACITY];
    if (!tilefinch_resolve_address(text, interactive, url, sizeof(url))) {
        app->notice = "Enter a valid web address";
        app->display_dirty = true;
        return;
    }
    leave_address(app);
    if (strcmp(url, home_url) == 0) {
        if (!app->loading && strcmp(app->current, home_url) != 0 && !show_home(app)) {
            app->notice = "Could not show Home";
            app->display_dirty = true;
        }
    } else open_url(app, url);
}

static void history(Desktop *app, bool forward)
{
    if (!app->loading && !forward && tilefinch_view_jump_back(app->view)) {
        leave_address(app);
        return;
    }
    if (app->loading || !tilefinch_view_history_target(app->view, forward, NULL, 0)) return;
    leave_address(app);
    nav_started(app, tilefinch_view_history(app->view, forward));
}

static size_t address_left(const Desktop *app, size_t pos)
{
    if (pos > 0)
        do { pos--; } while (pos && ((unsigned char) app->address[pos] & 0xc0u) == 0x80u);
    return pos;
}

static size_t address_right(const Desktop *app, size_t pos)
{
    if (pos < app->address_length)
        do { pos++; } while (((unsigned char) app->address[pos] & 0xc0u) == 0x80u);
    return pos;
}

static void replace_address(Desktop *app, const char *text)
{
    size_t left = app->anchor < app->cursor ? app->anchor : app->cursor;
    size_t right = app->anchor > app->cursor ? app->anchor : app->cursor;
    size_t length = strlen(text), kept = app->address_length - (right - left);
    if (length >= sizeof(app->address) - kept) return;
    memmove(app->address + left + length, app->address + right,
            app->address_length - right + 1);
    memcpy(app->address + left, text, length);
    app->address_length = kept + length;
    app->cursor = app->anchor = left + length;
    app->display_dirty = true;
}

static void find_text(Desktop *app, const char *query, int direction)
{
    TilefinchFindResult hit;
    if (!tilefinch_view_find(app->view, query, direction, &hit)) app->notice = "Find unavailable";
    else if (!hit.count) app->notice = query && !*query ? NULL : "No matches";
    else {
        snprintf(app->find_status, sizeof(app->find_status), "Match %zu of %zu%s%s",
                 hit.selected + 1, hit.count, hit.truncated ? "+" : "", hit.wrapped ? " (wrapped)" : "");
        app->notice = app->find_status;
    }
    app->display_dirty = true;
}

static void submit_field(Desktop *app)
{
    if (app->finding) {
        find_text(app, app->address, 0);
        leave_address(app);
    } else submit_address(app, app->address, true);
}

static void address_key(Desktop *app, SDL_Keycode code, bool command, bool shift)
{
    if (code == SDLK_RETURN || code == SDLK_KP_ENTER) submit_field(app);
    else if (command && code == SDLK_A) edit_address(app, true);
    else if (command && (code == SDLK_C || code == SDLK_X)) {
        size_t left = app->anchor < app->cursor ? app->anchor : app->cursor;
        size_t right = app->anchor > app->cursor ? app->anchor : app->cursor;
        if (right != left) {
            char saved = app->address[right];
            app->address[right] = '\0';
            (void) SDL_SetClipboardText(app->address + left);
            app->address[right] = saved;
            if (code == SDLK_X) replace_address(app, "");
        }
    } else if (command && code == SDLK_V) {
        char *text = SDL_GetClipboardText();
        if (text) {
            if (!strpbrk(text, "\r\n\t")) replace_address(app, text);
            SDL_free(text);
        }
    } else if (code == SDLK_BACKSPACE || code == SDLK_DELETE) {
        if (app->cursor == app->anchor)
            app->anchor = code == SDLK_BACKSPACE
                ? address_left(app, app->cursor) : address_right(app, app->cursor);
        replace_address(app, "");
    } else if (code == SDLK_LEFT || code == SDLK_RIGHT ||
               code == SDLK_HOME || code == SDLK_END) {
        app->cursor = code == SDLK_HOME || (command && code == SDLK_LEFT) ? 0 :
            code == SDLK_END || (command && code == SDLK_RIGHT) ? app->address_length :
            code == SDLK_LEFT ? address_left(app, app->cursor) :
            address_right(app, app->cursor);
        if (!shift) app->anchor = app->cursor;
        app->display_dirty = true;
    }
}

static void fill(uint16_t *, int, int, int, int, int, uint16_t);
static void toolbar_text(Desktop *, uint16_t *, int, int, int, int, const char *, bool);
static void download_menu(Desktop *app);
static bool accept_download(Desktop *app, uint64_t request, bool media);
static void transfer_action(Desktop *app, Command cmd, uint32_t id, bool remove);
#include "menus.inc"
#include "files.inc"
#ifdef DESKTOP_MEDIA
#include "media.inc"
#endif

static void key(Desktop *app, const SDL_KeyboardEvent *event)
{
    bool command = (event->mod & (SDL_KMOD_CTRL | SDL_KMOD_GUI)) != 0;
    SDL_Keycode code = event->key;
    tilefinch_view_note_user_input(app->view);
    Menu *m = &app->menu;
    if (m->count) {
        if (code == SDLK_ESCAPE) dismiss(app);
#ifdef DESKTOP_MEDIA
        else if (code == SDLK_P && !event->repeat && m->rows[m->selected].command == COPY_PATH) {
            uint32_t id = m->rows[m->selected].index;
            dismiss(app);
            char path[2048];
            app->notice = tilefinch_view_download_path(app->view, id, path, sizeof(path))
                && player_open(&app->player, path) ? NULL : "Cannot play this file";
        }
#endif
        else if (code == SDLK_UP || code == SDLK_DOWN)
            m->selected = (m->selected + (code == SDLK_UP ? m->count - 1 : 1)) % m->count;
        else if ((code == SDLK_RETURN || code == SDLK_KP_ENTER) && !event->repeat) run_row(app, false);
        else if (code == SDLK_DELETE && !event->repeat) {
            Row row = m->rows[m->selected];
            if (row.command == PAUSE_FILE || row.command == START_FILE || row.command == COPY_PATH) {
                dismiss(app);
                transfer_action(app, row.command, row.index, true);
            }
        }
        app->display_dirty = true;
        return;
    }
    if (command && (code == SDLK_T || code == SDLK_W || code == SDLK_TAB)) {
        if (!event->repeat) tab_shortcut(app, code, (event->mod & SDL_KMOD_SHIFT) != 0);
    } else if (command && code == SDLK_J && app->downloads) download_menu(app);
    else if (code == SDLK_F10 && (event->mod & SDL_KMOD_SHIFT))
        context_menu(app, TILEFINCH_AT_FOCUS, WIDTH / 3, BAR + 12);
    else if (command && code == SDLK_F && !app->loading) {
        edit_address(app, true);
        replace_address(app, "");
        app->finding = true;
        app->notice = "Find in page - Enter to search, F3 for next";
    } else if (command && code == SDLK_L) {
        if (app->finding) leave_address(app);
        edit_address(app, true);
    } else if (code == SDLK_ESCAPE) {
        if (app->composing) { cancel_composition(app); return; }
        if (app->address_edit) {
            if (app->finding) app->notice = NULL;
            leave_address(app);
        }
        /* Another queued input may have started navigation since the last
           step, before the chrome's loading state is updated. */
        else (void) tilefinch_view_cancel(app->view);
        app->display_dirty = true;
    } else if (code == SDLK_F5 && !app->loading) {
        if (tilefinch_view_can_retry(app->view)) nav_started(app, tilefinch_view_retry(app->view));
        else nav_started(app, tilefinch_view_reload(app->view));
    } else if (app->address_edit) {
        address_key(app, code, command, (event->mod & SDL_KMOD_SHIFT) != 0);
    } else if (!app->loading && code == SDLK_F3) {
        find_text(app, NULL, (event->mod & SDL_KMOD_SHIFT) ? -1 : 1);
    } else if (!app->loading && (code == SDLK_F6 || code == SDLK_F7)) {
        TilefinchPageMode mode = code == SDLK_F6 ? TILEFINCH_PAGE_BASIC : TILEFINCH_PAGE_READER;
        if (mode == tilefinch_view_mode(app->view)) mode = TILEFINCH_PAGE_NORMAL;
        app->notice = !tilefinch_view_set_mode(app->view, mode) ? "View unavailable" :
            mode == TILEFINCH_PAGE_BASIC ? "Basic view" :
            mode == TILEFINCH_PAGE_READER ? "Reader" : NULL;
        app->display_dirty = true;
    } else if (!app->loading && code == SDLK_F8) {
        TilefinchOutline list;
        bool previous = (event->mod & SDL_KMOD_SHIFT) != 0;
        app->notice = tilefinch_view_outline(app->view, NULL, 0, &list) && list.count
            && tilefinch_view_jump(app->view,
                (list.current + (previous ? list.count - 1 : 1)) % list.count)
            ? NULL : "No heading available";
        app->display_dirty = true;
    } else if (!app->loading && code == SDLK_F9) {
        (void)tilefinch_view_load_images(app->view);
    } else if ((event->mod & SDL_KMOD_ALT) &&
               (code == SDLK_LEFT || code == SDLK_RIGHT)) {
        history(app, code == SDLK_RIGHT);
    } else if (command && code == SDLK_V) {
        char *text = SDL_GetClipboardText();
        if (text && *text) (void)tilefinch_view_insert_text(app->view, text, strlen(text));
        SDL_free(text);
    } else if (command && (code == SDLK_C || code == SDLK_X)) {
        char text[1024];
        if (tilefinch_view_copy_selection(app->view, text, sizeof(text)) &&
            SDL_SetClipboardText(text) && code == SDLK_X)
            (void)tilefinch_view_key(app->view, TILEFINCH_KEY_DELETE, false);
    } else {
        TilefinchKey keycode;
        switch (code) {
        case SDLK_A: if (!command) return; keycode = TILEFINCH_KEY_SELECT_ALL; break;
        case SDLK_TAB: keycode = TILEFINCH_KEY_TAB; break;
        case SDLK_KP_ENTER: case SDLK_RETURN: keycode = TILEFINCH_KEY_ENTER; break;
        case SDLK_BACKSPACE: keycode = TILEFINCH_KEY_BACKSPACE; break;
        case SDLK_DELETE: keycode = TILEFINCH_KEY_DELETE; break;
        case SDLK_PAGEUP: keycode = TILEFINCH_KEY_PAGE_UP; break;
        case SDLK_PAGEDOWN: keycode = TILEFINCH_KEY_PAGE_DOWN; break;
        case SDLK_HOME: keycode = TILEFINCH_KEY_HOME; break;
        case SDLK_END: keycode = TILEFINCH_KEY_END; break;
        case SDLK_UP: keycode = TILEFINCH_KEY_UP; break;
        case SDLK_DOWN: keycode = TILEFINCH_KEY_DOWN; break;
        case SDLK_LEFT: keycode = TILEFINCH_KEY_LEFT; break;
        case SDLK_RIGHT: keycode = TILEFINCH_KEY_RIGHT; break;
        default: return;
        }
        (void)tilefinch_view_key(app->view, keycode, (event->mod & SDL_KMOD_SHIFT) != 0);
    }
    update_input(app);
}

static int address_width(const Desktop *app, size_t bytes)
{
    return tilefinch_view_text_width(app->view, app->address, bytes, FONT_PX);
}

static size_t address_pick(const Desktop *app, float x)
{
    int target = (int) x - ADDRESS_X + app->pan;
    size_t low = 0, high = app->address_length;
    /* Measure prefixes with the same face as painting. Midpoints are snapped
       to UTF-8 boundaries so a mouse edit cannot split a character. */
    while (low < high) {
        size_t mid = (low + high) / 2;
        while (mid > low && ((unsigned char) app->address[mid] & 0xc0u) == 0x80u)
            mid--;
        size_t next = address_right(app, mid);
        int start = address_width(app, mid), end = address_width(app, next);
        if (target >= start + (end - start) / 2) low = next;
        else high = mid;
    }
    return low;
}

static int tool_at(float x, float y)
{
    if (!(x >= 0 && x < WIDTH && y >= 0 && y < BAR)) return TOOL_NONE;
    return x < 37 ? TOOL_BACK : x < 72 ? TOOL_FORWARD :
           x < 688 ? TOOL_ADDRESS : x < 754 ? TOOL_TABS : TOOL_GO;
}

static void toolbar_pointer(Desktop *app, int tool, float x, bool down, bool move)
{
    if (move) {
        if (app->address_drag) {
            app->cursor = address_pick(app, x < 0 ? 0 : x > WIDTH ? WIDTH : x);
            app->display_dirty = true;
        }
        return;
    }
    if (down) {
        app->toolbar_pressed = tool;
        if (tool == TOOL_ADDRESS) {
            edit_address(app, false);
            app->cursor = app->anchor = address_pick(app, x);
            app->address_drag = true;
        }
    } else {
        int pressed = app->toolbar_pressed;
        app->toolbar_pressed = TOOL_NONE;
        app->address_drag = false;
        if (tool != TOOL_NONE && tool == pressed) {
            if (tool == TOOL_BACK || tool == TOOL_FORWARD)
                history(app, tool == TOOL_FORWARD);
            else if (tool == TOOL_TABS) tab_menu(app);
            else if (tool == TOOL_GO && app->address_edit)
                submit_field(app);
        }
    }
    app->display_dirty = true;
}

static void cancel_pointer(Desktop *app)
{
    tilefinch_view_cancel_input(app->view);
}

static void pointer(Desktop *app, SDL_Event *event)
{
    if (!SDL_ConvertEventToRenderCoordinates(app->renderer, event)) return;
    bool move = event->type == SDL_EVENT_MOUSE_MOTION;
    bool down = event->type == SDL_EVENT_MOUSE_BUTTON_DOWN;
    float x = move ? event->motion.x : event->button.x;
    float y = move ? event->motion.y : event->button.y;
    /* SDL's compatibility mouse still operates the native toolbar and
       menus. Never replay a screen contact as a second page action. */
    bool from_touch = (move ? event->motion.which : event->button.which) == SDL_TOUCH_MOUSEID;
    if (from_touch && app->screen && !app->menu.count &&
        app->toolbar_pressed == TOOL_NONE && (!down || tool_at(x,y) == TOOL_NONE)) return;
    if (!move && event->button.button != SDL_BUTTON_LEFT) {
        if (down && event->button.button == SDL_BUTTON_RIGHT) {
            cancel_pointer(app);
            dismiss(app);
            if (x >= 0 && x < WIDTH && y >= BAR && y < BAR + HEIGHT)
                context_menu(app, TILEFINCH_AT_POINT, (int)x, (int)y);
        }
        return;
    }
    if (app->menu.count) {
        menu_pointer(app, (int)x - app->menu.x, (int)y - app->menu.y, move, down);
        return;
    }
    int tool = tool_at(x, y);
    if (tool != TOOL_NONE || app->toolbar_pressed != TOOL_NONE) {
        if (down) tilefinch_view_note_user_input(app->view);
        toolbar_pointer(app, tool, x, down, move);
        if (!down && !move)
            cancel_pointer(app);
        return;
    }
    if (!(x >= 0 && x < WIDTH && y >= BAR && y < BAR + HEIGHT)) {
        if (!down && !move)
            cancel_pointer(app);
        return;
    }
    if (down) {
        if (app->address_edit) leave_address(app);
    }
    TilefinchPointer phase = move ? TILEFINCH_POINTER_MOVE
        : down ? TILEFINCH_POINTER_DOWN : TILEFINCH_POINTER_UP;
    if (from_touch)
        (void)tilefinch_view_touch(app->view, phase, (int)x, (int)y - BAR);
    else (void)tilefinch_view_pointer(app->view, phase, (int)x, (int)y - BAR);
    update_input(app);
}

static void handle_event(Desktop *app, SDL_Event *event)
{
#ifdef DESKTOP_MEDIA
    if (app->player.decoder && !app->player.inline_audio && event->type >= SDL_EVENT_KEY_DOWN &&
        event->type <= SDL_EVENT_MOUSE_WHEEL) {
        if (event->type == SDL_EVENT_KEY_DOWN && !event->key.repeat) media_key(app, event->key.key);
        return;
    }
#endif
    switch (event->type) {
    case SDL_EVENT_QUIT:
    case SDL_EVENT_WINDOW_CLOSE_REQUESTED: app->quit_requested = true; break;
    case SDL_EVENT_WINDOW_EXPOSED:
    case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED: app->display_dirty = true; break;
    case SDL_EVENT_WINDOW_FOCUS_LOST:
        dismiss(app);
        cancel_composition(app);
        app->toolbar_pressed = TOOL_NONE;
        app->address_drag = false;
        cancel_pointer(app);
        break;
    case SDL_EVENT_KEY_DOWN: key(app, &event->key); break;
    case SDL_EVENT_TEXT_EDITING:
        if (app->menu.count) break;
        if (!app->address_edit && !app->composing && *event->edit.text)
            app->composing = tilefinch_view_begin_composition(app->view);
        if (!*event->edit.text) cancel_composition(app);
        break;
    case SDL_EVENT_TEXT_INPUT:
        if (app->menu.count) break;
        if (app->composing) {
            (void)tilefinch_view_end_composition(app->view, event->text.text, strlen(event->text.text));
            app->composing = false;
            break;
        }
        if (app->address_edit) replace_address(app, event->text.text);
        else (void) tilefinch_view_insert_text(
            app->view, event->text.text, strlen(event->text.text));
        break;
    case SDL_EVENT_MOUSE_WHEEL: {
        if (app->menu.count) break;
        float wheel = event->wheel.y;
        if (event->wheel.direction == SDL_MOUSEWHEEL_FLIPPED) wheel = -wheel;
        if (!(wheel >= -30)) wheel = -30;
        if (wheel > 30) wheel = 30;
        (void) tilefinch_view_scroll(app->view, (int) (-wheel * 80));
        break;
    }
    case SDL_EVENT_FINGER_DOWN:
    case SDL_EVENT_FINGER_MOTION:
    case SDL_EVENT_FINGER_UP:
    case SDL_EVENT_FINGER_CANCELED: {
        if (!app->screen || event->tfinger.touchID != app->screen) break;
#ifdef DESKTOP_MEDIA
        if (app->player.decoder && !app->player.inline_audio) break;
#endif
        TilefinchPointer phase = event->type == SDL_EVENT_FINGER_DOWN ? TILEFINCH_POINTER_DOWN :
            event->type == SDL_EVENT_FINGER_MOTION ? TILEFINCH_POINTER_MOVE :
            event->type == SDL_EVENT_FINGER_UP ? TILEFINCH_POINTER_UP : TILEFINCH_POINTER_CANCEL;
        if (phase == TILEFINCH_POINTER_DOWN && (app->menu.count ||
            app->toolbar_pressed != TOOL_NONE)) break;
        if (!SDL_ConvertEventToRenderCoordinates(app->renderer, event)) {
            tilefinch_view_cancel_contacts(app->view);
            break;
        }
        int x = SDL_floorf(event->tfinger.x), y = SDL_floorf(event->tfinger.y) - BAR;
        if (phase == TILEFINCH_POINTER_DOWN) {
            if (x < 0 || y < 0 || x >= WIDTH || y >= HEIGHT) break;
            if (app->address_edit) leave_address(app);
        }
        (void)tilefinch_view_contact(app->view, event->tfinger.fingerID, phase, x, y);
        update_input(app);
        break;
    }
    case SDL_EVENT_MOUSE_MOTION:
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_BUTTON_UP:
        pointer(app, event);
        break;
    default: break;
    }
}

static bool upload(Desktop *app, const TilefinchFrame *frame)
{
    const uint16_t *src = frame->pixels;
    void *dst = NULL;
    int pitch = 0;
    if (!src || frame->width != WIDTH || frame->height != HEIGHT ||
        !SDL_LockTexture(app->texture, NULL, &dst, &pitch)) return false;
    /* SDL locks are write-only, so never assume previous pixels survive. */
    TilefinchRect damage;
    bool ok = pitch > 0 && tilefinch_frame_copy(frame,
        app->format == SDL_PIXELFORMAT_RGB565 ? TILEFINCH_RGB565 : TILEFINCH_RGBA8888,
        dst, (size_t)pitch, (size_t)pitch * HEIGHT, false, &damage);
    SDL_UnlockTexture(app->texture);
    if (ok) app->displayed_status = src[36 * frame->stride_pixels + 16];
    return ok;
}

static void fill(uint16_t *pixels, int pitch, int x, int y,
                 int width, int height, uint16_t color)
{
    for (int row = y; row < y + height; row++)
        for (int col = x; col < x + width; col++) pixels[row * pitch + col] = color;
}

static void toolbar_text(Desktop *app, uint16_t *pixels, int pitch, int x,
                         int clip_left, int clip_right, const char *text, bool dark)
{
    TilefinchSurface clip = { pixels + clip_left, clip_right - clip_left, BAR, (size_t) pitch };
    (void) tilefinch_view_draw_text(app->view, clip, x - clip_left, BASELINE,
                                   dark ? 0x9512 : 0xffff, text, strlen(text), FONT_PX);
}

static bool paint_toolbar(Desktop *app)
{
    void *raw;
    int bytes;
    if (!SDL_LockTexture(app->toolbar, NULL, &raw, &bytes)) return false;
    uint16_t *pixels = raw;
    int pitch = bytes / 2;
    fill(pixels, pitch, 0, 0, WIDTH, BAR, 0x18e5);
    TilefinchViewState state;
    (void) tilefinch_view_state(app->view, &state);
    bool back = !app->loading && state.can_back;
    bool forward = !app->loading && state.can_forward;
    fill(pixels, pitch, 4, 5, 30, 26, back ? 0x39cc : 0x2147);
    fill(pixels, pitch, 39, 5, 30, 26, forward ? 0x39cc : 0x2147);
    fill(pixels, pitch, 72, 5, 614, 26, app->address_edit ? 0x5576 : 0x6b8e);
    fill(pixels, pitch, 73, 6, 612, 24, 0x10c4);
    fill(pixels, pitch, 689, 5, 62, 26, 0x39cc);
    char tabs[24];
    SDL_snprintf(tabs, sizeof(tabs), "Tabs %zu", tilefinch_view_tabs(app->view, NULL, 0));
    toolbar_text(app, pixels, pitch, 696, 689, 751, tabs, false);
    fill(pixels, pitch, 755, 5, 41, 26, app->address_edit ? 0x3a30 : 0x2147);
    toolbar_text(app, pixels, pitch, 11, 4, 34, "←", !back);
    toolbar_text(app, pixels, pitch, 46, 39, 69, "→", !forward);
    toolbar_text(app, pixels, pitch, 765, 755, 796, "Go", !app->address_edit);

    const char *value = app->address_edit ? app->address : app->current;
    bool blank = !*value;
    if (app->address_edit) {
        int cursor = address_width(app, app->cursor);
        int visible = ADDRESS_END - ADDRESS_X - 2;
        if (cursor < app->pan) app->pan = cursor;
        if (cursor - app->pan > visible) app->pan = cursor - visible;
        int anchor = address_width(app, app->anchor);
        int left = ADDRESS_X + (anchor < cursor ? anchor : cursor) - app->pan;
        int right = ADDRESS_X + (anchor > cursor ? anchor : cursor) - app->pan;
        if (left < ADDRESS_X) left = ADDRESS_X;
        if (right > ADDRESS_END) right = ADDRESS_END;
        if (right > left) fill(pixels, pitch, left, 8, right - left, 20, 0x2351);
        fill(pixels, pitch, ADDRESS_X + cursor - app->pan, 9, 1, 18, 0xffff);
    }
    if (blank && !app->address_edit) value = "Enter a web address";
    toolbar_text(app, pixels, pitch, ADDRESS_X - app->pan, ADDRESS_X,
                 ADDRESS_END, value, blank);
    SDL_UnlockTexture(app->toolbar);
    SDL_FRect dest = {0, 0, WIDTH, BAR};
    return SDL_RenderTexture(app->renderer, app->toolbar, NULL, &dest);
}

static bool paint(Desktop *app, bool verify_green)
{
#ifdef DESKTOP_MEDIA
    if (app->player.decoder && !app->player.inline_audio) {
        if (!player_paint(&app->player, app->renderer, WIDTH, HEIGHT + BAR)) return false;
        if (app->smoke_test && !app->smoke_phase && app->player.frames >= 2) {
            SDL_Surface *out = SDL_RenderReadPixels(app->renderer, NULL);
            Uint8 r, g, b;
            bool red = out && SDL_ReadSurfacePixel(out, out->w / 2, out->h / 2,
                &r, &g, &b, NULL) && r > 200 && g < 40 && b < 40;
            SDL_DestroySurface(out);
            if (!red) return false;
        }
        if (!SDL_RenderPresent(app->renderer)) return false;
        app->display_dirty = false;
        app->frames++;
        return true;
    }
#endif
    if (!SDL_SetRenderDrawColor(app->renderer, 21, 25, 34, 255) ||
        !SDL_RenderClear(app->renderer)) return false;
    SDL_FRect viewport = {0, BAR, WIDTH, HEIGHT};
    if (app->shown &&
        !SDL_RenderTexture(app->renderer, app->texture, NULL, &viewport)) return false;
    /* Don't expose possibly sensitive URL paths (or form text) in the title. */
    (void) SDL_SetWindowTitle(app->window, app->notice ? app->notice : "Tilefinch Desktop");
    if (!paint_toolbar(app) || !paint_menu(app)) return false;
    if (verify_green) {
        SDL_Surface *pixels = SDL_RenderReadPixels(app->renderer, NULL);
        Uint8 r, g, b;
        bool green = pixels && SDL_ReadSurfacePixel(pixels,
            16 * pixels->w / WIDTH, (BAR + 36) * pixels->h / (BAR + HEIGHT),
            &r, &g, &b, NULL) && r == 0 && g == 255 && b == 0;
        int toolbar_ink = 0;
        if (pixels) {
            for (int x = ADDRESS_X; x < ADDRESS_X + 120; x++)
                if (SDL_ReadSurfacePixel(pixels, x * pixels->w / WIDTH,
                        20 * pixels->h / (BAR + HEIGHT), &r, &g, &b, NULL) &&
                    r >= 192 && g >= 192 && b >= 192) toolbar_ink++;
        }
        if (pixels) SDL_DestroySurface(pixels);
        if (!green || toolbar_ink < 14) return false;
    }
    if (!SDL_RenderPresent(app->renderer)) return false;
    app->display_dirty = false;
    app->frames++;
    return true;
}

static bool service(Desktop *app, unsigned dt)
{
    finish_picker(app);
    TilefinchStep step = tilefinch_view_step(app->view, dt);
    /* Upload within the borrow, before making another mutating view call. */
    if (step.paint == TILEFINCH_PAINT_READY) {
        if (!upload(app, &step.frame)) return false;
        app->shown = app->display_dirty = true;
    }
    if (app->menu.request
        ? app->menu.request != tilefinch_view_pending_request(app->view)
        : (step.changes & (TILEFINCH_CHANGE_DOCUMENT | TILEFINCH_CHANGE_TABS)) != 0)
        dismiss(app);
    if (step.changes & TILEFINCH_CHANGE_TABS) app->display_dirty = true;
    if (step.navigation_changed) {
        bool was_loading = app->loading;
        app->loading = step.navigation == TILEFINCH_NAV_LOADING;
        app->notice = app->loading ? "Loading... Esc to cancel" :
            step.navigation == TILEFINCH_NAV_SUCCEEDED ? NULL :
            step.navigation == TILEFINCH_NAV_CANCELLED ? "Cancelled" :
            was_loading ? "Page unavailable" : "Could not start navigation";
        app->display_dirty = true;
    }
    if (app->restoring && step.navigation_changed && !app->loading) {
        if (step.navigation == TILEFINCH_NAV_SUCCEEDED &&
            tilefinch_view_restore_tabs(app->view, app->session)) app->restoring = false;
        else {
            app->notice = "Session not restored - previous file preserved";
            app->session = NULL;
            app->restoring = false;
        }
    }
    TilefinchEvent event;
    for (unsigned i = 0; i < 4 && tilefinch_view_poll_event(app->view, &event); ++i) {
        switch (event.kind) {
        case TILEFINCH_EVENT_NEW_WINDOW:
            /* This single-window shell does not opt in to new windows. */
            continue;
        case TILEFINCH_EVENT_LINK:
            nav_started(app, tilefinch_view_answer_link(app->view, event.request_id, true));
            continue;
        case TILEFINCH_EVENT_DRAFT_LOSS:
            app->loading = false;
            app->notice = NULL;
            ask(app, event.request_id, DISCARD_DRAFT, 0, "Stay on page", "Leave and discard draft");
            continue;
        case TILEFINCH_EVENT_REFRESH_OFFERED: app->notice = "Page update available - F5 to reload"; break;
        case TILEFINCH_EVENT_REFRESH_STOPPED: app->notice = "Automatic reload stopped"; break;
        case TILEFINCH_EVENT_DOWNLOAD:
            if (!event.url[0] && event.request_id && !picker.request && !app->smoke_test) {
                picker.save = true;
                picker.request = event.request_id;
                SDL_ShowSaveFileDialog(file_chosen, NULL, app->window, NULL, 0, NULL);
                continue;
            }
            if (app->downloads && event.request_id) {
                ask(app, event.request_id, SAVE_FILE, 0, "Cancel", "Save file to downloads");
                continue;
            } else app->notice = "Use --downloads DIR to allow downloads";
            break;
        case TILEFINCH_EVENT_FILE_INPUT:
            if (event.request_id && !picker.request && !app->smoke_test) {
                picker.request = event.request_id;
                SDL_ShowOpenFileDialog(file_chosen, NULL, app->window, NULL, 0, NULL, false);
                continue;
            }
            app->notice = "File selection unavailable";
            break;
        case TILEFINCH_EVENT_VIDEO:
        case TILEFINCH_EVENT_AUDIO:
#ifdef DESKTOP_MEDIA
            if (media_offer(app, &event)) continue;
            app->notice = "Use --downloads DIR to save a direct HTTPS media file first";
#else
            app->notice = "Media playback unavailable in this frontend";
#endif
            break;
        case TILEFINCH_EVENT_FRAME_SCRIPTS:
        case TILEFINCH_EVENT_PAGE_SCRIPTS: app->notice = "Large scripts skipped"; break;
        case TILEFINCH_EVENT_MEDIA_UNAVAILABLE: app->notice = event.message; break;
        }
        if (event.request_id)
            (void)tilefinch_view_answer_request(app->view, event.request_id, false);
        app->display_dirty = true;
    }
    app->sleep_ms = picker.request ? SDL_min(30u, step.next_wakeup_ms) : step.next_wakeup_ms;
#ifdef DESKTOP_MEDIA
    media_step(app);
#endif
    if (step.changes & TILEFINCH_CHANGE_FOCUS) update_input(app);
    if (step.changes & TILEFINCH_CHANGE_LOCATION) sync_page(app);
    if (step.changes & TILEFINCH_CHANGE_HISTORY) app->display_dirty = true;
    return true;
}

/* Exercise the same event queue and compositor used by the interactive
   frontend. The fixture changes this exact pixel on a real trusted click. */
static bool push_click(Desktop *app, float x, float y)
{
    SDL_Event press = {.button = {.type = SDL_EVENT_MOUSE_BUTTON_DOWN,
        .windowID = SDL_GetWindowID(app->window), .button = SDL_BUTTON_LEFT}};
    if (!SDL_RenderCoordinatesToWindow(app->renderer, x, y,
                                       &press.button.x, &press.button.y) ||
        !SDL_PushEvent(&press)) return false;
    press.type = SDL_EVENT_MOUSE_BUTTON_UP;
    return SDL_PushEvent(&press);
}

static bool smoke_long_address(Desktop *app)
{
    char text[400] = "https://example.test/";
    size_t offset = strlen(text);
    memset(text + offset, 'a', sizeof(text) - offset - 1);
    text[sizeof(text) - 1] = '\0';
    char resolved[TILEFINCH_URL_CAPACITY];
    if (!tilefinch_resolve_address(text, true, resolved, sizeof(resolved)) || strcmp(text, resolved) != 0 ||
        !tilefinch_resolve_address("http://example.test/", true, resolved, sizeof(resolved)) ||
        strcmp(resolved, "http://example.test/") != 0 ||
        tilefinch_resolve_address("ftp://example.test/", true, resolved, sizeof(resolved))) return false;
    edit_address(app, true);
    replace_address(app, text);
    if (!paint(app, false) || app->pan <= 0 ||
        strcmp(app->address, text) != 0) return false;
    address_key(app, SDLK_HOME, false, false);
    if (!paint(app, false) || app->pan != 0 || strcmp(app->address, text) != 0)
        return false;
    leave_address(app);
    return true;
}

typedef enum {
    SMOKE_DEMO, SMOKE_HISTORY, SMOKE_HOME, SMOKE_HOME_HISTORY, SMOKE_BLANK, SMOKE_AUTOFOCUS
} DesktopSmoke;

static bool smoke_open_address(Desktop *app)
{
    /* Use the address field, keyboard and Go button, not a direct URL
       navigation call. The trace serves the HTTPS URL only. */
    SDL_Event all = {.key = {.type = SDL_EVENT_KEY_DOWN, .key = SDLK_A,
                            .mod = SDL_KMOD_GUI}};
    SDL_Event input = {.text = {.type = SDL_EVENT_TEXT_INPUT,
                                .text = "async-engine.test/page"}};
    return push_click(app, 160, 18) && SDL_PushEvent(&all)
        && SDL_PushEvent(&input) && push_click(app, 775, 18);
}

static bool smoke_tabs(Desktop *app)
{
    TilefinchTab rows[2];
    key(app, &(SDL_KeyboardEvent){.key = SDLK_F10, .mod = SDL_KMOD_SHIFT});
    if (!app->menu.count || app->menu.rows[0].command != QUEUE_TAB || !paint(app, false))
        return false;
    key(app, &(SDL_KeyboardEvent){.key = SDLK_RETURN});
    if (app->menu.count || tilefinch_view_tabs(app->view, rows, 2) != 2 ||
        !rows[0].active || !rows[1].queued || app->loading) return false;
    toolbar_pointer(app, TOOL_TABS, 704, true, false);
    toolbar_pointer(app, TOOL_TABS, 704, false, false);
    if (!app->menu.can_close || !paint(app, false)) return false;
    menu_pointer(app, MENU_WIDTH - 10, ROW_HEIGHT + 2, false, true);
    menu_pointer(app, MENU_WIDTH - 10, ROW_HEIGHT + 2, false, false);
    if (tilefinch_view_tabs(app->view, NULL, 0) != 1) return false;
    key(app, &(SDL_KeyboardEvent){.key = SDLK_T, .mod = SDL_KMOD_CTRL});
    if (app->loading || tilefinch_view_tabs(app->view, rows, 2) != 2 ||
        !rows[1].active || strcmp(app->current, home_url)) return false;
    key(app, &(SDL_KeyboardEvent){.key = SDLK_W, .mod = SDL_KMOD_CTRL});
    char link[TILEFINCH_URL_CAPACITY];
    return !app->loading && tilefinch_view_tabs(app->view, NULL, 0) == 1
        && tilefinch_view_focused_link(app->view, link, sizeof(link))
        && !strcmp(link, "https://en.wikipedia.org/");
}

static bool smoke_file(Desktop *app)
{
    /* Simulate a choice of the existing demo, then a stale reply. */
    const char html[] = "<input type=file onchange='document.title=this.files[0].name'>";
    TilefinchEvent e;
    const char *files[] = {app->local_fixture, NULL};
    for (int i = 0; i < 2; ++i) {
        if (!tilefinch_view_load_html(app->view, local_url, html, sizeof(html)-1)
            || !tilefinch_view_focus(app->view, true) || !tilefinch_view_activate(app->view)
            || !tilefinch_view_poll_event(app->view, &e) || e.kind != TILEFINCH_EVENT_FILE_INPUT
            || !e.request_id) return false;
        picker.request = e.request_id;
        if (i && !show_home(app)) return false;
        file_chosen(NULL, files, 0);
        finish_picker(app);
        char title[256];
        const char *base = strrchr(files[0], '/');
        if (picker.request || tilefinch_view_pending_request(app->view)
            || !tilefinch_view_title(app->view, title, sizeof(title))
            || strcmp(title, i ? "Tilefinch Home" : (base ? base+1 : files[0]))) return false;
    }
    return true;
}

/* SDL can send both CLOSE_REQUESTED and QUIT for the last window.
   Decide once per batch, without stepping the document during the prompt. */
static bool confirm_exit(SDL_Window *window)
{
    const SDL_MessageBoxButtonData buttons[] = {
        {SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT | SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT,
         0, "Stay"},
        {0, 1, "Discard and quit"}
    };
    const SDL_MessageBoxData box = {
        .flags = SDL_MESSAGEBOX_WARNING, .window = window,
        .title = "Quit Tilefinch?", .message = "Changes you made may not be saved.",
        .numbuttons = 2, .buttons = buttons
    };
    int choice = -1;
    return SDL_ShowMessageBox(&box, &choice) && choice == 1;
}

static void finish_exit(Desktop *app, bool (*confirm)(SDL_Window *))
{
    if (!app->quit_requested) return;
    app->quit_requested = false;
    if (!tilefinch_view_should_confirm_close(app->view) || confirm(app->window))
        app->running = false;
}

static bool stay_in_smoke(SDL_Window *window)
{
    (void)window;
    return false;
}

static bool smoke_draft(Desktop *app)
{
    const char editor[] = "<input name=editor>";
    char text[180];
    memset(text, 'x', sizeof(text));
    if (!tilefinch_view_load_html(app->view, local_url, editor, sizeof(editor)-1)
        || !tilefinch_view_focus(app->view, true)
        || !tilefinch_view_insert_text(app->view, text, sizeof(text))) return false;
    handle_event(app, &(SDL_Event){.type = SDL_EVENT_WINDOW_CLOSE_REQUESTED});
    handle_event(app, &(SDL_Event){.type = SDL_EVENT_QUIT});
    if (!app->quit_requested) return false;
    finish_exit(app, stay_in_smoke);
    if (!app->running || app->quit_requested) return false;
    for (int leave = 0; leave <= 1; leave++) {
        if (!show_home(app) || !service(app, 1) || !app->menu.request
            || app->menu.count != 2 || app->menu.rows[1].command != DISCARD_DRAFT
            || !paint(app, false) || !service(app, 1)) return false;
        if (leave) key(app, &(SDL_KeyboardEvent){.key = SDLK_DOWN});
        key(app, &(SDL_KeyboardEvent){.key = leave ? SDLK_RETURN : SDLK_ESCAPE});
        if (app->menu.count || !service(app, 1)
            || strcmp(app->current, leave ? home_url : local_url)) return false;
    }
    return true;
}

static bool smoke(Desktop *app, DesktopSmoke mode, bool expect_bundle)
{
    if (mode == SMOKE_BLANK) {
        if (app->frames == 0) return true;
        TilefinchViewState state;
        if (app->shown || !tilefinch_view_state(app->view, &state) || state.page_loaded ||
            app->current[0] != '\0') return false;
        app->smoke_phase = 1;
        app->running = false;
        return true;
    }
    if (!app->shown) return true;
    if (mode == SMOKE_AUTOFOCUS) {
        if (app->smoke_phase == 0) {
            app->smoke_phase++;
            return smoke_open_address(app);
        }
        if (app->smoke_phase == 1) {
            if (app->loading || strcmp(app->current, "https://async-engine.test/page") != 0)
                return true;
            TilefinchViewState state;
            if (!tilefinch_view_state(app->view, &state)) return false;
            if (!state.editable) return true;
            /* SDL doesn't deliver real text events until native input is
               active. Check that before simulating a first typed character. */
            SDL_Event input = {.text = {.type = SDL_EVENT_TEXT_INPUT, .text = "x"}};
            if (!SDL_TextInputActive(app->window)) {
                fputs("Deferred autofocus did not enable SDL text input\n", stderr);
                return false;
            }
            if (!SDL_PushEvent(&input)) return false;
            app->smoke_phase++;
            return true;
        }
        /* The page paints green only after receiving exactly the typed value. */
        if (app->displayed_status != 0x07e0u) return true;
        app->smoke_phase++;
        app->running = false;
        return true;
    }
    if ((mode == SMOKE_HOME || mode == SMOKE_HOME_HISTORY) && app->smoke_phase == 0) {
        char link[TILEFINCH_URL_CAPACITY];
        if (strcmp(app->current, home_url) != 0 ||
            !tilefinch_view_focus(app->view, true) ||
            !tilefinch_view_focused_link(app->view, link, sizeof(link)) ||
            strcmp(link, "https://m.youtube.com/") != 0 ||
            !tilefinch_view_focus(app->view, true) ||
            !tilefinch_view_focused_link(app->view, link, sizeof(link)) ||
            strcmp(link, "https://en.wikipedia.org/") != 0) return false;
        if (mode == SMOKE_HOME && !smoke_tabs(app)) {
            fputs("Failed tab menu / focus round trip\n", stderr);
            return false;
        }
        SDL_KeyboardEvent shortcut = {.key = SDLK_F, .mod = SDL_KMOD_CTRL};
        key(app, &shortcut);
        if (!app->finding || app->address_length) return false;
        replace_address(app, "Articles");
        address_key(app, SDLK_RETURN, false, false);
        TilefinchFindResult match;
        if (app->address_edit || !tilefinch_view_find(app->view, NULL, 0, &match)
            || match.count != 1 || !tilefinch_view_find(app->view, "", 0, &match)) return false;
        if (mode == SMOKE_HOME_HISTORY) {
            app->smoke_phase = 3;
            return smoke_open_address(app);
        }
        app->smoke_phase = 1;
        app->running = false;
        return true;
    }
    bool with_history = mode == SMOKE_HISTORY || mode == SMOKE_HOME_HISTORY;
    uint16_t status = app->displayed_status;
    if (app->smoke_phase == 0) {
        SDL_Event wheel = { .wheel = {.type = SDL_EVENT_MOUSE_WHEEL, .y = -6} };
        app->smoke_phase++;
        return SDL_PushEvent(&wheel);
    }
    if (app->smoke_phase == 1 && status == 0x001fu) {
        app->smoke_phase++;
        return push_click(app, 752, BAR + 408);
    }
    if (app->smoke_phase == 2 && status == 0x07e0u) {
        if (!paint(app, true) || !smoke_long_address(app)) return false;
        app->smoke_phase++;
        if (!with_history) {
            if (!smoke_file(app)) {
                fputs("Failed file chooser / stale reply round trip\n", stderr);
                return false;
            }
            if (!smoke_draft(app)) {
                fputs("Failed leave / stay question round trip\n", stderr);
                return false;
            }
            app->running = false;
            return true;
        }
        return smoke_open_address(app);
    }
    if (app->loading || !with_history) return true;
    static const char target[] = "https://async-engine.test/page";
    if (app->smoke_phase == 3 && strcmp(app->current, target) == 0) {
        if (expect_bundle) {
            char title[64];
            if (!tilefinch_view_title(app->view, title, sizeof(title))
                || strcmp(title, "Bundle probe") != 0) return false;
            if (status != 0x07e0u) return true;
        }
        app->smoke_phase++;
        return push_click(app, 20, 18);
    }
    const char *return_url = mode == SMOKE_HOME_HISTORY ? home_url : local_url;
    if (app->smoke_phase == 4 && strcmp(app->current, return_url) == 0) {
        app->smoke_phase++;
        return push_click(app, 54, 18);
    }
    if (app->smoke_phase == 5 && strcmp(app->current, target) == 0) {
        app->smoke_phase++;
        app->running = false;
    }
    return true;
}

static unsigned parse_memory_mib(const char *text)
{
    unsigned value = 0;
    for (; *text; text++) {
        if (*text < '0' || *text > '9') return 0;
        /* The previous iteration already bounded value. */
        value = 10u * value + (unsigned) (*text - '0');
        if (value > TILEFINCH_MAX_MIB) return 0;
    }
    return value >= TILEFINCH_MIN_MIB ? value : 0;
}

static bool desktop_font_paths(char fonts[7][1024], const char *base,
                               const char *data)
{
    const char *names[] = {DESKTOP_SANS, DESKTOP_SERIF, DESKTOP_SANS_ITALIC,
        DESKTOP_SANS_BOLD, DESKTOP_SERIF_BOLD, DESKTOP_METRIC_SANS, DESKTOP_METRIC_SANS_BOLD};
    for (size_t i = 0; i < SDL_arraysize(names); i++) {
        int length = snprintf(fonts[i], sizeof(fonts[i]), "%s%sfonts/%s",
                              base, data, names[i]);
        if (length <= 0 || (size_t) length >= sizeof(fonts[i])) return false;
#ifdef DESKTOP_INSTALLED_DATA
        /* A generic or partially populated bin/fonts must not shadow the
           complete suite installed in the data directory. */
        SDL_PathInfo info;
        if (!SDL_GetPathInfo(fonts[i], &info) || info.type != SDL_PATHTYPE_FILE
            || info.size == 0) return false;
#endif
    }
    return true;
}

static void wake_desktop(void *context)
{
    SDL_Event event = {.type = *(Uint32 *)context};
    if (!SDL_HasEvent(event.type)) (void)SDL_PushEvent(&event);
}

static uint64_t desktop_clock(void *context)
{
    (void) context;
    return SDL_GetTicksNS();
}

int main(int argc, char **argv)
{
    if (!TILEFINCH_COMPATIBLE(0)) {
        fprintf(stderr, "Incompatible libtilefinch: headers %u, library %u\n",
                (unsigned)TILEFINCH_EMBED_API_VERSION, tilefinch_api_version());
        return 1;
    }
    const char *url = NULL, *path = NULL, *receipt = NULL, *trace = NULL;
    const char *session = NULL, *downloads = NULL, *media = NULL;
    TilefinchProfile profile = {0};
    unsigned memory_mib = 0;
    bool blank = false, expect_bundle = false, expect_autofocus = false;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--no-home") == 0 && !blank) { blank = true; continue; }
        if (strcmp(argv[i], "--expect-bundle") == 0 && !expect_bundle) {
            expect_bundle = true;
            continue;
        }
        if (strcmp(argv[i], "--expect-autofocus") == 0 && !expect_autofocus) {
            expect_autofocus = true;
            continue;
        }
        if (i + 1 == argc) goto usage;
        if (strcmp(argv[i], "--url") == 0 && !url && !path) url = argv[i + 1];
        else if (strcmp(argv[i], "--fixture") == 0 && !url && !path) path = argv[i + 1];
        else if (strcmp(argv[i], "--smoke") == 0 && !receipt) receipt = argv[i + 1];
        else if (strcmp(argv[i], "--trace") == 0 && !trace) trace = argv[i + 1];
        else if (!strcmp(argv[i], "--session") && !session && argv[i+1][0]) session = argv[i+1];
        else if (!strcmp(argv[i], "--downloads") && !downloads && argv[i+1][0]) downloads = argv[i+1];
        else if (!strcmp(argv[i], "--profile") && !profile.site_directory && argv[i+1][0])
            profile.site_directory = argv[i+1];
#ifdef DESKTOP_MEDIA
        else if (!strcmp(argv[i], "--media") && !media && argv[i+1][0]) media = argv[i+1];
#endif
        else if (strcmp(argv[i], "--memory-mib") == 0 && !memory_mib) {
            memory_mib = parse_memory_mib(argv[i + 1]);
            if (!memory_mib) goto usage;
        }
        else goto usage;
        i++;
    }
    if ((profile.site_directory && !url) ||
        (session && (url || blank || path || receipt)) || (receipt && downloads)
        || (receipt && url) || (trace && !receipt) || (expect_bundle && !trace)
        || (expect_autofocus && (!trace || path || expect_bundle))
        || (blank && (url || path || trace))
        || (media && (url || path || trace || blank || session)))
        goto usage;
    if (!memory_mib) memory_mib = TILEFINCH_DESKTOP_DEFAULT_MIB;
    DesktopSmoke mode = blank ? SMOKE_BLANK : expect_autofocus ? SMOKE_AUTOFOCUS :
                        trace ? (path ? SMOKE_HISTORY : SMOKE_HOME_HISTORY) :
                        path ? SMOKE_DEMO : SMOKE_HOME;
    TilefinchContext *context = NULL;
    Desktop app = { .running = true, .display_dirty = true, .smoke_test = receipt != NULL,
                    .format = SDL_PIXELFORMAT_RGB565 };
    const char *failure = "SDL initialization";
    if (!SDL_Init(SDL_INIT_VIDEO) || !SDL_CreateWindowAndRenderer(
            "Tilefinch Desktop", WIDTH, HEIGHT + BAR,
            SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY,
            &app.window, &app.renderer)) goto cleanup;
    if (!SDL_SetRenderLogicalPresentation(app.renderer, WIDTH, HEIGHT + BAR,
                                          SDL_LOGICAL_PRESENTATION_LETTERBOX)) goto cleanup;
    app.texture = SDL_CreateTexture(app.renderer, app.format,
                                    SDL_TEXTUREACCESS_STREAMING, WIDTH, HEIGHT);
    if (!app.texture) {
        app.format = SDL_PIXELFORMAT_RGBA32;
        app.texture = SDL_CreateTexture(app.renderer, app.format,
                                        SDL_TEXTUREACCESS_STREAMING, WIDTH, HEIGHT);
    }
    if (!app.texture || !SDL_SetTextureScaleMode(app.texture, SDL_SCALEMODE_NEAREST))
        goto cleanup;
    app.toolbar = SDL_CreateTexture(app.renderer, SDL_PIXELFORMAT_RGB565,
        SDL_TEXTUREACCESS_STREAMING, WIDTH, BAR);
    if (!app.toolbar || !SDL_SetTextureScaleMode(app.toolbar, SDL_SCALEMODE_NEAREST))
        goto cleanup;
    TilefinchViewConfig config;
    tilefinch_view_config_init(&config);
    config.tab_source = tab_source;
    config.resolve_pages = true;
    config.tab_user = &app;
    config.download_actions = TILEFINCH_DOWNLOAD_GENERATED |
        (downloads ? TILEFINCH_DOWNLOAD_NETWORK : 0);
#ifdef DESKTOP_MEDIA
    config.handle_media = true;
#endif
    config.handle_file_inputs = true;
    config.defer_draft_loss = true;
    config.desktop = true;
    config.media_preferences = TILEFINCH_MEDIA_POINTER_FINE | TILEFINCH_MEDIA_HOVER;
    if (tilefinch_features() & TILEFINCH_FEATURE_MULTITOUCH) {
        int count = 0;
        SDL_TouchID *devices = SDL_GetTouchDevices(&count);
        for (int i = 0; devices && i < count; ++i)
            if (SDL_GetTouchDeviceType(devices[i]) == SDL_TOUCH_DEVICE_DIRECT) {
                app.screen = devices[i];
                config.multitouch = true;
                config.media_preferences |= TILEFINCH_MEDIA_ADDITIONAL_COARSE;
                break;
            }
        SDL_free(devices);
    }
    if (profile.site_directory) config.profile = &profile;
    config.memory_bytes = memory_mib * (size_t) MIB;
    config.replay_directory = trace;
    Uint32 wake_event = SDL_RegisterEvents(1);
    TilefinchHostServices host = {.struct_size = sizeof(host), .monotonic_time_ns = desktop_clock,
        .context = &wake_event, .wake = wake_event ? wake_desktop : NULL};
    failure = "browser context";
    context = tilefinch_context_create(config.memory_bytes, &host);
    if (!context) goto cleanup;
    config.context = context;
    char error[256] = {0}, fonts[7][1024];
    const char *base = SDL_GetBasePath();
    failure = "browser data directory";
    if (!base) goto cleanup;
    failure = "bundled browser font paths";
    if (!desktop_font_paths(fonts, base, "")) {
#ifdef DESKTOP_INSTALLED_DATA
        const char *data = DESKTOP_INSTALLED_DATA;
        if (!desktop_font_paths(fonts, data[0] == '/' ? "" : base, data))
            goto cleanup;
#else
        goto cleanup;
#endif
    }
    config.sans_font_path = fonts[0];
    config.serif_font_path = fonts[1];
    config.sans_italic_font_path = fonts[2];
    config.sans_bold_font_path = fonts[3];
    config.serif_bold_font_path = fonts[4];
    config.metric_sans_font_path = fonts[5];
    config.metric_sans_bold_font_path = fonts[6];
    app.view = tilefinch_view_create(&config, error, sizeof(error));
    if (!app.view) {
        fprintf(stderr, "Engine: %s\n", error);
        failure = "engine initialization";
        goto cleanup;
    }
    if (profile.site_directory) {
        failure = "open persistent storage for initial site";
        char resolved[TILEFINCH_URL_CAPACITY];
        if (!tilefinch_resolve_address(url, false, resolved, sizeof(resolved)) ||
            !tilefinch_view_persist_site(app.view, resolved, true)) goto cleanup;
    }
    if (downloads) {
        failure = "open download directory";
        if (!tilefinch_view_open_downloads(app.view, downloads)) goto cleanup;
        app.downloads = true;
    }
    char saved[TILEFINCH_URL_CAPACITY] = {0};
    app.session = session;
    if (session && !tilefinch_view_session_target(app.view, session, saved, sizeof(saved))) {
        app.session = NULL;
        saved[0] = 0;
    }
    if (saved[0] && strcmp(saved, home_url)) {
        app.restoring = true;
        open_url(&app, saved);
        if (!app.loading) {
            app.session = NULL;
            app.restoring = false;
            if (!show_home(&app)) { failure = "default Home"; goto cleanup; }
        }
    }
#ifdef DESKTOP_MEDIA
    else if (media) {
        if (!media_start(&app, media)) { failure = "local media"; goto cleanup; }
    }
#endif
    else if (url) submit_address(&app, url, false);
    else if (path) {
        app.local_fixture = path;
        if (!tilefinch_view_navigate(app.view, local_url)) {
            failure = "local fixture";
            goto cleanup;
        }
    } else if (!blank && !show_home(&app)) {
        failure = "default Home";
        goto cleanup;
    }

    if (saved[0] && !strcmp(saved, home_url) && !tilefinch_view_restore_tabs(app.view, session))
        app.session = NULL;
    if (session && !app.session) app.notice = "Session unavailable - previous file preserved";

    failure = NULL;
    Uint64 previous = SDL_GetTicks(), start = previous;
    while (app.running) {
        SDL_Event event;
        if (SDL_WaitEventTimeout(&event, (Sint32)app.sleep_ms)) handle_event(&app, &event);
        for (unsigned i = 0; i < 63 && SDL_PollEvent(&event); i++)
            handle_event(&app, &event);
        finish_exit(&app, confirm_exit);
        if (!app.running) break;
        Uint64 now = SDL_GetTicks(), dt = now - previous;
        previous = now;
        if (!service(&app, dt > TILEFINCH_MAX_STEP_MS ? TILEFINCH_MAX_STEP_MS : (unsigned) dt)) {
            failure = "texture upload";
            break;
        }
        if (app.display_dirty && !paint(&app, false)) { failure = "presentation"; break; }
#ifdef DESKTOP_MEDIA
        if (receipt && media) {
            if (!smoke_media(&app) || now - start > SMOKE_TIMEOUT_MS) {
                failure = "media smoke";
                break;
            }
            continue;
        }
#endif
        if (receipt && (!smoke(&app, mode, expect_bundle) || now - start > SMOKE_TIMEOUT_MS)) {
            failure = "SDL scroll, click or displayed pixel smoke";
            break;
        }
    }
    unsigned expected = media ? 4u : expect_autofocus ? 3u : trace ? 6u : path ? 3u : 1u;
    if (receipt && app.smoke_phase != expected && !failure)
        failure = "incomplete smoke";
    if (!failure && app.session && !app.restoring && !tilefinch_view_save_tabs(app.view, app.session))
        failure = "session not saved";
cleanup:
    if (!tilefinch_view_destroy(app.view)) failure = "engine budget not released";
#ifdef DESKTOP_MEDIA
    player_stop(&app.player, app.player.request);
#endif
    if (context && !tilefinch_context_destroy(context)) failure = "browser context not released";
    if (receipt) {
        const char *video = SDL_GetCurrentVideoDriver();
        const char *render = app.renderer ? SDL_GetRendererName(app.renderer) : NULL;
        char report[256];
        int length = snprintf(report, sizeof(report), "%s video=%s renderer=%s frames=%u phase=%u memory-mib=%u\n",
            failure ? failure : "PASS", video ? video : "-", render ? render : "-",
            app.frames, app.smoke_phase, memory_mib);
        if (length <= 0 || (size_t) length >= sizeof(report) ||
            !SDL_SaveFile(receipt, report, (size_t) length)) failure = "smoke receipt";
    }
    if (failure) fprintf(stderr, "%s: %s\n", failure, SDL_GetError());
    SDL_DestroyTexture(app.texture);
    SDL_DestroyTexture(app.popup);
    SDL_DestroyTexture(app.toolbar);
    SDL_DestroyRenderer(app.renderer);
    SDL_DestroyWindow(app.window);
    SDL_Quit();
    return failure ? 1 : 0;
usage:
    fprintf(stderr, "usage: %s [--no-home | --url URL | --fixture HTML]"
#ifdef DESKTOP_MEDIA
                    " [--media FILE]"
#endif
                    " [--session FILE] [--downloads DIR] [--profile DIR with --url URL]"
                    " [--memory-mib %u..%u] [--smoke RECEIPT [--trace DIR [--expect-bundle]]]\n",
            argv[0], TILEFINCH_MIN_MIB, TILEFINCH_MAX_MIB);
    return 2;
}

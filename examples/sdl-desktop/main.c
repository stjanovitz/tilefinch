#include "tilefinch/browser_engine.h"
#include "tilefinch/fetch.h"
#include "tilefinch/platform.h"

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include <stdio.h>
#include <string.h>

enum {
    WIDTH = 800, HEIGHT = 480, BAR = 36,
    FONT_PX = 15, BASELINE = 23, ADDRESS_X = 79, ADDRESS_END = 746,
    MIB = 1024 * 1024, DEFAULT_MEMORY_MIB = 32,
    MIN_MEMORY_MIB = 16, MAX_MEMORY_MIB = 512, MAX_HTML = 2 * MIB,
    NAV_TIMEOUT_MS = 10000, SMOKE_TIMEOUT_MS = 5000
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
    "<h1>Tilefinch</h1><p>Open an address above or pick a site.</p>"
    "<nav aria-label='Home shortcuts'>"
    "<a href='https://m.youtube.com/'>YouTube<small>Browse video</small></a>"
    "<a href='https://en.wikipedia.org/'>Wikipedia<small>Articles and search</small></a>"
    "</nav>";
typedef struct {
    BrowserEngine *engine;
    SDL_Window *window;
    SDL_Renderer *renderer;
    SDL_Texture *texture, *toolbar;
    SDL_PixelFormat format;
    bool running, page_dirty, display_dirty, shown, loading, address_edit;
    char address[NAVIGATION_URL_LIMIT];
    char current[NAVIGATION_URL_LIMIT];
    size_t cursor, anchor, address_length;
    int pan;
    int toolbar_pressed;
    bool address_drag;
    const char *local_fixture;
    const char *notice;
    unsigned smoke_phase, frames;
} Desktop;

enum { TOOL_NONE, TOOL_BACK, TOOL_FORWARD, TOOL_ADDRESS, TOOL_GO };

static const FontFace *chrome_font(const Desktop *app)
{
    return browser_engine_font_face(app->engine, FONT_SANS);
}

static void sync_page(Desktop *app)
{
    char url[NAVIGATION_URL_LIMIT];
    (void) browser_engine_current_entry(app->engine, url, sizeof(url), NULL);
    if (strcmp(url, app->current) != 0) {
        memcpy(app->current, url, strlen(url) + 1);
        app->display_dirty = true;
    }
}

static void update_input(Desktop *app)
{
    ControllerTextInputInfo field;
    bool accept = app->address_edit ||
        (browser_engine_text_input_info(app->engine, &field) && field.editable);
    if (accept == SDL_TextInputActive(app->window)) return;
    if (accept) (void) SDL_StartTextInput(app->window);
    else (void) SDL_StopTextInput(app->window);
}

static void edit_address(Desktop *app, bool select_all)
{
    if (!app->address_edit) {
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
    app->address_edit = app->address_drag = false;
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

static void open_url(Desktop *app, const char *url, bool record_history)
{
    if (SDL_strncasecmp(url, "https://", 8) != 0 &&
        SDL_strncasecmp(url, "http://", 7) != 0) {
        app->notice = "Enter an http:// or https:// address";
        app->display_dirty = true;
        return;
    }
    nav_started(app, browser_engine_begin_navigation_url(
        app->engine, url, MAX_HTML, NAV_TIMEOUT_MS, record_history));
}

static bool show_home(Desktop *app, bool from_history)
{
    bool ok = from_history
        ? browser_engine_commit_history_html(app->engine, home_url, home_html,
                                             sizeof(home_html) - 1u)
        : browser_engine_commit_html(app->engine, home_url, home_html,
                                     sizeof(home_html) - 1u, true);
    if (ok) {
        app->notice = NULL;
        app->page_dirty = true;
        sync_page(app);
    }
    return ok;
}

static bool address_url(const char *input, char url[NAVIGATION_URL_LIMIT])
{
    while (*input == ' ' || *input == '\t') input++;
    size_t length = strlen(input);
    while (length && (input[length - 1] == ' ' || input[length - 1] == '\t')) length--;
    if (!length) return false;
    const char *prefix = "https://";
    if (SDL_strncasecmp(input, "https://", 8) == 0 ||
        SDL_strncasecmp(input, "http://", 7) == 0) prefix = "";
    else if (input[0] == '/' && input[1] == '/') prefix = "https:";
    else {
        /* A bare host:port is not a scheme. Don't reinterpret other schemes
           (or relative paths) as a web address. */
        size_t host = strcspn(input, "/?#");
        if (!host) return false;
        const char *colon = memchr(input, ':', host);
        if (colon && input[0] != '[') {
            size_t at = (size_t) (colon - input) + 1;
            if (at == host) return false;
            for (; at < host; at++)
                if (input[at] < '0' || input[at] > '9') return false;
        }
    }
    for (size_t i = 0; i < length; i++)
        if ((unsigned char) input[i] <= ' ' || input[i] == '\\' ||
            (unsigned char) input[i] == 0x7f) return false;
    size_t n = strlen(prefix);
    if (length >= NAVIGATION_URL_LIMIT - n) return false;
    memcpy(url, prefix, n);
    memcpy(url + n, input, length);
    url[n + length] = '\0';
    return true;
}

static void submit_address(Desktop *app, const char *text)
{
    char url[NAVIGATION_URL_LIMIT];
    if (!address_url(text, url)) {
        app->notice = "Enter a valid web address";
        app->display_dirty = true;
        return;
    }
    leave_address(app);
    if (strcmp(url, home_url) == 0) {
        if (!app->loading && strcmp(app->current, home_url) != 0 && !show_home(app, false)) {
            app->notice = "Could not show Home";
            app->display_dirty = true;
        }
    } else open_url(app, url, true);
}

static bool fixture(Desktop *app, const char *path, bool from_history);

static void history(Desktop *app, bool forward)
{
    char url[NAVIGATION_URL_LIMIT];
    if (app->loading || !browser_engine_history_peek(
        app->engine, forward, url, sizeof(url))) return;
    leave_address(app);
    bool home = strcmp(url, home_url) == 0;
    if (home || (app->local_fixture && strcmp(url, local_url) == 0)) {
        if (!browser_engine_history_step(app->engine, forward, NULL, NULL)) return;
        if (!(home ? show_home(app, true) : fixture(app, app->local_fixture, true))) {
            (void) browser_engine_history_step_rollback(app->engine, forward);
            app->notice = "Could not reopen local page";
        } else app->notice = NULL;
        sync_page(app);
    } else nav_started(app, browser_engine_begin_navigation_history(
        app->engine, forward, MAX_HTML, NAV_TIMEOUT_MS));
}

static void run_action(Desktop *app, const ControllerAction *action)
{
    if (action->type == CONTROLLER_ACTION_NAVIGATE ||
        action->type == CONTROLLER_ACTION_FORM_SUBMIT) {
        nav_started(app, browser_engine_begin_navigation_action(
            app->engine, action, MAX_HTML, NAV_TIMEOUT_MS));
    } else if (action->type == CONTROLLER_ACTION_MEDIA) {
        app->notice = "Native media is not wired in this prototype";
        app->display_dirty = true;
    }
}

static void activate(Desktop *app)
{
    ControllerAction action;
    if (browser_engine_activate(app->engine, &action)) run_action(app, &action);
    (void) browser_engine_adopt_script_text_focus(app->engine);
    app->page_dirty = true;
    update_input(app);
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

static void address_key(Desktop *app, SDL_Keycode code, bool command, bool shift)
{
    if (code == SDLK_RETURN || code == SDLK_KP_ENTER) submit_address(app, app->address);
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

static void key(Desktop *app, const SDL_KeyboardEvent *event)
{
    bool command = (event->mod & (SDL_KMOD_CTRL | SDL_KMOD_GUI)) != 0;
    SDL_Keycode code = event->key;
    browser_engine_note_user_input(app->engine);
    if (command && code == SDLK_L) {
        edit_address(app, true);
    } else if (code == SDLK_ESCAPE) {
        if (app->address_edit) leave_address(app);
        else if (app->loading) browser_engine_cancel_navigation(app->engine, "Cancelled");
        app->display_dirty = true;
    } else if (app->address_edit) {
        address_key(app, code, command, (event->mod & SDL_KMOD_SHIFT) != 0);
    } else if ((event->mod & SDL_KMOD_ALT) &&
               (code == SDLK_LEFT || code == SDLK_RIGHT)) {
        history(app, code == SDLK_RIGHT);
    } else if (code == SDLK_TAB) {
        app->page_dirty |= browser_engine_focus_move(
            app->engine, !(event->mod & SDL_KMOD_SHIFT));
    } else if (code == SDLK_RETURN || code == SDLK_KP_ENTER) {
        activate(app);
    } else if (code == SDLK_BACKSPACE) {
        app->page_dirty |= browser_engine_backspace(app->engine);
    } else if (code == SDLK_PAGEUP || code == SDLK_PAGEDOWN ||
               code == SDLK_UP || code == SDLK_DOWN) {
        int amount = code == SDLK_PAGEUP || code == SDLK_PAGEDOWN ? HEIGHT - 32 : 40;
        if (code == SDLK_PAGEUP || code == SDLK_UP) amount = -amount;
        app->page_dirty |= browser_engine_scroll_by(app->engine, amount);
    }
    update_input(app);
}

static int address_width(const Desktop *app, size_t bytes)
{
    return font_text_width(chrome_font(app), app->address, bytes, FONT_PX, false);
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
           x < 754 ? TOOL_ADDRESS : TOOL_GO;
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
            else if (tool == TOOL_GO && app->address_edit)
                submit_address(app, app->address);
        }
    }
    app->display_dirty = true;
}

static void pointer(Desktop *app, SDL_Event *event)
{
    if (!SDL_ConvertEventToRenderCoordinates(app->renderer, event)) return;
    bool move = event->type == SDL_EVENT_MOUSE_MOTION;
    bool down = event->type == SDL_EVENT_MOUSE_BUTTON_DOWN;
    if (!move && event->button.button != SDL_BUTTON_LEFT) return;
    float x = move ? event->motion.x : event->button.x;
    float y = move ? event->motion.y : event->button.y;
    int tool = tool_at(x, y);
    if (tool != TOOL_NONE || app->toolbar_pressed != TOOL_NONE) {
        if (down) browser_engine_note_user_input(app->engine);
        toolbar_pointer(app, tool, x, down, move);
        if (!down && !move)
            (void) browser_engine_pointer_event(app->engine, CONTROLLER_POINTER_CANCEL,
                                                0, 0, NULL, NULL);
        return;
    }
    if (!(x >= 0 && x < WIDTH && y >= BAR && y < BAR + HEIGHT)) {
        if (!down && !move)
            (void) browser_engine_pointer_event(app->engine, CONTROLLER_POINTER_CANCEL,
                                                0, 0, NULL, NULL);
        return;
    }
    if (down) {
        browser_engine_note_user_input(app->engine);
        if (app->address_edit) leave_address(app);
    }
    bool fire = false, changed = false;
    ControllerPointerPhase phase = move ? CONTROLLER_POINTER_MOVE
        : down ? CONTROLLER_POINTER_DOWN : CONTROLLER_POINTER_UP;
    if (browser_engine_pointer_event(app->engine, phase, (int) x, (int) y - BAR,
                                     &fire, &changed)) {
        if (fire) activate(app);
        app->page_dirty |= changed || !move;
    }
    update_input(app);
}

static void handle_event(Desktop *app, SDL_Event *event)
{
    switch (event->type) {
    case SDL_EVENT_QUIT:
    case SDL_EVENT_WINDOW_CLOSE_REQUESTED: app->running = false; break;
    case SDL_EVENT_WINDOW_EXPOSED:
    case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED: app->display_dirty = true; break;
    case SDL_EVENT_WINDOW_FOCUS_LOST:
        app->toolbar_pressed = TOOL_NONE;
        app->address_drag = false;
        (void) browser_engine_pointer_event(app->engine, CONTROLLER_POINTER_CANCEL,
                                            0, 0, NULL, NULL);
        break;
    case SDL_EVENT_KEY_DOWN: key(app, &event->key); break;
    case SDL_EVENT_TEXT_INPUT:
        if (app->address_edit) replace_address(app, event->text.text);
        else app->page_dirty |= browser_engine_insert_text(
            app->engine, event->text.text, strlen(event->text.text));
        break;
    case SDL_EVENT_MOUSE_WHEEL: {
        float wheel = event->wheel.y;
        if (event->wheel.direction == SDL_MOUSEWHEEL_FLIPPED) wheel = -wheel;
        if (!(wheel >= -30)) wheel = -30;
        if (wheel > 30) wheel = 30;
        app->page_dirty |= browser_engine_scroll_by(app->engine, (int) (-wheel * 80));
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

static bool upload(Desktop *app)
{
    size_t count = 0;
    const uint16_t *src = browser_engine_framebuffer(app->engine, &count);
    void *dst = NULL;
    int pitch = 0, row = WIDTH * (int) sizeof(*src);
    if (src == NULL || count != WIDTH * HEIGHT ||
        !SDL_LockTexture(app->texture, NULL, &dst, &pitch)) return false;
    bool ok = true;
    if (app->format == SDL_PIXELFORMAT_RGB565) {
        if (pitch < row) ok = false;
        else for (int y = 0; y < HEIGHT; y++)
            memcpy((char *) dst + y * pitch, src + y * WIDTH, (size_t) row);
    } else {
        ok = SDL_ConvertPixels(WIDTH, HEIGHT, SDL_PIXELFORMAT_RGB565, src, row,
                               app->format, dst, pitch);
    }
    SDL_UnlockTexture(app->texture);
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
    const FontFace *face = chrome_font(app);
    int pen = x * 64;
    unsigned last = 0;
    size_t remain = strlen(text);
    while (remain != 0 && pen / 64 < clip_right + FONT_PX) {
        unsigned cp;
        size_t used = font_utf8_next(text, remain, &cp);
        if (!used) break;
        text += used;
        remain -= used;
        if (font_codepoint_default_ignorable(cp)) continue;
        if (last) pen += font_kerning_fixed(face, last, cp, FONT_PX);
        last = cp;
        FontGlyph glyph = {0};
        if (!font_glyph_load(face, cp, FONT_PX, false, &glyph)) continue;
        int left = (pen + 32) / 64 + glyph.x_offset;
        int top = BASELINE + glyph.y_offset;
        pen += glyph.advance_fixed;
        for (int gy = 0; gy < glyph.height && glyph.pixels; gy++) {
            int dy = top + gy;
            if (dy < 0 || dy >= BAR) continue;
            for (int gx = 0; gx < glyph.width; gx++) {
                int dx = left + gx;
                if (dx < clip_left || dx >= clip_right) continue;
                unsigned a = glyph.pixels[gy * glyph.width + gx];
                uint16_t *out = &pixels[dy * pitch + dx];
                unsigned bg = *out, fr = dark ? 18 : 31, fg = dark ? 40 : 63;
                unsigned r = ((bg >> 11) * (255 - a) + fr * a + 127) / 255;
                unsigned g = (((bg >> 5) & 63) * (255 - a) + fg * a + 127) / 255;
                unsigned b = ((bg & 31) * (255 - a) + fr * a + 127) / 255;
                *out = (uint16_t) ((r << 11) | (g << 5) | b);
            }
        }
        font_glyph_destroy(face, &glyph);
    }
}

static bool paint_toolbar(Desktop *app)
{
    void *raw;
    int bytes;
    if (!SDL_LockTexture(app->toolbar, NULL, &raw, &bytes)) return false;
    uint16_t *pixels = raw;
    int pitch = bytes / 2;
    fill(pixels, pitch, 0, 0, WIDTH, BAR, 0x18e5);
    char history_url[NAVIGATION_URL_LIMIT];
    bool back = !app->loading && browser_engine_history_peek(
        app->engine, false, history_url, sizeof(history_url));
    bool forward = !app->loading && browser_engine_history_peek(
        app->engine, true, history_url, sizeof(history_url));
    fill(pixels, pitch, 4, 5, 30, 26, back ? 0x39cc : 0x2147);
    fill(pixels, pitch, 39, 5, 30, 26, forward ? 0x39cc : 0x2147);
    fill(pixels, pitch, 72, 5, 680, 26, app->address_edit ? 0x5576 : 0x6b8e);
    fill(pixels, pitch, 73, 6, 678, 24, 0x10c4);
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
    if (!SDL_SetRenderDrawColor(app->renderer, 21, 25, 34, 255) ||
        !SDL_RenderClear(app->renderer)) return false;
    SDL_FRect viewport = {0, BAR, WIDTH, HEIGHT};
    if (app->shown &&
        !SDL_RenderTexture(app->renderer, app->texture, NULL, &viewport)) return false;
    /* Don't expose possibly sensitive URL paths (or form text) in the title. */
    (void) SDL_SetWindowTitle(app->window, app->notice ? app->notice : "Tilefinch Desktop");
    if (!paint_toolbar(app)) return false;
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

static void service(Desktop *app, unsigned dt)
{
    BrowserEngine *engine = app->engine;
    if (app->loading) {
        const BrowserNavigationJobQuota quota = { .load = {
            .fetch = {.maximum_body_bytes = 32 * 1024, .maximum_body_callbacks = 4,
                      .maximum_time_us = 2000},
            .maximum_parser_body_bytes = 32 * 1024, .maximum_parser_time_us = 2000
        }};
        BrowserNavigationJobStatus status = browser_engine_pump_navigation(engine, &quota);
        if (status != BROWSER_NAVIGATION_JOB_PENDING) {
            app->loading = false;
            app->display_dirty = true;
            app->page_dirty |= status == BROWSER_NAVIGATION_JOB_SUCCEEDED;
            app->notice = status == BROWSER_NAVIGATION_JOB_SUCCEEDED ? NULL :
                status == BROWSER_NAVIGATION_JOB_CANCELLED ? "Cancelled" : "Page unavailable";
            sync_page(app);
            update_input(app);
        }
    }
    if (!browser_engine_page_loaded(engine)) return;
    bool changed = false;
    if (browser_engine_advance_runtime(engine, dt, 4, &changed))
        app->page_dirty |= changed;
    if (!app->loading) {
        ControllerAction action;
        char url[NAVIGATION_URL_LIMIT];
        bool record_history = false;
        if (browser_engine_take_script_form_submission(engine, &action))
            run_action(app, &action);
        else if (browser_engine_take_script_navigation(
                     engine, url, sizeof(url), &record_history))
            open_url(app, url, record_history);
        else if (browser_engine_take_refresh_navigation(engine, url, sizeof(url))
                 == NAVIGATION_REFRESH_TAKE_NAVIGATE)
            open_url(app, url, false);
    }
    if (!app->loading && !app->page_dirty &&
        browser_engine_run_idle_work(engine, &changed)) app->page_dirty |= changed;
    app->page_dirty |= browser_engine_canvas_frame_pending(engine);
    sync_page(app);
}

static bool fixture(Desktop *app, const char *path, bool from_history)
{
    Budget *budget = browser_engine_budget(app->engine);
    unsigned char *html = NULL;
    size_t length = 0;
    if (!tilefinch_platform_read_asset(budget, path, MAX_HTML, &html, &length))
        return false;
    bool ok = from_history
        ? browser_engine_commit_history_html(app->engine, local_url, (const char *) html, length)
        : browser_engine_commit_html(app->engine, local_url, (const char *) html, length, true);
    budget_free(budget, html);
    if (ok) {
        app->page_dirty = true;
        sync_page(app);
    }
    return ok;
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
    char resolved[NAVIGATION_URL_LIMIT];
    if (!address_url(text, resolved) || strcmp(text, resolved) != 0 ||
        !address_url("http://example.test/", resolved) ||
        strcmp(resolved, "http://example.test/") != 0 ||
        address_url("ftp://example.test/", resolved)) return false;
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
    SMOKE_DEMO, SMOKE_HISTORY, SMOKE_HOME, SMOKE_HOME_HISTORY, SMOKE_BLANK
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

static bool smoke(Desktop *app, DesktopSmoke mode, bool expect_bundle)
{
    if (mode == SMOKE_BLANK) {
        if (app->frames == 0) return true;
        if (app->shown || browser_engine_page_loaded(app->engine) ||
            app->current[0] != '\0') return false;
        app->smoke_phase = 1;
        app->running = false;
        return true;
    }
    const uint16_t *pixels = browser_engine_framebuffer(app->engine, NULL);
    if (!app->shown || !pixels) return true;
    if ((mode == SMOKE_HOME || mode == SMOKE_HOME_HISTORY) && app->smoke_phase == 0) {
        ControllerAction action;
        if (strcmp(app->current, home_url) != 0 ||
            !browser_engine_focus_move(app->engine, true) ||
            !browser_engine_activate(app->engine, &action) ||
            action.type != CONTROLLER_ACTION_NAVIGATE ||
            strcmp(action.url, "https://m.youtube.com/") != 0 ||
            !browser_engine_focus_move(app->engine, true) ||
            !browser_engine_activate(app->engine, &action) ||
            action.type != CONTROLLER_ACTION_NAVIGATE ||
            strcmp(action.url, "https://en.wikipedia.org/") != 0) return false;
        if (mode == SMOKE_HOME_HISTORY) {
            app->smoke_phase = 3;
            return smoke_open_address(app);
        }
        app->smoke_phase = 1;
        app->running = false;
        return true;
    }
    bool with_history = mode == SMOKE_HISTORY || mode == SMOKE_HOME_HISTORY;
    uint16_t status = pixels[36 * WIDTH + 16];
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
            app->running = false;
            return true;
        }
        return smoke_open_address(app);
    }
    if (app->loading || !with_history) return true;
    static const char target[] = "https://async-engine.test/page";
    if (app->smoke_phase == 3 && strcmp(app->current, target) == 0) {
        if (expect_bundle) {
            BrowserViewSnapshot view;
            if (!browser_engine_view_snapshot(app->engine, &view)
                || strcmp(view.title, "Bundle probe") != 0) return false;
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
        if (value > MAX_MEMORY_MIB) return 0;
    }
    return value >= MIN_MEMORY_MIB ? value : 0;
}

int main(int argc, char **argv)
{
    const char *url = NULL, *path = NULL, *receipt = NULL, *trace = NULL;
    unsigned memory_mib = 0;
    bool blank = false, expect_bundle = false;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--no-home") == 0 && !blank) { blank = true; continue; }
        if (strcmp(argv[i], "--expect-bundle") == 0 && !expect_bundle) {
            expect_bundle = true;
            continue;
        }
        if (i + 1 == argc) goto usage;
        if (strcmp(argv[i], "--url") == 0 && !url && !path) url = argv[i + 1];
        else if (strcmp(argv[i], "--fixture") == 0 && !url && !path) path = argv[i + 1];
        else if (strcmp(argv[i], "--smoke") == 0 && !receipt) receipt = argv[i + 1];
        else if (strcmp(argv[i], "--trace") == 0 && !trace) trace = argv[i + 1];
        else if (strcmp(argv[i], "--memory-mib") == 0 && !memory_mib) {
            memory_mib = parse_memory_mib(argv[i + 1]);
            if (!memory_mib) goto usage;
        }
        else goto usage;
        i++;
    }
    if ((receipt && url) || (trace && !receipt) || (expect_bundle && !trace)
        || (blank && (url || path || trace)))
        goto usage;
    if (!memory_mib) memory_mib = DEFAULT_MEMORY_MIB;
    DesktopSmoke mode = blank ? SMOKE_BLANK :
                        trace ? (path ? SMOKE_HISTORY : SMOKE_HOME_HISTORY) :
                        path ? SMOKE_DEMO : SMOKE_HOME;
    bool replaying = false;
    Desktop app = { .running = true, .display_dirty = true,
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
    const BrowserDeviceProfile profile = {
        .name = "SDL3 desktop", .framebuffer_width = WIDTH, .framebuffer_height = HEIGHT,
        .navigation_viewport_width = WIDTH,
        .recommended_memory_limit = memory_mib * (size_t) MIB,
        .maximum_tile_capacity = 40
    };
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.javascript.enabled = true;
    config.javascript.document_scripts_enabled = true;
    config.resources.enabled = true;
    if (memory_mib >= DEFAULT_MEMORY_MIB) {
        /* Match the bounded browser profile for a single app bundle or font.
           Keep total resource quotas and the explicit low-memory mode. */
        config.javascript.maximum_file_bytes = BROWSER_PSP_APP_SCRIPT_FILE_KB * 1024u;
        config.resources.maximum_font_file_bytes = config.resources.maximum_font_bytes;
    }
    if (memory_mib > DEFAULT_MEMORY_MIB) {
        config.javascript.heap_limit = 8u * MIB;
        config.maximum_detached_image_bytes = 12u * MIB;
        (void) browser_config_apply_script_limits(
            &config, SCRIPT_EXECUTION_PROFILE_LAB, 128u, 16u * MIB, 4u * MIB);
    }
    config.tile_capacity = 40;
    config.maximum_document_bytes = MAX_HTML;
    config.canvas_2d = (Canvas2DLimits) {WIDTH, HEIGHT, WIDTH * HEIGHT * 4u, 4 * 1024 * 1024u};
    char error[256] = {0}, fonts[7][1024];
    const char *base = SDL_GetBasePath();
    const char *names[] = {DESKTOP_SANS, DESKTOP_SERIF, DESKTOP_SANS_ITALIC,
        DESKTOP_SANS_BOLD, DESKTOP_SERIF_BOLD, DESKTOP_METRIC_SANS, DESKTOP_METRIC_SANS_BOLD};
    failure = "browser data directory";
    if (!base) goto cleanup;
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        int length = snprintf(fonts[i], sizeof(fonts[i]), "%sfonts/%s", base, names[i]);
        if (length <= 0 || (size_t) length >= sizeof(fonts[i])) goto cleanup;
    }
    failure = "browser font configuration";
    if (!browser_config_set_font_paths(&config, fonts[0], fonts[1], fonts[2], fonts[3],
                                      fonts[4], fonts[5], fonts[6], 3u * 1024u * 1024u))
        goto cleanup;
    app.engine = browser_engine_create(&config, error, sizeof(error));
    if (!app.engine) {
        fprintf(stderr, "Engine: %s\n", error);
        failure = "engine initialization";
        goto cleanup;
    }
    const FontFace *face = chrome_font(&app);
    failure = "bundled browser font";
    if (!face || !face->loaded || !font_face_has_codepoint(face, 'e')) goto cleanup;
    if (trace) {
        failure = "offline history trace";
        replaying = fetch_trace_replay_begin_response_keyed(trace, error, sizeof(error));
        if (!replaying) goto cleanup;
    }
    browser_engine_set_defer_script_navigation(app.engine, true);
    if (url) submit_address(&app, url);
    else if (path) {
        app.local_fixture = path;
        if (!fixture(&app, path, false)) {
            failure = "local fixture";
            goto cleanup;
        }
    } else if (!blank && !show_home(&app, false)) {
        failure = "default Home";
        goto cleanup;
    }

    failure = NULL;
    Uint64 previous = SDL_GetTicks(), start = previous;
    while (app.running) {
        SDL_Event event;
        if (SDL_WaitEventTimeout(&event, 16)) handle_event(&app, &event);
        for (unsigned i = 0; i < 63 && SDL_PollEvent(&event); i++)
            handle_event(&app, &event);
        if (!app.running) break;
        Uint64 now = SDL_GetTicks(), dt = now - previous;
        previous = now;
        service(&app, dt > 100 ? 100u : (unsigned) dt);
        if (app.page_dirty && browser_engine_page_loaded(app.engine)) {
            BrowserRenderJobStatus result =
                browser_engine_render_frame_bounded(app.engine, 3500, 4);
            if (result == BROWSER_RENDER_JOB_COMPLETE) {
                if (!upload(&app)) { failure = "texture upload"; break; }
                app.shown = app.display_dirty = true;
            }
            if (result != BROWSER_RENDER_JOB_PENDING) app.page_dirty = false;
        }
        if (app.display_dirty && !paint(&app, false)) { failure = "presentation"; break; }
        if (receipt && (!smoke(&app, mode, expect_bundle) || now - start > SMOKE_TIMEOUT_MS)) {
            failure = "SDL scroll, click or displayed pixel smoke";
            break;
        }
    }
    unsigned expected = trace ? 6u : mode == SMOKE_DEMO ? 3u : 1u;
    if (receipt && app.smoke_phase != expected && !failure)
        failure = "incomplete smoke";
cleanup:
    if (app.engine) {
        BrowserEngineMetrics retired;
        if (!browser_engine_shutdown(app.engine) ||
            !browser_engine_metrics(app.engine, &retired) ||
            retired.budget_current != 0 || retired.budget_active_allocations != 0)
            failure = "engine budget not released";
        browser_engine_destroy(app.engine);
    }
    if (replaying) fetch_trace_end();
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
    SDL_DestroyTexture(app.toolbar);
    SDL_DestroyRenderer(app.renderer);
    SDL_DestroyWindow(app.window);
    SDL_Quit();
    return failure ? 1 : 0;
usage:
    fprintf(stderr, "usage: %s [--no-home | --url URL | --fixture HTML]"
                    " [--memory-mib %u..%u] [--smoke RECEIPT [--trace DIR [--expect-bundle]]]\n",
            argv[0], MIN_MEMORY_MIB, MAX_MEMORY_MIB);
    return 2;
}

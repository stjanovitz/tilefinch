#include "tilefinch/psp_tabs.h"
#include "tilefinch/browser_tab_flow.h"
#include "tilefinch/psp_link_actions.h"
#include "tilefinch/psp_image_gallery.h"
#include "device_view_fixture.h"
#include "tilefinch/browser_report.h"
#include "tilefinch/captive_portal.h"
#include "tilefinch/platform.h"
#include "tilefinch/page_services.h"
#include "tilefinch/storage.h"
#include "tilefinch/site_adapter.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define CHECK(value) do { if (!(value)) { \
    fprintf(stderr, "tab lifecycle: %d: %s\n", __LINE__, #value); return 1; \
} } while (0)


static int test_local_action_document(void)
{
    BrowserConfig config;
    CHECK(browser_config_init_psp(&config, BROWSER_PSP_MEMORY_REALISTIC));
    TilefinchView *v = tilefinch_device_create(&config, NULL, 0);
    const char *url = "https://reader.example/";
    const char *html = "<a href='tilefinch://retry'>Try again</a>";
    CHECK(v && tilefinch_view_commit_local_html(v, url, html, strlen(html), true, false));
    CHECK(!tilefinch_view_is_network_document(v));
    CHECK(browser_engine_commit_html(tilefinch_view_engine(v), url, html, strlen(html), true));
    CHECK(tilefinch_view_is_network_document(v));
    CHECK(tilefinch_view_destroy(v));
    return 0;
}

static MediaCaptureVerdict mic_start(void *opaque, MediaCaptureFormat *format)
{
    (void)format;
    ++*(unsigned *)opaque;
    return MEDIA_CAPTURE_GRANTED;
}

static int test_text_picker(void)
{
    BrowserConfig config;
    CHECK(browser_config_init_psp(&config, BROWSER_PSP_MEMORY_REALISTIC));
    TilefinchView *v = tilefinch_device_create(&config, NULL, 0);
    BrowserEngine *e = tilefinch_view_engine(v);
    CHECK(e);
    static const char page[] = "<!doctype html><meta charset=utf-8>"
        "<p>Alpha <b>bravo</b> cafe&#769;</p>"
        "<input value='private'><span hidden>hidden</span>"
        "<p>Delta</p><div style='height:800px'></div><p>Last</p>";
    CHECK(browser_engine_commit_html(e, "https://reader.example/", page, sizeof(page)-1, true));
    const TilefinchSelection *s;
    CHECK(tilefinch_view_selection_begin(v, 0, 0) && (s = tilefinch_view_selection(v, NULL)) && s->count && !strcmp(s->text, "Alpha"));
    CHECK(psp_selection_input(v, PSP_UI_BUTTON_RELOAD) == PSP_SELECTION_ACTIONS
          && !s->extending && !strcmp(s->text, "Alpha"));
    CHECK(psp_selection_input(v, PSP_UI_BUTTON_RIGHT) == PSP_SELECTION_DRAW
          && !strcmp(s->text, "bravo"));
    CHECK(psp_selection_input(v, PSP_UI_BUTTON_CONFIRM) == PSP_SELECTION_DRAW);
    CHECK(psp_selection_input(v, PSP_UI_BUTTON_LEFT) == PSP_SELECTION_DRAW
          && !strcmp(s->text, "Alpha bravo"));
    CHECK(psp_selection_input(v, PSP_UI_BUTTON_RELOAD) == PSP_SELECTION_ACTIONS);
    PspContextMenu menu;
    psp_context_selection(&menu, s->text);
    CHECK(menu.count == 4 && menu.actions[0] == PSP_CONTEXT_SEARCH
          && menu.actions[3] == PSP_CONTEXT_FIND);
    char address[NAVIGATION_URL_LIMIT];
    CHECK(psp_selection_destination(PSP_CONTEXT_SEARCH, s->text, BROWSER_SEARCH_CUSTOM,
          "https://search.example/find?q=%s", address, sizeof(address))
          && !strcmp(address, "https://search.example/find?q=Alpha%20bravo"));
    CHECK(psp_selection_destination(PSP_CONTEXT_WIKIPEDIA, "example.org", BROWSER_SEARCH_CUSTOM,
          NULL, address, sizeof(address))
          && !strcmp(address, "https://en.wikipedia.org/w/index.php?search=example.org"));
    CHECK(psp_selection_destination(PSP_CONTEXT_YOUTUBE, s->text, BROWSER_SEARCH_BING,
          NULL, address, sizeof(address))
          && !strcmp(address, "https://m.youtube.com/results?search_query=Alpha%20bravo"));
    CHECK(!psp_selection_destination(PSP_CONTEXT_SEARCH, s->text, BROWSER_SEARCH_CUSTOM,
          NULL, address, sizeof(address)));
    CHECK(!psp_selection_destination(PSP_CONTEXT_OPEN, "about:blank", BROWSER_SEARCH_GOOGLE,
          NULL, address, sizeof(address)));
    psp_context_selection(&menu, "https://reader.example/");
    CHECK(menu.count == 5 && menu.actions[4] == PSP_CONTEXT_OPEN);
    CHECK(psp_selection_destination(PSP_CONTEXT_OPEN, "https://reader.example/",
          BROWSER_SEARCH_GOOGLE, NULL, address, sizeof(address))
          && !strcmp(address, "https://reader.example/"));
    CHECK(psp_selection_destination(PSP_CONTEXT_SEARCH, "https://reader.example/",
          BROWSER_SEARCH_BING, NULL, address, sizeof(address))
          && strstr(address, "/search?q=https%3A%2F%2Freader.example%2F"));
    CHECK(psp_selection_input(v, PSP_UI_BUTTON_CONFIRM) == PSP_SELECTION_COPY);
    Budget budget;
    budget_init(&budget, 4096);
    char *clipboard = NULL;
    CHECK(psp_text_copy(&budget, &clipboard, s->text));
    budget.limit = budget.current;
    CHECK(!psp_text_copy(&budget, &clipboard, "replacement") && !strcmp(clipboard, "Alpha bravo"));
    budget_free(&budget, clipboard);
    CHECK(!budget.current);
    CHECK(tilefinch_view_selection_begin(v, 0, 0) && (s = tilefinch_view_selection(v, NULL)));
    CHECK(tilefinch_view_selection_move(v, TILEFINCH_NEXT_WORD)
          && tilefinch_view_selection_move(v, TILEFINCH_NEXT_WORD)
          && !strcmp(s->text, "cafe\xcc\x81"));
    CHECK(psp_selection_input(v, PSP_UI_BUTTON_PAGE_DOWN) == PSP_SELECTION_DRAW
          && !strcmp(s->text, "e\xcc\x81"));
    CHECK(tilefinch_view_selection_move(v, TILEFINCH_SET_ANCHOR)
          && tilefinch_view_selection_move(v, TILEFINCH_NEXT_WORD));
    CHECK(!strcmp(s->text, "e\xcc\x81 Delta"));
    CHECK(psp_selection_input(v, PSP_UI_BUTTON_DOWN) == PSP_SELECTION_DRAW
          && s->scroll > 0 && strstr(s->text, "Last"));
    TilefinchFrame preview;
    CHECK(tilefinch_view_selection(v, &preview) == s && preview.pixels);
    CHECK(!navigation_current(browser_engine_navigation_view(e))->scroll_y);
    CHECK(psp_selection_input(v, PSP_UI_BUTTON_CANCEL | PSP_UI_BUTTON_CONFIRM)
          == PSP_SELECTION_CANCEL);
    CHECK(browser_engine_render_frame(e, NULL));
    CHECK(!navigation_current(browser_engine_navigation_view(e))->scroll_y);
    static const char split[] = "<span>book</span><b>mark</b><br><br><br><i>article</i>";
    CHECK(browser_engine_commit_html(e, "https://reader.example/split", split,
                                     sizeof(split)-1, true));
    CHECK(tilefinch_view_selection_begin(v, 0, 0) && (s = tilefinch_view_selection(v, NULL))
          && tilefinch_view_selection_move(v, TILEFINCH_SET_ANCHOR)
          && tilefinch_view_selection_move(v, TILEFINCH_NEXT_WORD)
          && tilefinch_view_selection_move(v, TILEFINCH_NEXT_WORD)
          && !strcmp(s->text, "bookmark article"));
    char long_page[1200] = "<p>";
    for (int i = 0; i < 100; ++i) strcat(long_page, "abcdefgh ");
    CHECK(browser_engine_commit_html(e, "https://reader.example/long",
                                     long_page, strlen(long_page), true));
    CHECK(tilefinch_view_selection_begin(v, 0, 0) && (s = tilefinch_view_selection(v, NULL))
          && tilefinch_view_selection_move(v, TILEFINCH_SET_ANCHOR));
    for (int i = 0; i < 95 && !s->limit; ++i)
        CHECK(tilefinch_view_selection_move(v, TILEFINCH_NEXT_WORD));
    CHECK(s->limit && strlen(s->text) <= PAGE_SELECTION_BYTES
          && psp_selection_input(v, PSP_UI_BUTTON_CONFIRM) == PSP_SELECTION_IDLE);
    CHECK(psp_selection_input(v, PSP_UI_BUTTON_RELOAD) == PSP_SELECTION_IDLE);
    psp_context_selection(&menu, s->text);
    CHECK(menu.count == 3); /* Never find a silently shortened query. */
    CHECK(tilefinch_view_selection_move(v, TILEFINCH_PREVIOUS_WORD) && !s->limit);
    CHECK(browser_engine_commit_html(e, "https://reader.example/next", page, sizeof(page)-1, true));
    CHECK(psp_selection_input(v, PSP_UI_BUTTON_CONFIRM) == PSP_SELECTION_CANCEL);
    CHECK(!tilefinch_view_selection(v, &preview) && !preview.pixels);
    CHECK(tilefinch_view_destroy(v));
    return 0;
}

static int test_link_tools(void)
{
    Budget budget;
    budget_init(&budget, 8192);
    char *clipboard = NULL;
    const char address[] = "https://example.org/a?x=1&y=2#anchor";
    CHECK(psp_link_copy(&budget, &clipboard, address));
    CHECK(!strcmp(clipboard, address));
    static const char *const refused[] = {
        "data:text/plain,message", "https://a@reader.example/",
        "https://TILEFINCH.local:443/offline", "http://tilefinch.local./",
        "https://bad.example/a b", "about:blank"
    };
    for (size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); i++) {
        CHECK(!psp_link_copy(&budget, &clipboard, refused[i]));
        CHECK(!psp_link_qr_create(&budget, refused[i], true));
    }
    CHECK(psp_link_supported("http://tilefinch.local.example/"));
    size_t retained = budget.current;
    budget.limit = retained;
    CHECK(!psp_link_copy(&budget, &clipboard, "https://example.org/next"));
    budget.limit = retained + 3000u;
    CHECK(!psp_link_qr_create(&budget, address, true) && budget.current == retained);
    budget.limit = 8192;
    char long_url[NAVIGATION_URL_LIMIT];
    memset(long_url, 'a', sizeof(long_url));
    memcpy(long_url, address, sizeof(address) - 1);
    long_url[sizeof(long_url) - 1] = 0;
    CHECK(!psp_link_copy(&budget, &clipboard, long_url));
    CHECK(!strcmp(clipboard, address));
    CHECK(!psp_link_qr_create(&budget, long_url, true));
    long_url[1200] = 0;
    PspUiShareQr *qr = psp_link_qr_create(&budget, long_url, true);
    CHECK(qr && qr->module_count <= TILEFINCH_DIAGNOSTIC_QR_MODULES
          && qr->link && !strcmp(qr->host, "example.org"));
    budget_free(&budget, qr);
    qr = psp_link_qr_create(&budget, address, false);
    CHECK(qr && !qr->link && qr->module_count == 29);
    PspUiState ui;
    psp_ui_init(&ui);
    ui.screen = PSP_UI_SCREEN_SHARE_QR;
    ui.share_qr = qr;
    static uint16_t pixels[480 * 272];
    psp_ui_composite(&ui, pixels, 480, 272, 480);
    /* Version 3: pitch 7px. The first finder square must have a clean
       white margin, black outer ring, white inner ring and black centre. */
    int first = 3 + (266 - 29 * 7) / 2;
    const uint16_t *corner = pixels + first * 480 + first;
    CHECK(corner[-1] == 0xffff && corner[-28 * 480] == 0xffff);
    CHECK(corner[0] == 0 && corner[7 * 481] == 0xffff && corner[14 * 481] == 0);
    CHECK(psp_ui_release_view(&ui, qr) && ui.screen == PSP_UI_SCREEN_SHARE
          && ui.share_qr == NULL);
    budget_free(&budget, qr);
    budget_free(&budget, clipboard);
    CHECK(budget.current == 0);
    return 0;
}

static int test_context_browsing(void)
{
    BrowserConfig config;
    CHECK(browser_config_init_psp(&config, BROWSER_PSP_MEMORY_REALISTIC));
    TilefinchView *page_api = tilefinch_device_create(&config, NULL, 0);
    BrowserEngine *e = tilefinch_view_engine(page_api);
    static const char html[] = "<!doctype html><title>Index</title>"
        "<p><a href='first'>First</a> <a href='/second'>Next <b>article</b></a></p>"
        "<p>Ordinary words<br>Another line</p><input value='draft'><input type=password>";
    CHECK(e && browser_engine_commit_html(e, "https://reader.example/", html, sizeof(html)-1, true));
    CHECK(browser_engine_focus_move(e, true));
    const NavigationSession *nav = browser_engine_navigation_view(e);
    const LayoutDocument *layout = &nav->page.layout;
    CHECK(layout->link_count >= 2 && layout->control_count == 2);
    PspUiState ui;
    psp_ui_init(&ui);
    BrowserViewSnapshot view;
    CHECK(browser_engine_view_snapshot(e, &view) && view.focus_is_link);
    psp_link_sync_focus(&ui, page_api, &view, 1);
    CHECK(ui.focus_link_actions && ui.focus_label_valid);
    ui.link_hint = false;
    psp_link_sync_focus(&ui, page_api, &view, 1);
    CHECK(!ui.focus_link_actions && !ui.focus_label_valid);
    /* The hint preference must not disable the actual hold gesture. */
    PspPagePress press = {0};
    PspUiInput cross = {.pressed = PSP_UI_BUTTON_CONFIRM, .held = PSP_UI_BUTTON_CONFIRM,
                        .analog_x = 128, .analog_y = 128}, input = cross;
    BrowserPageTarget target;
    CHECK(!psp_page_hold(&press, page_api, &ui, &input, 0, &target) && !input.pressed);
    input.held = 0;
    CHECK(!psp_page_hold(&press, page_api, &ui, &input, 149, &target)
          && psp_ui_update(&ui, &input).action == PSP_UI_ACTION_ACTIVATE);
    input = cross;
    CHECK(!psp_page_hold(&press, page_api, &ui, &input, 200, &target));
    CHECK(psp_page_hold(&press, page_api, &ui, &input, 650, &target) && !input.pressed);
    char url[NAVIGATION_URL_LIMIT];
    CHECK(browser_engine_target_url(e, &target, url, sizeof(url))
          && !strcmp(url, "https://reader.example/first"));
    ui.cursor_visible = true;
    ui.cursor_x_milli = viewport_css_to_device(&layout->viewport, layout->links[1].x+3)*1000;
    ui.cursor_y_milli = viewport_css_to_device(&layout->viewport, layout->links[1].y+3)*1000;
    input = cross;
    CHECK(!psp_page_hold(&press, page_api, &ui, &input, 700, &target));
    input.analog_x = 250;
    CHECK(!psp_page_hold(&press, page_api, &ui, &input, 750, &target) && input.pressed
          && !press.target.identity);
    input = cross;
    CHECK(!psp_page_hold(&press, page_api, &ui, &input, 800, &target));
    CHECK(psp_page_hold(&press, page_api, &ui, &input, 1250, &target) && !input.pressed);
    unsigned allowed = browser_engine_target_url(e, &target, url, sizeof(url));
    CHECK(allowed && !strcmp(url, "https://reader.example/second"));
    PspContextMenu m;
    psp_context_link(&m, url, allowed, true);
    CHECK(m.count == 7 && m.actions[0] == PSP_CONTEXT_VIEW);
    CHECK(psp_context_input(&m, PSP_UI_BUTTON_UP) == PSP_CONTEXT_WAIT
          && psp_context_input(&m, PSP_UI_BUTTON_CONFIRM) == PSP_CONTEXT_DOWNLOAD);
    psp_context_link(&m, url, allowed & ~BROWSER_ACTION_SAVE, false);
    CHECK(m.count == 5 && m.actions[0] == PSP_CONTEXT_TAB);
    CHECK(psp_context_input(&m, PSP_UI_BUTTON_DOWN) == PSP_CONTEXT_WAIT
          && psp_context_input(&m, PSP_UI_BUTTON_CONFIRM) == PSP_CONTEXT_BACKGROUND);
    CHECK(psp_context_input(&m, PSP_UI_BUTTON_CONFIRM | PSP_UI_BUTTON_CANCEL) == PSP_CONTEXT_CANCEL);
    BrowserTabs *tabs = browser_engine_create_tabs(e);
    CHECK(tabs && browser_tabs_set_active_find_query(tabs, "First"));
    const BrowserTabSnapshot *active = browser_tabs_active(tabs);
    uint32_t scope = nav->browser_session->session_storage_scope;
    BrowserTabTransition transition = {.pending = true};
    size_t at = 99;
    CHECK(!browser_tabs_queue_link(tabs, e, &transition, &target, &at));
    transition.pending = false;
    Budget *budget = browser_engine_budget(e);
    size_t limit = budget->limit;
    budget->limit = budget->current;
    CHECK(!browser_tabs_queue_link(tabs, e, &transition, &target, &at)
          && browser_tabs_count(tabs) == 1 && at == 99);
    budget->limit = limit;
    CHECK(browser_tabs_queue_link(tabs, e, &transition, &target, &at) && at == 1);
    CHECK(!browser_tabs_queued(tabs, 0) && browser_tabs_queued(tabs, 1));
    CHECK(!strcmp(browser_tabs_title(tabs, at), "Next article")
          && browser_tabs_active(tabs) == active && browser_tabs_active_index(tabs) == 0
          && !strcmp(browser_tabs_active_find_query(tabs), "First")
          && nav->browser_session->session_storage_scope == scope
          && !browser_engine_navigation_pending(e)
          && browser_engine_controller_view(e)->focus_index == 0);
    for (unsigned i = 2; i < BROWSER_TAB_LIMIT; i++)
        CHECK(browser_tabs_queue_link(tabs, e, &transition, &target, &at));
    CHECK(!browser_tabs_queue_link(tabs, e, &transition, &target, &at));
    CHECK(browser_tabs_request(tabs, e, true, BROWSER_TAB_SWITCH, 1, NULL, NULL, &transition,
                           url) == BROWSER_TAB_REQUEST_LOAD && !strcmp(url, "https://reader.example/second"));
    CHECK(nav->browser_session->session_storage_scope != scope);
    CHECK(browser_tabs_finish(tabs, e, &transition, false, false, NULL)
          && browser_tabs_count(tabs) == BROWSER_TAB_LIMIT
          && browser_tabs_active_index(tabs) == 0 && nav->browser_session->session_storage_scope == scope);
    CHECK(browser_tabs_remove(tabs, 4));
    CHECK(browser_tabs_queued(tabs, 1));
    for (unsigned i = 0; i < 2; ++i) {
        BrowserPageTarget field;
        int x = viewport_css_to_device(&layout->viewport, layout->controls[i].x+3);
        int y = viewport_css_to_device(&layout->viewport, layout->controls[i].y+3);
        CHECK(browser_engine_context_target(e, true, x, y, &field) == (i == 0));
        if (!i) {
            BrowserPageTarget focused;
            size_t length;
            CHECK(field.kind == BROWSER_TARGET_FIELD && browser_engine_focus_at(e, x, y));
            CHECK(browser_engine_context_target(e, false, 0, 0, &focused)
                  && focused.identity == field.identity && focused.kind == BROWSER_TARGET_FIELD);
            CHECK(browser_engine_insert_text(e, " plus", 5)
                  && browser_engine_text_value(e, url, sizeof(url), &length)
                  && length == 10 && !strcmp(url, "draft plus")
                  && !browser_engine_navigation_pending(e));
        }
    }
    const DrawCommand *word = NULL;
    for (size_t i = 0; i < layout->count; ++i) {
        const DrawCommand *c = &layout->commands[i];
        if (c->type == DRAW_TEXT && c->text_length >= 8 && !memcmp(c->text,"Ordinary",8)) word = c;
    }
    CHECK(word);
    BrowserPageTarget hit;
    int left = viewport_css_to_device(&layout->viewport, word->x+3);
    int bottom = viewport_css_to_device(&layout->viewport, word->y+word->height-2);
    CHECK(browser_engine_context_target(e, true, left, bottom, &hit) && hit.kind == BROWSER_TARGET_TEXT);
    PageSelection selected;
    CHECK(browser_engine_selection_begin(e, &selected, left, bottom)
          && !strcmp(selected.preview.text, "Ordinary"));
    CHECK(browser_engine_commit_html(e, "https://reader.example/next", html, sizeof(html)-1, true));
    CHECK(!browser_tabs_queue_link(tabs, e, &transition, &target, &at));
    CHECK(browser_tabs_request(tabs, e, true, BROWSER_TAB_SWITCH, 1, NULL, NULL,
                           &transition, url) == BROWSER_TAB_REQUEST_LOAD);
    CHECK(browser_tabs_queued(tabs, 1));
    CHECK(browser_engine_commit_html(e, url, html, sizeof(html)-1, true));
    CHECK(browser_tabs_finish(tabs, e, &transition, true, false, NULL));
    CHECK(!browser_tabs_queued(tabs, 1) && browser_tabs_queued(tabs, 2));
    CHECK(browser_tabs_remove(tabs, 0) && !browser_tabs_queued(tabs, 0)
          && browser_tabs_queued(tabs, 1));
    browser_tabs_destroy(tabs);
    CHECK(browser_engine_shutdown(e));
    CHECK(tilefinch_view_destroy(page_api));
    return 0;
}

static int test_image_hold(void)
{
    BrowserConfig config;
    browser_config_init(&config, NULL);
    config.memory_limit = 8u * 1024u * 1024u;
    config.resources.enabled = true;
    config.javascript.enabled = false;
    config.fonts.enabled = false;
    char error[128] = {0};
    TilefinchView *page_api = tilefinch_device_create(&config, error, sizeof(error));
    BrowserEngine *engine = tilefinch_view_engine(page_api);
    CHECK(engine != NULL);
#define PHOTO " width=100 height=80 src='data:image/svg+xml,%3Csvg xmlns=%22http://www.w3.org/2000/svg%22 width=%22100%22 height=%2280%22%3E%3Crect width=%22100%22 height=%2280%22/%3E%3C/svg%3E'>"
    static const char html[] = "<!doctype html><title>Gallery</title>"
        "<div style='height:150px'></div><a href='/next'><img" PHOTO "</a>"
        "<img class='brand-logo'" PHOTO "<img alt=Icon" PHOTO
        "<img" PHOTO "<div style='height:900px'></div>";
#undef PHOTO
    CHECK(browser_engine_commit_html(engine, "https://example.org/", html, sizeof(html)-1, true));
    CHECK(browser_engine_focus_move(engine, true));
    CHECK(browser_engine_restore_view(engine, 100, CONTROLLER_FOCUS_LINK, 0));
    const NavigationSession *session = browser_engine_navigation_view(engine);
    const BrowserController *controller = browser_engine_controller_view(engine);
    const lxb_dom_node_t *focused = controller_focused_node(controller);
    int y = navigation_current(session)->scroll_y;
    CHECK(focused && y > 0);
    PspUiState ui;
    psp_ui_init(&ui);
    PspPagePress press = {0};
    BrowserPageTarget held, selected;
    PspUiInput cross = { .pressed = PSP_UI_BUTTON_CONFIRM,
        .held = PSP_UI_BUTTON_CONFIRM, .analog_x = 128, .analog_y = 128 };
    PspUiInput input = cross;
    CHECK(!psp_page_hold(&press, page_api, &ui, &input, 100, &held));
    CHECK(press.target.identity && !input.pressed && psp_ui_update(&ui, &input).action == PSP_UI_ACTION_NONE);
    input = (PspUiInput){.analog_x = 128, .analog_y = 128};
    CHECK(!psp_page_hold(&press, page_api, &ui, &input, 200, &held));
    CHECK(!press.target.identity && psp_ui_update(&ui, &input).action == PSP_UI_ACTION_ACTIVATE);
    input = cross;
    CHECK(!psp_page_hold(&press, page_api, &ui, &input, 300, &held));
    CHECK(!psp_page_hold(&press, page_api, &ui, &input, 749, &held));
    CHECK(psp_page_hold(&press, page_api, &ui, &input, 750, &held));
    CHECK(!input.pressed && !press.target.identity);
    BrowserImageGallery gallery;
    CHECK(browser_engine_image_headroom(engine) <= session->maximum_decoded_image_bytes);
    CHECK(browser_engine_image_gallery(engine, &held, &gallery));
    CHECK(gallery.index == 0 && gallery.count == 2);
    const ImageResource *image = browser_engine_gallery_preview(engine, &gallery, 0, &selected);
    CHECK(image && selected.identity == held.identity);
    TilefinchImageGallery public_gallery;
    TilefinchImagePreview preview;
    CHECK(tilefinch_view_image_gallery(page_api, &held, &public_gallery));
    CHECK(public_gallery.index == gallery.index && public_gallery.count == gallery.count);
    CHECK(tilefinch_view_image_preview(page_api, &public_gallery, 0, &preview));
    CHECK(preview.rgba == image->pixels && preview.width == image->width
          && preview.height == image->height && preview.target.identity == held.identity);
    CHECK(!tilefinch_view_image_preview(page_api, &public_gallery, public_gallery.count, &preview)
          && !preview.rgba);
    char url[NAVIGATION_URL_LIMIT];
    CHECK(!browser_engine_target_url(engine, &selected, url, sizeof(url))); /* embedded data */
    CHECK(navigation_current(session)->scroll_y == y && controller_focused_node(controller) == focused);
    /* Decorations are not suggested by L/R, but someone deliberately
       pointing at a logo can still inspect and save it. */
    const LayoutDocument *layout = &session->page.layout;
    const DrawCommand *logo = NULL;
    for (size_t i = 0; i < layout->count; ++i) {
        const DrawCommand *command = &layout->commands[i];
        if (command->type == DRAW_IMAGE && command->image && command->image != image) {
            logo = command;
            break;
        }
    }
    CHECK(logo && logo->image != browser_engine_gallery_preview(engine, &gallery, 1, &held));
    DrawCommand shadow = *logo;
    shadow.image_fit |= LAYOUT_IMAGE_DROP_SHADOW;
    CHECK(controller_inspectable_image(logo) == logo->image);
    CHECK(!controller_inspectable_image(&shadow));
    ui.cursor_visible = true;
    ui.cursor_x_milli = viewport_css_to_device(&layout->viewport, logo->x + 20) * 1000;
    ui.cursor_y_milli = viewport_css_to_device(&layout->viewport, logo->y + 20 - y) * 1000;
    input = cross;
    CHECK(!psp_page_hold(&press, page_api, &ui, &input, 800, &held) && !input.pressed);
    CHECK(psp_page_hold(&press, page_api, &ui, &input, 1250, &held));
    CHECK(browser_engine_image_gallery(engine, &held, &gallery));
    CHECK(gallery.count == 3 && gallery.index == 1);
    CHECK(browser_engine_gallery_preview(engine, &gallery, 1, &held) == logo->image);
    input = cross;
    CHECK(!psp_page_hold(&press, page_api, &ui, &input, 1300, &held) && !input.pressed);
    CHECK(psp_ui_update(&ui, &input).pointer_phase == PSP_UI_POINTER_NONE);
    input = (PspUiInput){.analog_x=128, .analog_y=128};
    CHECK(!psp_page_hold(&press, page_api, &ui, &input, 1400, &held));
    CHECK(psp_ui_update(&ui, &input).pointer_phase == PSP_UI_POINTER_DOWN);
    input = (PspUiInput){.analog_x=128, .analog_y=128};
    CHECK(psp_ui_update(&ui, &input).pointer_phase == PSP_UI_POINTER_UP);
    CHECK(psp_ui_update(&ui, &input).pointer_phase == PSP_UI_POINTER_NONE);
    /* A late selection still gets its real neighbours within the bounded
       gallery, not the first 63 images followed by the current one. */
    static ImageResource resources[112];
    static DrawCommand draws[112];
    const LayoutDocument feed = {.commands = draws, .count = 112};
    for (size_t i = 0; i < feed.count; i++) {
        resources[i] = *image;
        draws[i] = (DrawCommand){.type=DRAW_IMAGE, .image=&resources[i],
                                 .width=100, .height=80};
    }
    LayoutDocument *live = &browser_engine_navigation(engine)->page.layout;
    DrawCommand *saved = live->commands;
    size_t saved_count = live->count;
    live->commands = draws;
    live->count = feed.count;
    held = selected;
    held.index = 90;
    CHECK(browser_engine_image_gallery(engine, &held, &gallery));
    CHECK(gallery.count <= 64 && gallery.index && gallery.index + 1 < gallery.count);
    CHECK(gallery.indices[gallery.index - 1] == 89 && gallery.indices[gallery.index + 1] == 91);
    live->commands = saved;
    live->count = saved_count;
    CHECK(browser_engine_image_gallery(engine, &selected, &gallery));
    ui.cursor_visible = false;
    input = cross;
    CHECK(!psp_page_hold(&press, page_api, &ui, &input, 1500, &held));
    /* Resolve the selected picture, not its enclosing link. A script
       changing src before the new pixels arrive cannot redirect sharing. */
    static const char src[] = "photos/large.jpg?x=1&y=2#detail";
    CHECK(lxb_dom_element_set_attribute(lxb_dom_interface_element(image->node),
        (const lxb_char_t *)"src", 3, (const lxb_char_t *)src, sizeof(src) - 1u));
    CHECK(!browser_engine_target_url(engine, &selected, url, sizeof(url)) && !url[0]);
    ImageResource current = *image;
    current.source_hash = image_source_hash(src, sizeof(src) - 1u);
    DrawCommand *photo = &live->commands[selected.index];
    DrawCommand prior = *photo;
    photo->image = &current;
    CHECK(!browser_engine_target_url(engine, &selected, url, sizeof(url)));
    CHECK(browser_engine_gallery_preview(engine, &gallery, 0, &held) == &current);
    CHECK(browser_engine_target_url(engine, &held, url, sizeof(url)) & BROWSER_ACTION_SAVE);
    CHECK(!strcmp(url, "https://example.org/photos/large.jpg?x=1&y=2#detail"));
    CHECK(!browser_engine_target_url(engine, &held, url, 8) && !url[0]);
    *photo = prior;
    CHECK(browser_engine_commit_html(engine, "https://example.org/next", html, sizeof(html)-1, true));
    CHECK(!browser_engine_gallery_preview(engine, &gallery, 0, &held));
    CHECK(!browser_engine_image_gallery(engine, &selected, &gallery));
    CHECK(!psp_page_hold(&press, page_api, &ui, &input, 2100, &held) && !press.target.identity && !input.pressed);
    CHECK(tilefinch_view_destroy(page_api));
    return 0;
}

static int test_native_surface_capture(void)
{
    PspUiState ui;
    psp_ui_init(&ui);
    CHECK(psp_tabs_document_visible(&ui));
    psp_ui_show_home(&ui);
    CHECK(!psp_tabs_document_visible(&ui));
    ui.screen = PSP_UI_SCREEN_OPTIONS;
    CHECK(!psp_tabs_document_visible(&ui));
    psp_ui_show_collections(&ui, PSP_UI_COLLECTION_BOOKMARKS);
    CHECK(!psp_tabs_document_visible(&ui));
    psp_ui_leave_native_surface(&ui);
    CHECK(psp_tabs_document_visible(&ui));
    ui.screen = PSP_UI_SCREEN_OPTIONS;
    CHECK(psp_tabs_document_visible(&ui));
    ui.captive_portal_active = true;
    CHECK(!psp_tabs_document_visible(&ui));
    CHECK(!psp_tabs_document_visible(NULL));
    return 0;
}

static int test_retained_tab_selection_and_failure(void)
{
    BrowserConfig config;
    browser_config_init(&config, NULL);
    config.memory_limit = 8u * 1024u * 1024u;
    config.javascript.enabled = false;
    config.resources.enabled = false;
    config.fonts.enabled = false;
    char error[128] = {0};
    TilefinchView *page_api = tilefinch_device_create(&config, error, sizeof(error));
    BrowserEngine *engine = tilefinch_view_engine(page_api);
    if (!engine) fprintf(stderr, "tab engine: %s\n", error);
    CHECK(engine != NULL);
    static const char original[] = "https://ordinary.example/article";
    static const char html[] = "<!doctype html><title>Article</title>"
        "<a href='/next'>Next</a><a href='/other'>Other</a><div style='height:1600px'>Readable page</div>";
    CHECK(browser_engine_commit_html(engine, original, html, sizeof(html) - 1u, true));
    CHECK(browser_engine_focus_move(engine, true));
    CHECK(browser_engine_restore_view(engine, 120, CONTROLLER_FOCUS_LINK, 0));
    BrowserFrontendSnapshot view;
    CHECK(browser_engine_frontend_snapshot(engine, &view));
    Budget *budget = browser_engine_budget(engine);
    BrowserLoadReport report;
    BrowserDocumentReport doc;
    CHECK(browser_engine_load_report(engine, &report));
    CHECK(report.http_status == view.navigation->last_http_status);
    CHECK(browser_engine_document_report(engine, &doc));
    CHECK(doc.links == view.navigation->page.layout.link_count && doc.links == 2);
    CHECK(doc.height == view.navigation->page.layout.height);
    BrowserTabs *tabs = browser_engine_create_tabs(engine);
    PspUiState share;
    psp_ui_init(&share);
    char url[NAVIGATION_URL_LIMIT];
    CHECK(psp_link_target(page_api, &share, false, url) && !strcmp(url, original));
    CHECK(psp_link_target(page_api, &share, true, url)
          && !strcmp(url, "https://ordinary.example/next"));
    BrowserPageTarget link;
    CHECK(browser_engine_target(engine, BROWSER_TARGET_LINK, false, 0, 0, &link));
    CHECK(browser_engine_target_url(engine, &link, url, sizeof(url)) & BROWSER_ACTION_BOOKMARK);
    CHECK(!(tilefinch_address_actions(TILEFINCH_IMAGE, "http://example.org/i")
        & (BROWSER_ACTION_BOOKMARK | BROWSER_ACTION_SAVE)));
    CHECK(browser_engine_focus_move(engine, true));
    CHECK(!browser_engine_target_url(engine, &link, url, sizeof(url)) && !url[0]);
    CHECK(browser_engine_restore_view(engine, 120, CONTROLLER_FOCUS_LINK, 0));
    psp_ui_show_home(&share);
    CHECK(!psp_link_target(page_api, &share, true, url)
          && !psp_link_target(page_api, &share, false, url));
    CHECK(tabs != NULL && browser_tabs_count(tabs) == 1);
    CHECK(browser_tabs_set_active_find_query(tabs, "Readable"));
    static const char closed[] = "<!doctype html><title>Closed</title>";
    CHECK(browser_engine_commit_html(engine, TILEFINCH_HOMEPAGE_URL,
        closed, sizeof(closed) - 1u, false));
    CHECK(browser_engine_frontend_snapshot(engine, &view));
    PspUiState ui;
    psp_ui_init(&ui);
    /* A failed return retires the ephemeral tab but leaves its closing
       document live. Home and its menus must not capture it on exit. */
    size_t portal = 0;
    CHECK(browser_tabs_add(tabs, "http://portal.example/sign-in", "Temporary", &portal));
    CHECK(!tilefinch_captive_portal_restore_tabs(tabs,
        PSP_CAPTIVE_PORTAL_RETURNING, portal, 0));
    psp_ui_show_home(&ui);
    ui.screen = PSP_UI_SCREEN_OPTIONS;
    if (psp_tabs_document_visible(&ui))
        CHECK(browser_tabs_capture_active(tabs, view.navigation));
    CHECK(browser_tabs_count(tabs) == 1
        && !strcmp(browser_tabs_active(tabs)->history[0].url, original));
    char destination[NAVIGATION_URL_LIMIT] = {0};
    BrowserTabTransition transition = {0};
    /* Home displays retained facts, not the engine's empty backing document.
       Opening its already-selected tab must navigate, not report a no-op. */
    unsigned starts = 0;
    TilefinchPlatformServices mic = {.context = &starts, .media_capture_start = mic_start};
    tilefinch_platform_set_services(&mic);
    uint32_t original_mic, next_mic;
    CHECK(media_capture_session_open(&original_mic, NULL) == MEDIA_CAPTURE_GRANTED);
    CHECK(browser_tabs_request(tabs, engine, false, BROWSER_TAB_SWITCH,
        0, TILEFINCH_HOMEPAGE_URL, NULL, &transition, destination)
        == BROWSER_TAB_REQUEST_LOAD);
    CHECK(!tilefinch_media_capture_indicator() && !tilefinch_media_capture_live()
          && media_capture_session_end_reason(original_mic) == MEDIA_CAPTURE_END_NAVIGATION);
    CHECK(media_capture_session_open(&next_mic, NULL) == MEDIA_CAPTURE_GRANTED
          && original_mic != next_mic && starts == 2);
    media_capture_session_release(next_mic, 1);
    tilefinch_platform_set_services(NULL);
    CHECK(transition.pending && !strcmp(destination, original));
    BrowserTabTransition retained = transition;
    CHECK(browser_tabs_request(tabs, engine, false, BROWSER_TAB_NEW,
        0, TILEFINCH_HOMEPAGE_URL, NULL, &transition, destination)
        == BROWSER_TAB_REQUEST_BUSY);
    CHECK(!memcmp(&transition, &retained, sizeof(transition)));
    CHECK(browser_tabs_finish(tabs, engine, &transition, false, false, NULL));
    CHECK(!transition.pending && browser_tabs_count(tabs) == 1
          && !strcmp(browser_tabs_active(tabs)->history[0].url, original));
    CHECK(!browser_tabs_finish(tabs, engine, &transition, false, false, NULL));
    CHECK(browser_tabs_request(tabs, engine, false, BROWSER_TAB_SWITCH,
        0, TILEFINCH_HOMEPAGE_URL, NULL, &transition, destination)
        == BROWSER_TAB_REQUEST_LOAD);
    CHECK(browser_engine_commit_html(engine, original, html, sizeof(html) - 1u, false));
    CHECK(browser_tabs_finish(tabs, engine, &transition, true, false, NULL));
    CHECK(browser_engine_frontend_snapshot(engine, &view));
    int scroll_y = 0;
    BrowserHistoryEntryText current;
    CHECK(browser_engine_current_entry_text(engine, &current, &scroll_y));
    CHECK(!transition.pending && scroll_y == 120
          && view.controller->focus_kind == CONTROLLER_FOCUS_LINK
          && view.controller->focus_index == 0
          && !strcmp(browser_tabs_active_find_query(tabs), "Readable"));
    CHECK(browser_tabs_request(tabs, engine, true, BROWSER_TAB_SWITCH,
        0, TILEFINCH_HOMEPAGE_URL, NULL, &transition, destination)
        == BROWSER_TAB_REQUEST_COMPLETE && !transition.pending);
    /* The refreshed page can be shorter and insert a link before the one
       the user selected. Keep semantic focus and do not leave hit testing
       below the page the renderer can actually display. */
    CHECK(browser_tabs_active(tabs)->history[0].focus_identity != 0);
    CHECK(browser_tabs_request(tabs, engine, false, BROWSER_TAB_SWITCH,
        0, TILEFINCH_HOMEPAGE_URL, NULL, &transition, destination)
        == BROWSER_TAB_REQUEST_LOAD);
    static const char changed[] = "<!doctype html><a href='/new'>New</a><br>"
        "<a href='/next'>Next</a>";
    CHECK(browser_engine_commit_html(engine, original, changed, sizeof(changed) - 1u, false));
    CHECK(browser_tabs_finish(tabs, engine, &transition, true, false, NULL));
    CHECK(browser_engine_frontend_snapshot(engine, &view)
          && browser_engine_current_entry_text(engine, &current, &scroll_y)
          && scroll_y == 0 && view.controller->focus_kind == CONTROLLER_FOCUS_LINK
          && view.controller->focus_index == 1);
    const LinkRegion *first = &view.navigation->page.layout.links[0];
    const ViewportContext *viewport = &view.navigation->viewport;
    CHECK(browser_engine_focus_at(engine,
        viewport_css_to_device(viewport, first->x + 1),
        viewport_css_to_device(viewport, first->y + 1)));
    /* The controller can move after the last engine input checkpoint.
       Capture its current target at departure, not the last input's. */
    CHECK(controller_focus_node(browser_engine_controller(engine),
                               view.navigation->page.layout.links[1].node)
          && browser_engine_prepare_tab_departure(engine)
          && browser_tabs_capture_active(tabs, view.navigation)
          && browser_tabs_active(tabs)->history[0].view.focus_index == 1);
    browser_tabs_destroy(tabs);
    CHECK(browser_engine_shutdown(engine) && budget->current == 0);
    CHECK(tilefinch_view_destroy(page_api));
    return 0;
}

static int test_session_storage_follows_tab_identity(void)
{
    BrowserConfig config;
    browser_config_init(&config, NULL);
    config.memory_limit = 32u * 1024u * 1024u;
    config.javascript.enabled = true;
    config.resources.enabled = false;
    config.fonts.enabled = false;
    char error[128] = {0};
    BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
    CHECK(engine != NULL);
    static const char url[] = "https://tabs.test/first";
    static const char first[] = "<!doctype html><script>"
        "sessionStorage.setItem('tab','first');localStorage.setItem('shared','yes')"
        "</script><input id=untouched value=default>"
        "<select id=choice><option>First</option><option>Second</option></select>"
        "<details><summary>More</summary><p>Untouched</p></details>";
    static const char next[] = "<!doctype html><title>Second</title>";
    CHECK(browser_engine_commit_html(engine, url, first, sizeof(first)-1, true));
    BrowserFrontendSnapshot view;
    CHECK(browser_engine_frontend_snapshot(engine, &view));
    Budget *budget = browser_engine_budget(engine);
    BrowserTabs *tabs = browser_tabs_create(budget, view.navigation);
    CHECK(tabs != NULL);
    char hibernation[128];
    snprintf(hibernation, sizeof(hibernation),
             "/tmp/tilefinch-tab-storage-%ld", (long) getpid());
    (void) unlink(hibernation);
    char destination[NAVIGATION_URL_LIMIT] = {0};
    BrowserTabTransition transition = {0};
    for (unsigned pass = 0; pass < 3; pass++) {
        CHECK(browser_engine_frontend_snapshot(engine, &view));
        CHECK(browser_tabs_request(tabs, engine, true,
              pass == 1 ? BROWSER_TAB_CLOSE : BROWSER_TAB_NEW,
              1, "https://tabs.test/next", hibernation, &transition, destination)
              == BROWSER_TAB_REQUEST_LOAD);
        if (pass == 0) {
            NavigationSession *incumbent = browser_engine_navigation(engine);
            CHECK(script_runtime_evaluate_diagnostic(
                incumbent->page.runtime, "pocSummary=sessionStorage.getItem('tab')",
                "<incumbent-tab-storage>", &incumbent->page.script_result)
                && strcmp(incumbent->page.script_result.summary, "first") == 0);
        }
        CHECK(browser_engine_commit_html(engine, destination, next, sizeof(next)-1, false)
              && browser_tabs_finish(tabs, engine, &transition, true, pass == 0, hibernation));
        NavigationSession *nav = browser_engine_navigation(engine);
        CHECK(nav->page.runtime && script_runtime_evaluate_diagnostic(
            nav->page.runtime, pass == 1
              ? "pocSummary=sessionStorage.getItem('tab')+':'+sessionStorage.length"
              : "pocSummary=sessionStorage.getItem('tab')+':'+sessionStorage.length"
                "+':'+localStorage.getItem('shared');sessionStorage.clear();"
                "sessionStorage.setItem('tab','second')",
            "<tab-storage>", &nav->page.script_result));
        CHECK(strcmp(nav->page.script_result.summary,
                     pass == 1 ? "first:1" : "null:0:yes") == 0);
        CHECK(browser_tabs_hibernated(tabs, 0) == (pass == 0));
    }
    (void) unlink(hibernation);
    browser_tabs_destroy(tabs);
    CHECK(browser_engine_shutdown(engine) && budget->current == 0);
    browser_engine_destroy(engine);
    return 0;
}

static int test_committed_tab_restore_boundaries(void)
{
    BrowserConfig config;
    browser_config_init(&config, NULL);
    config.memory_limit = 8u * 1024u * 1024u;
    config.javascript.enabled = config.resources.enabled = config.fonts.enabled = false;
    BrowserEngine *engine = browser_engine_create(&config, NULL, 0);
    CHECK(engine != NULL);
    static const char html[] = "<title>Test</title><p>Readable</p>";
    static const char first[] = "https://tabs.example/a";
    static const char second[] = "https://tabs.example/b";
    static const char redirected[] = "https://tabs.example/after-redirect";
    CHECK(browser_engine_commit_html(engine, first, html, sizeof(html) - 1u, true));
    CHECK(browser_engine_commit_html(engine, "https://tabs.example/a2",
                                     html, sizeof(html) - 1u, true));
    BrowserFrontendSnapshot view;
    CHECK(browser_engine_frontend_snapshot(engine, &view));
    Budget *budget = browser_engine_budget(engine);
    BrowserTabs *tabs = browser_tabs_create(budget, view.navigation);
    CHECK(tabs != NULL);
    BrowserTabTransition transition = {0};
    char destination[NAVIGATION_URL_LIMIT];
    CHECK(browser_tabs_request(tabs, engine, true, BROWSER_TAB_NEW,
          0, second, NULL, &transition, destination) == BROWSER_TAB_REQUEST_LOAD);
    CHECK(browser_engine_commit_html(engine, second, html, sizeof(html) - 1u, false));
    budget_inject_failure_after(budget, 0);
    CHECK(!browser_tabs_finish(tabs, engine, &transition, true, false, NULL));
    CHECK(browser_engine_frontend_snapshot(engine, &view));
    CHECK(!transition.pending && !browser_engine_history_step(engine, false, NULL, NULL)
          && browser_tabs_capture_active(tabs, view.navigation)
          && !strcmp(browser_tabs_active(tabs)->history[0].url, second)
          && browser_tabs_tab(tabs, 0)->history_count == 2);

    char session[160];
    snprintf(session, sizeof(session), "/tmp/tilefinch-tab-startup-%ld.bin", (long) getpid());
    CHECK(browser_tabs_save_session(tabs, session, NULL));
    browser_tabs_destroy(tabs);
    CHECK(browser_engine_commit_html(engine, redirected, html, sizeof(html) - 1u, true));
    CHECK(browser_engine_frontend_snapshot(engine, &view));
    tabs = browser_tabs_create(budget, view.navigation);
    CHECK(tabs != NULL && psp_tabs_unread_notice(false, browser_tabs_session_save_blocked(tabs)) == NULL);
    /* An unreadable session gets the one boot notice. */
    CHECK(chmod(session, 0) == 0);
    bool unread_restored = browser_tabs_restore_session(tabs, session);
    CHECK(chmod(session, 0600) == 0);
    CHECK(!unread_restored
          && !strcmp(psp_tabs_unread_notice(false, browser_tabs_session_save_blocked(tabs)),
                     PSP_TABS_SESSION_UNREAD_NOTICE));
    CHECK(browser_tabs_restore_session(tabs, session) && browser_tabs_bind_startup(tabs, engine)
          && psp_tabs_unread_notice(false, browser_tabs_session_save_blocked(tabs)) == NULL);
    CHECK(browser_tabs_count(tabs) == 2 && browser_tabs_active_index(tabs) == 1
        && browser_tabs_tab(tabs, 0)->history_count == 2
        && !strcmp(browser_tabs_tab(tabs, 0)->history[0].url, first)
        && !strcmp(browser_tabs_active(tabs)->history[0].url, second));
    CHECK(browser_engine_frontend_snapshot(engine, &view)
          && view.navigation->history_count == 1
          && !strcmp(navigation_current(view.navigation)->url, second)
          && !strcmp(navigation_entry_effective_url(navigation_current(view.navigation)),
                     redirected));
    /* Closing the active tab first selects its neighbour provisionally.
       Neither a suspend checkpoint nor a failed close can move or replace
       the committed tabs (or their thumbnails). */
    static PspUiTabsView strip;
    strip.thumbnail_valid_mask = 3;
    strip.thumbnails[0][0] = 11;
    strip.thumbnails[1][0] = 22;
    for (unsigned pass = 0; pass < 2; ++pass) {
        CHECK(browser_tabs_request(tabs, engine, true, BROWSER_TAB_CLOSE, 1,
            NULL, NULL, &transition, destination) == BROWSER_TAB_REQUEST_LOAD);
        CHECK(!browser_tabs_checkpoint(tabs, engine, &transition, true, session, NULL)
              && !browser_tabs_checkpoint(tabs, engine, &transition, false, session, NULL));
        CHECK(!strcmp(browser_tabs_active(tabs)->history[0].url, first));
        BrowserTabCompletion result = browser_tabs_settle(tabs, engine, &transition,
            pass ? BROWSER_NAVIGATION_JOB_CANCELLED : BROWSER_NAVIGATION_JOB_FAILED, false, NULL);
        psp_tabs_remove_thumbnail(&strip, result.closed_index);
        CHECK(result.switching && !result.outcome.explicit_retry && !transition.pending
              && browser_tabs_active_index(tabs) == 1 && browser_tabs_count(tabs) == 2
              && strip.thumbnail_valid_mask == 3 && strip.thumbnails[1][0] == 22);
    }
    CHECK(browser_tabs_request(tabs, engine, true, BROWSER_TAB_CLOSE, 1,
        NULL, NULL, &transition, destination) == BROWSER_TAB_REQUEST_LOAD);
    CHECK(browser_engine_commit_html(engine, destination, html, sizeof(html)-1, false));
    BrowserTabCompletion result = browser_tabs_settle(tabs, engine, &transition,
        BROWSER_NAVIGATION_JOB_SUCCEEDED, false, NULL);
    psp_tabs_remove_thumbnail(&strip, result.closed_index);
    CHECK(result.switching && result.restored && result.closed_index == 1
          && strip.thumbnail_valid_mask == 1 && strip.thumbnails[0][0] == 11
          && browser_tabs_count(tabs) == 1 && !browser_tabs_active_index(tabs));
    /* A native surface deliberately covers a different live document. */
    CHECK(browser_tabs_request(tabs, engine, true, BROWSER_TAB_NEW, 0,
        TILEFINCH_HOMEPAGE_URL, NULL, &transition, destination) == BROWSER_TAB_REQUEST_LOAD);
    CHECK(browser_tabs_finish_native(tabs, engine, &transition, TILEFINCH_HOMEPAGE_URL, "Home", false, NULL)
          && browser_tabs_checkpoint(tabs, engine, &transition, false, session, NULL));
    CHECK(browser_tabs_session_target(budget, session, destination)
          && !strcmp(destination, TILEFINCH_HOMEPAGE_URL));
    CHECK(unlink(session) == 0);
    browser_tabs_destroy(tabs);
    CHECK(browser_engine_shutdown(engine) && budget->current == 0);
    browser_engine_destroy(engine);
    return 0;
}

static bool focus_control_id(BrowserEngine *engine, const char *id)
{
    const LayoutDocument *layout = &browser_engine_navigation(engine)->page.layout;
    size_t length = strlen(id);
    for (size_t i = 0; i < layout->control_count; i++) {
        lxb_dom_node_t *node = layout->controls[i].node;
        size_t actual_length = 0;
        const char *actual = document_attribute(node, "id", &actual_length);
        if (actual != NULL && length == actual_length && !memcmp(actual, id, length))
            return browser_engine_focus_node(engine, node);
    }
    return false;
}

static bool focus_note_form(BrowserEngine *engine, const char *action)
{
    const LayoutDocument *layout = &browser_engine_navigation(engine)->page.layout;
    size_t length = strlen(action);
    for (size_t i = 0; i < layout->control_count; i++) {
        lxb_dom_node_t *node = layout->controls[i].node;
        size_t name_length = 0, action_length = 0;
        const char *name = document_attribute(node, "name", &name_length);
        if (name == NULL || name_length != 4u || memcmp(name, "note", 4u)) continue;
        const char *actual = document_attribute(
            controller_control_form_owner(node), "action", &action_length);
        if (actual != NULL && action_length == length && !memcmp(actual, action, length))
            return browser_engine_focus_node(engine, node);
    }
    return false;
}

static bool draft_replay_begin(char directory[], const char *method,
                               const char *url, const char *sent, const char *html)
{
    if (!mkdtemp(directory)) return false;
    char path[128];
    size_t html_length = strlen(html), sent_length = strlen(sent);
    uint64_t sent_hash = UINT64_C(1469598103934665603);
    for (size_t i = 0; i < sent_length; i++)
        sent_hash = (sent_hash ^ (unsigned char) sent[i]) * UINT64_C(1099511628211);
    snprintf(path, sizeof(path), "%s/0000.body", directory);
    FILE *file = fopen(path, "wb");
    if (file == NULL || fwrite(html, 1, html_length, file) != html_length
        || fclose(file) != 0) return false;
    snprintf(path, sizeof(path), "%s/0000.meta", directory);
    file = fopen(path, "wb");
    if (file == NULL || fprintf(file,
        "psp-http-trace=1\nmethod=%s\nurl=%s\nsuccess=1\n"
        "request-body-length=%zu\nrequest-body-hash=%016llx\n"
        "async-delay-pumps=0\nexternal-cancel=0\ntransport-timeout=0\n"
        "error=\nstatus=200\nlength=%zu\neffective-url=%s\n"
        "content-type=text/html\netag=\nlast-modified=\ncf-mitigated=\n"
        "accept-ch=\ncritical-ch=\nserver=fixture\ncf-ray=\nset-cookie-count=0\n",
        method, url, sent_length, (unsigned long long) sent_hash, html_length, url) <= 0
        || fclose(file) != 0) return false;
    snprintf(path, sizeof(path), "%s/trace.meta", directory);
    file = fopen(path, "wb");
    char error[128] = {0};
    return file != NULL && fputs("psp-http-trace-clock=1\norigin-ms=1700000000000\n"
        "capture-complete=yes\nrecord-count=1\n", file) >= 0 && fclose(file) == 0
        && fetch_trace_replay_begin_response_keyed(directory, error, sizeof(error));
}

static bool draft_replay_end(const char *directory)
{
    FetchTraceReplayStats stats = {0};
    bool once = fetch_trace_replay_stats(&stats) && stats.request_count == 1u
        && stats.matched_request_count == 1u && stats.served_request_count == 1u;
    fetch_trace_end();
    char path[128];
    static const char *const files[] = {"0000.body", "0000.meta", "trace.meta"};
    for (size_t i = 0; i < sizeof(files) / sizeof(*files); i++) {
        snprintf(path, sizeof(path), "%s/%s", directory, files[i]);
        (void) unlink(path);
    }
    (void) rmdir(directory);
    return once;
}

static bool draft_navigation_succeeds(BrowserEngine *engine)
{
    BrowserNavigationJobStatus status = BROWSER_NAVIGATION_JOB_PENDING;
    for (size_t i = 0; i < 1000u && status == BROWSER_NAVIGATION_JOB_PENDING; i++)
        status = browser_engine_pump_navigation(engine, NULL);
    return status == BROWSER_NAVIGATION_JOB_SUCCEEDED;
}

typedef struct { Budget *budget; bool reached; } DraftPressure;

static bool draft_pressure(void *opaque, const char *phase, size_t work)
{
    (void) work;
    DraftPressure *pressure = opaque;
    if (!pressure->reached && !strcmp(phase, "navigation-eof")) {
        pressure->reached = true;
        pressure->budget->limit = pressure->budget->current;
        budget_inject_failure_after(pressure->budget, 0);
    }
    return true;
}

typedef struct { unsigned asks; bool leave; } DraftDecision;
static bool confirm_loss(void *context)
{
    DraftDecision *choice = context;
    choice->asks++;
    return choice->leave;
}

static int test_tab_draft_stays_with_its_form(void)
{
    BrowserConfig config;
    browser_config_init(&config, NULL);
    config.memory_limit = 8u * 1024u * 1024u;
    config.javascript.enabled = config.resources.enabled = config.fonts.enabled = false;
    config.navigation_replacement_mode = NAVIGATION_REPLACEMENT_LOW_MEMORY;
    BrowserEngine *engine = browser_engine_create(&config, NULL, 0);
    CHECK(engine != NULL);
    static const char first[] = "https://tabs.example/draft";
    static const char second[] = "https://tabs.example/second";
    static const char form[] = "<form method=post action='/send'>"
        "<input name=note><input id=secret type=password>"
        "<button id=send>Send</button></form>"
        "<form method=post action='/other-form'><input name=note value=untouched></form>"
        "<a href='/next'>Next chapter</a>";
    static const char updated[] = "<form method=post action='/other-form'>"
        "<input name=note value=untouched></form>"
        "<form method=post action='/send'><input name=note>"
        "<input id=secret type=password><button id=send>Send</button></form>"
        "<a href='/next'>Next chapter</a>";
    static const char other[] = "<title>Other tab</title><p>Other tab</p>";
    CHECK(browser_engine_commit_html(engine, "https://tabs.example/start",
              other, sizeof(other) - 1u, true)
          && browser_engine_commit_html(engine, first, form, sizeof(form) - 1u, true));
    Budget *budget = browser_engine_budget(engine);
    BrowserTabs *tabs = browser_tabs_create(budget, browser_engine_navigation(engine));
    CHECK(tabs != NULL && focus_control_id(engine, "secret")
          && browser_engine_replace_text(engine, "private", 7u)
          && focus_note_form(engine, "/send"));
    BrowserTabTransition transition = {0};
    char destination[NAVIGATION_URL_LIMIT], value[160], oversized[141];
    memset(oversized, 'x', sizeof(oversized) - 1u);
    oversized[sizeof(oversized) - 1u] = '\0';
    CHECK(browser_engine_replace_text(engine, oversized, sizeof(oversized) - 1u)
          && browser_tabs_request(tabs, engine, true, BROWSER_TAB_NEW, 0, second,
                NULL, &transition, destination) == BROWSER_TAB_REQUEST_CAPTURE_FAILED
          && !transition.pending && browser_tabs_count(tabs) == 1u
          && browser_engine_text_value(engine, value, sizeof(value), NULL)
          && !strcmp(value, oversized));
    CHECK(!browser_engine_begin_navigation_history(engine, false, 4096, 1000)
          && strstr(browser_engine_last_error(engine), "page kept open") != NULL
          && !strcmp(navigation_current(browser_engine_navigation(engine))->url, first));
    ControllerAction action = {0};
    const LayoutDocument *layout = &browser_engine_navigation(engine)->page.layout;
    CHECK(layout->link_count != 0u
          && browser_engine_focus_node(engine, layout->links[0].node)
          && browser_engine_activate(engine, &action)
          && !browser_engine_begin_navigation_action(engine, &action, 4096, 1000)
          && strstr(browser_engine_last_error(engine), "page kept open") != NULL
          && focus_note_form(engine, "/send")
          && browser_engine_text_value(engine, value, sizeof(value), NULL)
          && !strcmp(value, oversized)
          && browser_engine_replace_text(engine, "long draft", 10u));
    budget_inject_failure_after(budget, 0);
    CHECK(browser_tabs_request(tabs, engine, true, BROWSER_TAB_NEW, 0,
          second, NULL, &transition, destination) == BROWSER_TAB_REQUEST_CAPTURE_FAILED);
    budget_clear_failure_injection(budget);
    CHECK(!transition.pending && browser_tabs_count(tabs) == 1u
          && browser_tabs_active_index(tabs) == 0u
          && browser_engine_text_value(engine, value, sizeof(value), NULL)
          && !strcmp(value, "long draft"));

    CHECK(browser_tabs_request(tabs, engine, true, BROWSER_TAB_NEW, 0,
          second, NULL, &transition, destination) == BROWSER_TAB_REQUEST_LOAD
          && !strcmp(destination, second)
          && browser_engine_commit_html(engine, destination, other, sizeof(other) - 1u, false)
          && browser_tabs_finish(tabs, engine, &transition, true, false, NULL));
    CHECK(browser_tabs_request(tabs, engine, true, BROWSER_TAB_SWITCH, 0,
          second, NULL, &transition, destination) == BROWSER_TAB_REQUEST_LOAD);
    budget_inject_failure_after(budget, 0);
    CHECK(!browser_engine_commit_html(engine, destination, updated, sizeof(updated) - 1u, false));
    budget_clear_failure_injection(budget);
    CHECK(browser_tabs_finish(tabs, engine, &transition, false, false, NULL)
          && browser_tabs_active_index(tabs) == 1u
          && !strcmp(browser_engine_navigation(engine)->page.document_url, second));

    CHECK(browser_tabs_request(tabs, engine, true, BROWSER_TAB_SWITCH, 0,
          second, NULL, &transition, destination) == BROWSER_TAB_REQUEST_LOAD
          && browser_engine_commit_html(engine, destination, updated, sizeof(updated) - 1u, false)
          && browser_tabs_finish(tabs, engine, &transition, true, false, NULL)
          && focus_note_form(engine, "/other-form")
          && browser_engine_text_value(engine, value, sizeof(value), NULL)
          && !strcmp(value, "untouched")
          && focus_control_id(engine, "secret")
          && browser_engine_text_value(engine, value, sizeof(value), NULL)
          && !strcmp(value, "")
          && focus_note_form(engine, "/send")
          && browser_engine_text_value(engine, value, sizeof(value), NULL)
          && !strcmp(value, "long draft"));
    layout = &browser_engine_navigation(engine)->page.layout;
    CHECK(layout->link_count > 0u);
    CHECK(browser_engine_focus_node(engine, layout->links[0].node));
    CHECK(browser_engine_activate(engine, &action) && action.type == CONTROLLER_ACTION_NAVIGATE);
    char refused_replay[] = "/tmp/tilefinch-draft-pressure-XXXXXX";
    CHECK(draft_replay_begin(refused_replay, "GET", "https://tabs.example/next", "", other));
    NavigationSession *nav = browser_engine_navigation(engine);
    size_t retirements = nav->performance.low_memory_replacements_started;
    size_t original_limit = budget->limit;
    DraftPressure pressure = {.budget = budget};
    TilefinchPlatformServices services = {.context = &pressure, .cooperate = draft_pressure};
    tilefinch_platform_set_services(&services);
    CHECK(browser_engine_begin_navigation_action(engine, &action, 4096, 1000));
    bool loaded = draft_navigation_succeeds(engine);
    budget->limit = original_limit;
    budget_clear_failure_injection(budget);
    tilefinch_platform_set_services(NULL);
    CHECK(pressure.reached && !loaded && draft_replay_end(refused_replay)
          && nav->performance.low_memory_replacements_started == retirements
          && !strcmp(nav->page.document_url, first)
          && focus_note_form(engine, "/send")
          && browser_engine_text_value(engine, value, sizeof(value), NULL)
          && !strcmp(value, "long draft"));
    layout = &nav->page.layout;
    CHECK(browser_engine_focus_node(engine, layout->links[0].node)
          && browser_engine_activate(engine, &action) && action.type == CONTROLLER_ACTION_NAVIGATE);
    char link_replay[] = "/tmp/tilefinch-draft-link-XXXXXX";
    CHECK(draft_replay_begin(link_replay, "GET", "https://tabs.example/next", "", other)
          && browser_engine_begin_navigation_action(engine, &action, 4096, 1000)
          && draft_navigation_succeeds(engine) && draft_replay_end(link_replay));
    char back_replay[] = "/tmp/tilefinch-draft-back-XXXXXX";
    CHECK(draft_replay_begin(back_replay, "GET", first, "", updated)
          && browser_engine_begin_navigation_history(engine, false, 4096, 1000)
          && draft_navigation_succeeds(engine) && draft_replay_end(back_replay)
          && focus_note_form(engine, "/send")
          && browser_engine_text_value(engine, value, sizeof(value), NULL)
          && !strcmp(value, "long draft"));
    CHECK(focus_control_id(engine, "send") && browser_engine_activate(engine, &action)
          && action.type == CONTROLLER_ACTION_FORM_SUBMIT
          && !strcmp(action.method, "POST") && !strcmp(action.url, "https://tabs.example/send")
          && !strcmp(controller_action_body(&action), "note=long+draft"));
    char post_replay[] = "/tmp/tilefinch-draft-post-XXXXXX";
    CHECK(draft_replay_begin(post_replay, "POST", "https://tabs.example/send",
          "note=long+draft", "<title>Sent</title><p>Sent once</p>"));
    budget_inject_failure_after(budget, 0);
    CHECK(!browser_engine_begin_navigation_action(engine, &action, 4096, 1000));
    budget_clear_failure_injection(budget);
    FetchTraceReplayStats before_send = {0};
    CHECK(fetch_trace_replay_stats(&before_send) && before_send.request_count == 0u
          && !strcmp(nav->page.document_url, first)
          /* A bounded pre-transport retry uses the existing action rather
             than dispatching another click or another submit event. */
          && browser_engine_begin_navigation_action(engine, &action, 4096, 1000)
          && draft_navigation_succeeds(engine)
          && !strcmp(browser_engine_navigation(engine)->page.document.title, "Sent")
          && draft_replay_end(post_replay));

    static const char many[] = "<input id=a><input id=b><input id=c>"
        "<input id=d><input id=e><input id=f><input id=g><input id=h><input id=i>";
    CHECK(browser_engine_commit_html(engine, "https://tabs.example/many",
          many, sizeof(many) - 1u, true));
    for (char ch = 'a'; ch <= 'i'; ch++) {
        char id[] = {ch, '\0'};
        CHECK(focus_control_id(engine, id) && browser_engine_replace_text(engine, "edit", 4u));
    }
    CHECK(browser_tabs_request(tabs, engine, true, BROWSER_TAB_SWITCH, 1,
          second, NULL, &transition, destination) == BROWSER_TAB_REQUEST_CAPTURE_FAILED
          && browser_tabs_active_index(tabs) == 0u && !transition.pending
          && browser_engine_text_value(engine, value, sizeof(value), NULL)
          && !strcmp(value, "edit"));
    DraftDecision choice = {0};
    TilefinchPlatformServices dialog = {.context = &choice, .confirm_draft_loss = confirm_loss};
    tilefinch_platform_set_services(&dialog);
    CHECK(browser_tabs_request(tabs, engine, true, BROWSER_TAB_SWITCH, 1,
          second, NULL, &transition, destination) == BROWSER_TAB_REQUEST_CAPTURE_FAILED
          && choice.asks == 1 && !transition.pending);
    choice.leave = true;
    CHECK(browser_tabs_request(tabs, engine, true, BROWSER_TAB_SWITCH, 1,
          second, NULL, &transition, destination) == BROWSER_TAB_REQUEST_LOAD
          && choice.asks == 2 && transition.pending);
    /* Consent applies to this attempt, not to the incumbent: a failed load
       keeps the full draft live and asks again on a new departure. */
    CHECK(browser_tabs_finish(tabs, engine, &transition, false, false, NULL)
          && browser_tabs_active_index(tabs) == 0
          && browser_engine_text_value(engine, value, sizeof(value), NULL)
          && !strcmp(value, "edit"));
    choice.leave = false;
    CHECK(!browser_engine_begin_navigation_history(engine, false, 4096, 1000)
          && choice.asks == 3 && !strcmp(navigation_current(nav)->url, "https://tabs.example/many"));
    choice.leave = true;
    char leave_replay[] = "/tmp/tilefinch-draft-leave-XXXXXX";
    CHECK(draft_replay_begin(leave_replay, "GET", "https://tabs.example/send", "", other)
          && browser_engine_begin_navigation_history(engine, false, 4096, 1000)
          && choice.asks == 4 && draft_navigation_succeeds(engine) && draft_replay_end(leave_replay));
    CHECK(browser_engine_commit_html(engine, first, form, sizeof(form) - 1u, true)
          && focus_note_form(engine, "/send")
          && browser_engine_replace_text(engine, oversized, sizeof(oversized)-1u));
    CHECK(!browser_engine_capture_history_controls(engine) && choice.asks == 4);
    choice.leave = false;
    CHECK(!browser_engine_history_step(engine, false, NULL, NULL)
          && choice.asks == 5 && !strcmp(navigation_current(nav)->url, first));
    layout = &browser_engine_navigation(engine)->page.layout;
    CHECK(layout->link_count && browser_engine_focus_node(engine, layout->links[0].node)
          && browser_engine_activate(engine, &action) && action.type == CONTROLLER_ACTION_NAVIGATE);
    char agreed_link[] = "/tmp/tilefinch-draft-confirm-link-XXXXXX";
    CHECK(draft_replay_begin(agreed_link, "GET", "https://tabs.example/next", "", other));
    choice.leave = false;
    CHECK(!browser_engine_begin_navigation_action(engine, &action, 4096, 1000)
          && choice.asks == 6 && !browser_engine_navigation_pending(engine));
    FetchTraceReplayStats before_leave = {0};
    CHECK(fetch_trace_replay_stats(&before_leave) && before_leave.request_count == 0u);
    choice.leave = true;
    CHECK(browser_engine_begin_navigation_action(engine, &action, 4096, 1000)
          && choice.asks == 7 && draft_navigation_succeeds(engine)
          && draft_replay_end(agreed_link) && !strcmp(navigation_current(nav)->url, action.url));
    tilefinch_platform_set_services(NULL);
    browser_tabs_destroy(tabs);
    CHECK(browser_engine_shutdown(engine) && budget->current == 0);
    browser_engine_destroy(engine);
    return 0;
}

/* Text a page script put in a field is not a draft: leaving asks nothing
   and keeps low-memory replacement, though the value is too long to
   record. (Before, any value that differed from the HTML one counted, so
   this page asked on every link and replaced transactionally.) Text the
   user typed still asks. */
static int test_script_filled_field_is_not_a_draft(void)
{
    BrowserConfig config;
    browser_config_init(&config, NULL);
    config.memory_limit = 16u * 1024u * 1024u;
    config.resources.enabled = config.fonts.enabled = false;
    config.javascript.enabled = true;
    config.javascript.document_scripts_enabled = true;
    config.navigation_replacement_mode = NAVIGATION_REPLACEMENT_LOW_MEMORY;
    BrowserEngine *engine = browser_engine_create(&config, NULL, 0);
    CHECK(engine != NULL);
    static const char page[] = "<title>Filled</title>"
        "<input id=filled><input id=typed><a href='/next'>Next</a>"
        "<script>document.getElementById('filled').value="
        "'s'.repeat(200)</script>";
    static const char other[] = "<title>Next</title><p>Next page</p>";
    CHECK(browser_engine_commit_html(engine, "https://tabs.example/filled",
                                     page, sizeof(page) - 1u, true));
    NavigationSession *nav = browser_engine_navigation(engine);
    char value[256];
    CHECK(focus_control_id(engine, "filled")
          && browser_engine_text_value(engine, value, sizeof(value), NULL)
          && strlen(value) == 200u);
    DraftDecision choice = {0};
    TilefinchPlatformServices dialog = {.context = &choice, .confirm_draft_loss = confirm_loss};
    tilefinch_platform_set_services(&dialog);
    ControllerAction action = {0};
    const LayoutDocument *layout = &nav->page.layout;
    CHECK(layout->link_count != 0u
          && browser_engine_focus_node(engine, layout->links[0].node)
          && browser_engine_activate(engine, &action)
          && action.type == CONTROLLER_ACTION_NAVIGATE);
    size_t fallbacks = nav->performance.low_memory_transactional_fallbacks;
    char replay[] = "/tmp/tilefinch-draft-script-XXXXXX";
    CHECK(draft_replay_begin(replay, "GET", "https://tabs.example/next", "", other));
    bool began = browser_engine_begin_navigation_action(engine, &action, 4096, 1000);
    if (!began || choice.asks != 0
        || nav->performance.low_memory_transactional_fallbacks != fallbacks)
        fprintf(stderr, "script-filled field: began=%d asks=%u fallbacks=%zu/%zu\n",
                began, choice.asks,
                nav->performance.low_memory_transactional_fallbacks, fallbacks);
    CHECK(began && choice.asks == 0
          && nav->performance.low_memory_transactional_fallbacks == fallbacks
          && draft_navigation_succeeds(engine) && draft_replay_end(replay));
    CHECK(browser_engine_commit_html(engine, "https://tabs.example/filled",
                                     page, sizeof(page) - 1u, true));
    char typed[200];
    memset(typed, 't', sizeof(typed) - 1u);
    typed[sizeof(typed) - 1u] = '\0';
    layout = &nav->page.layout;
    CHECK(focus_control_id(engine, "typed")
          && browser_engine_replace_text(engine, typed, sizeof(typed) - 1u)
          && layout->link_count != 0u
          && browser_engine_focus_node(engine, layout->links[0].node)
          && browser_engine_activate(engine, &action)
          && action.type == CONTROLLER_ACTION_NAVIGATE
          && !browser_engine_begin_navigation_action(engine, &action, 4096, 1000)
          && choice.asks == 1);
    tilefinch_platform_set_services(NULL);
    CHECK(browser_engine_shutdown(engine));
    browser_engine_destroy(engine);
    return 0;
}

static bool control_id_draft(BrowserEngine *engine, const char *id)
{
    const LayoutDocument *layout = &browser_engine_navigation(engine)->page.layout;
    size_t length = strlen(id);
    for (size_t i = 0; i < layout->control_count; i++) {
        lxb_dom_node_t *node = layout->controls[i].node;
        size_t actual_length = 0;
        const char *actual = document_attribute(node, "id", &actual_length);
        if (actual != NULL && length == actual_length && !memcmp(actual, id, length))
            return document_control_user_draft(node);
    }
    return false;
}

static bool leave_by_link(BrowserEngine *engine, const char *replay_name,
                          const char *url, const char *html)
{
    const LayoutDocument *layout = &browser_engine_navigation(engine)->page.layout;
    ControllerAction action = {0};
    char replay[64];
    snprintf(replay, sizeof(replay), "/tmp/tilefinch-%s-XXXXXX", replay_name);
    return layout->link_count != 0u
        && browser_engine_focus_node(engine, layout->links[0].node)
        && browser_engine_activate(engine, &action)
        && action.type == CONTROLLER_ACTION_NAVIGATE
        && draft_replay_begin(replay, "GET", url, "", html)
        && browser_engine_begin_navigation_action(engine, &action, 4096, 1000)
        && draft_navigation_succeeds(engine) && draft_replay_end(replay);
}

static bool go_back(BrowserEngine *engine, const char *url, const char *html)
{
    char replay[] = "/tmp/tilefinch-draft-slots-back-XXXXXX";
    return draft_replay_begin(replay, "GET", url, "", html)
        && browser_engine_begin_navigation_history(engine, false, 4096, 1000)
        && draft_navigation_succeeds(engine) && draft_replay_end(replay);
}

/* The user's draft takes a history slot before values only a page script
   set, and Back restores those script values as the page's, not as drafts.
   (Before, nine script-filled fields ahead of the typed one took all eight
   slots, so leaving asked "Leave without saving?" and Back lost the draft;
   and every value restored on Back counted as a draft, so the page could no
   longer be replaced to save memory when left again.) */
static int test_user_drafts_take_history_slots_first(void)
{
    BrowserConfig config;
    browser_config_init(&config, NULL);
    config.memory_limit = 16u * 1024u * 1024u;
    config.resources.enabled = config.fonts.enabled = false;
    config.javascript.enabled = true;
    config.javascript.document_scripts_enabled = true;
    config.navigation_replacement_mode = NAVIGATION_REPLACEMENT_LOW_MEMORY;
    BrowserEngine *engine = browser_engine_create(&config, NULL, 0);
    CHECK(engine != NULL);
    static const char first[] = "https://tabs.example/filled-form";
    static const char next[] = "https://tabs.example/next";
    static const char page[] = "<title>Filled form</title>"
        "<input id=s0><input id=s1><input id=s2><input id=s3><input id=s4>"
        "<input id=s5><input id=s6><input id=s7><input id=s8>"
        "<input id=typed><a href='/next'>Next</a>"
        "<script>for (var i = 0; i < 9; i++)"
        " document.getElementById('s' + i).value = 'filled ' + i</script>";
    static const char other[] = "<title>Next</title><p>Next page</p>";
    CHECK(browser_engine_commit_html(engine, first, page, sizeof(page) - 1u, true));
    NavigationSession *nav = browser_engine_navigation(engine);
    DraftDecision choice = {0};
    TilefinchPlatformServices dialog = {.context = &choice, .confirm_draft_loss = confirm_loss};
    tilefinch_platform_set_services(&dialog);
    char value[64];
    CHECK(focus_control_id(engine, "typed")
          && browser_engine_replace_text(engine, "my draft", 8u)
          && control_id_draft(engine, "typed") && !control_id_draft(engine, "s0"));
    /* The typed field is recorded, so leaving asks nothing. */
    bool left = leave_by_link(engine, "draft-slots-link", next, other);
    if (!left || choice.asks != 0)
        fprintf(stderr, "draft behind script values: left=%d asks=%u\n", left, choice.asks);
    CHECK(left && choice.asks == 0);
    CHECK(go_back(engine, first, page)
          && focus_control_id(engine, "typed")
          && browser_engine_text_value(engine, value, sizeof(value), NULL)
          && !strcmp(value, "my draft") && control_id_draft(engine, "typed")
          && focus_control_id(engine, "s0")
          && browser_engine_text_value(engine, value, sizeof(value), NULL)
          && !strcmp(value, "filled 0"));
    /* A restored script value is the page's; the restored typed one is still
       the user's, so leaving keeps the incumbent page. */
    for (char ch = '0'; ch <= '8'; ch++) {
        char id[] = {'s', ch, '\0'};
        if (control_id_draft(engine, id)) fprintf(stderr, "restored %s counts as a draft\n", id);
        CHECK(!control_id_draft(engine, id));
    }
    size_t fallbacks = nav->performance.low_memory_transactional_fallbacks;
    CHECK(leave_by_link(engine, "draft-slots-kept", next, other)
          && choice.asks == 0
          && nav->performance.low_memory_transactional_fallbacks == fallbacks + 1u);
    /* With the draft cleared, only script values remain after Back, and the
       page may be replaced to save memory when left again. */
    CHECK(go_back(engine, first, page)
          && focus_control_id(engine, "typed")
          && browser_engine_replace_text(engine, "", 0u)
          && !control_id_draft(engine, "typed"));
    CHECK(leave_by_link(engine, "draft-slots-clear", next, other)
          && go_back(engine, first, page)
          && focus_control_id(engine, "s0")
          && browser_engine_text_value(engine, value, sizeof(value), NULL)
          && !strcmp(value, "filled 0"));
    fallbacks = nav->performance.low_memory_transactional_fallbacks;
    CHECK(leave_by_link(engine, "draft-slots-script", next, other) && choice.asks == 0);
    if (nav->performance.low_memory_transactional_fallbacks != fallbacks)
        fprintf(stderr, "script-only page after Back kept as a draft\n");
    CHECK(nav->performance.low_memory_transactional_fallbacks == fallbacks);
    tilefinch_platform_set_services(NULL);
    CHECK(browser_engine_shutdown(engine));
    browser_engine_destroy(engine);
    return 0;
}

/* A request that cannot be met is refused before the draft question, and
   one made while a page loads says so. (Before, five tabs and a long draft
   asked "Leave without saving?" and then refused with FIVE TAB LIMIT; a
   request during a load reported KEEP ONE TAB OPEN.) */
static int test_tab_refusals_precede_the_draft_question(void)
{
    BrowserConfig config;
    browser_config_init(&config, NULL);
    config.memory_limit = 8u * 1024u * 1024u;
    config.javascript.enabled = config.resources.enabled = config.fonts.enabled = false;
    BrowserEngine *engine = browser_engine_create(&config, NULL, 0);
    CHECK(engine != NULL);
    static const char page[] = "<title>Draft</title>"
        "<input id=note name=note><a href='/next'>Next</a>";
    static const char other[] = "<title>Next</title><p>Next page</p>";
    CHECK(browser_engine_commit_html(engine, "https://tabs.example/draft",
                                     page, sizeof(page) - 1u, true));
    Budget *budget = browser_engine_budget(engine);
    BrowserTabs *tabs = browser_tabs_create(budget, browser_engine_navigation(engine));
    CHECK(tabs != NULL);
    char draft[200];
    memset(draft, 'n', sizeof(draft) - 1u);
    draft[sizeof(draft) - 1u] = '\0';
    CHECK(focus_control_id(engine, "note")
          && browser_engine_replace_text(engine, draft, sizeof(draft) - 1u));
    DraftDecision choice = {.leave = true};
    TilefinchPlatformServices dialog = {.context = &choice, .confirm_draft_loss = confirm_loss};
    tilefinch_platform_set_services(&dialog);
    BrowserTabTransition transition = {0};
    char destination[NAVIGATION_URL_LIMIT];
    CHECK(browser_tabs_request(tabs, engine, true, BROWSER_TAB_SWITCH, 3,
              "https://tabs.example/", NULL, &transition, destination)
              == BROWSER_TAB_REQUEST_REFUSED
          && choice.asks == 0);
    while (browser_tabs_count(tabs) < BROWSER_TAB_LIMIT) {
        size_t index = 0;
        CHECK(browser_tabs_add(tabs, "https://tabs.example/", "Tab", &index));
    }
    CHECK(browser_tabs_select(tabs, 0));
    BrowserTabRequestResult full = browser_tabs_request(
        tabs, engine, true, BROWSER_TAB_NEW, 0, "https://tabs.example/",
        NULL, &transition, destination);
    if (full != BROWSER_TAB_REQUEST_REFUSED || choice.asks != 0)
        fprintf(stderr, "five tabs: result=%d asks=%u\n", (int) full, choice.asks);
    CHECK(full == BROWSER_TAB_REQUEST_REFUSED && choice.asks == 0 && !transition.pending
          && !strcmp(psp_tabs_refusal_status((TilefinchTabRequest)full, browser_tabs_count(tabs), PSP_UI_ACTION_NEW_TAB),
                     "FIVE TAB LIMIT"));
    ControllerAction action = {0};
    NavigationSession *nav = browser_engine_navigation(engine);
    char replay[] = "/tmp/tilefinch-tab-busy-XXXXXX";
    CHECK(nav->page.layout.link_count != 0u
          && browser_engine_focus_node(engine, nav->page.layout.links[0].node)
          && browser_engine_activate(engine, &action)
          && draft_replay_begin(replay, "GET", "https://tabs.example/next", "", other)
          && browser_engine_begin_navigation_action(engine, &action, 4096, 1000)
          && browser_engine_navigation_pending(engine) && choice.asks == 1);
    BrowserTabRequestResult loading = browser_tabs_request(
        tabs, engine, true, BROWSER_TAB_SWITCH, 1, "https://tabs.example/",
        NULL, &transition, destination);
    const char *status = psp_tabs_refusal_status(
        (TilefinchTabRequest)loading, browser_tabs_count(tabs), PSP_UI_ACTION_SWITCH_TAB);
    if (status == NULL || strcmp(status, "WAIT FOR THE PAGE TO FINISH, THEN RETRY"))
        fprintf(stderr, "tab during load: result=%d status=%s\n", (int) loading,
                status == NULL ? "(none)" : status);
    CHECK(status != NULL
          && !strcmp(status, "WAIT FOR THE PAGE TO FINISH, THEN RETRY")
          && choice.asks == 1 && !transition.pending
          && draft_navigation_succeeds(engine) && draft_replay_end(replay));
    tilefinch_platform_set_services(NULL);
    browser_tabs_destroy(tabs);
    CHECK(browser_engine_shutdown(engine) && budget->current == 0);
    browser_engine_destroy(engine);
    return 0;
}

/* A refused allocation while replacing the other tab's history with the
   committed page must not leave the engine with no history entry. */
static int test_recovered_history_keeps_an_entry(void)
{
    BrowserConfig config;
    browser_config_init(&config, NULL);
    config.memory_limit = 8u * 1024u * 1024u;
    config.javascript.enabled = config.resources.enabled = config.fonts.enabled = false;
    BrowserEngine *engine = browser_engine_create(&config, NULL, 0);
    CHECK(engine != NULL);
    static const char html[] = "<title>Test</title><p>Readable</p>";
    CHECK(browser_engine_commit_html(engine, "https://tabs.example/a",
                                     html, sizeof(html) - 1u, true)
          && browser_engine_commit_html(engine, "https://tabs.example/b",
                                        html, sizeof(html) - 1u, true)
          && browser_engine_commit_html(engine, "https://tabs.example/new",
                                        html, sizeof(html) - 1u, false));
    BrowserFrontendSnapshot view;
    CHECK(browser_engine_frontend_snapshot(engine, &view)
          && view.navigation->history_count >= 2);
    Budget *budget = browser_engine_budget(engine);
    budget_inject_failure_after(budget, 0);
    browser_engine_recover_tab_history(engine);
    budget_clear_failure_injection(budget);
    CHECK(browser_engine_frontend_snapshot(engine, &view)
          && view.navigation->history_count == 1
          && view.navigation->history_index == 0
          && !strcmp(navigation_current(view.navigation)->url,
                     "https://tabs.example/new"));
    CHECK(browser_engine_shutdown(engine) && budget->current == 0);
    browser_engine_destroy(engine);
    return 0;
}

static int test_basic_tab_restores_its_own_view(void)
{
    BrowserConfig config;
    browser_config_init(&config, NULL);
    config.memory_limit = 8u * 1024u * 1024u;
    config.javascript.enabled = config.resources.enabled = config.fonts.enabled = false;
    BrowserEngine *engine = browser_engine_create(&config, NULL, 0);
    CHECK(engine != NULL);
    static const char url[] = "https://tabs.example/basic";
    static const char other_url[] = "https://tabs.example/other";
    static const char redirect_url[] = "https://tabs.example/redirect";
    static const char other[] = "<title>Other tab</title><p>Other page</p>";
    static const char opening[] = "<!doctype html><main><h1>Article</h1>"
        "<p>A readable article with an ordinary search form and a related link.</p>"
        "<form role=search action='/search'><input id=note type=search name=q value=original></form>";
    char html[4096];
    size_t bytes = sizeof(opening) - 1u;
    memcpy(html, opening, bytes);
    for (size_t p = 0; p < 28u; p++) {
        static const char paragraph[] = "<p>One more paragraph on this article.</p>";
        memcpy(html + bytes, paragraph, sizeof(paragraph) - 1u);
        bytes += sizeof(paragraph) - 1u;
    }
    static const char ending[] = "<a id=chapter href='/next'>Next chapter</a></main>";
    memcpy(html + bytes, ending, sizeof(ending));
    bytes += sizeof(ending) - 1u;
    CHECK(browser_engine_commit_html(engine, url, html, bytes, true));
    char css[SITE_ADAPTER_READER_CSS_LIMIT], adapter[32];
    CHECK(site_adapter_reader_css(url, SITE_ADAPTER_READER_FONT_SANS, 100u,
          css, sizeof(css), adapter, sizeof(adapter))
          && browser_engine_prepare_basic_view(engine, NULL)
          && browser_engine_apply_basic_presentation(engine, css, strlen(css))
          && browser_engine_activate_basic_view(engine));
    PageSelection selection;
    CHECK(browser_engine_selection_begin(engine, &selection, 0, 0)
          && browser_engine_selection_render(engine, &selection));
    NavigationSession *navigation = browser_engine_navigation(engine);
    const LayoutDocument *layout = &navigation->page.layout;
    size_t input = 0;
    while (input < layout->control_count
          && !document_node_is_tag(layout->controls[input].node, LXB_TAG_INPUT)) input++;
    CHECK(input < layout->control_count
          && browser_engine_focus_node(engine, layout->controls[input].node)
          && browser_engine_replace_text(engine, "retained", 8u)
          && layout->link_count > 0u
          && browser_engine_focus_node(engine, layout->links[0].node));
    int saved_scroll = navigation_current(navigation)->scroll_y;
    CHECK(saved_scroll > 0);
    Budget *budget = browser_engine_budget(engine);
    BrowserTabs *tabs = browser_tabs_create(budget, navigation);
    CHECK(tabs != NULL);
    BrowserTabTransition transition = {0};
    char target[NAVIGATION_URL_LIMIT];
    CHECK(browser_tabs_request(tabs, engine, true, BROWSER_TAB_NEW, 0,
          other_url, NULL, &transition, target) == BROWSER_TAB_REQUEST_LOAD
          && browser_engine_commit_html(engine, target, other, sizeof(other) - 1u, false)
          && browser_tabs_finish(tabs, engine, &transition, true, false, NULL));
    CHECK(browser_tabs_request(tabs, engine, true, BROWSER_TAB_SWITCH, 0,
          other_url, NULL, &transition, target) == BROWSER_TAB_REQUEST_LOAD
          && browser_engine_commit_html(engine, target, html, bytes, false)
          && !navigation->page.basic_presentation
          && browser_tabs_finish(tabs, engine, &transition, true, false, NULL));
    CHECK(navigation->page.basic_presentation);
    BrowserFrontendSnapshot snapshot;
    CHECK(browser_engine_frontend_snapshot(engine, &snapshot)
          && navigation_current(navigation)->scroll_y == saved_scroll
          && snapshot.controller->focus_kind == CONTROLLER_FOCUS_LINK
          && !strcmp(layout->links[snapshot.controller->focus_index].url, "/next"));
    CHECK(input < layout->control_count
          && browser_engine_focus_node(engine, layout->controls[input].node));
    char value[32];
    CHECK(browser_engine_text_value(engine, value, sizeof(value), NULL)
          && !strcmp(value, "retained"));
    CHECK(browser_engine_focus_node(engine, layout->links[0].node)
          && browser_engine_history_restore_scroll(engine, saved_scroll));
    CHECK(browser_tabs_request(tabs, engine, true, BROWSER_TAB_SWITCH, 1,
          other_url, NULL, &transition, target) == BROWSER_TAB_REQUEST_LOAD
          && browser_engine_commit_html(engine, target, other, sizeof(other) - 1u, false)
          && browser_tabs_finish(tabs, engine, &transition, true, false, NULL));
    CHECK(browser_tabs_request(tabs, engine, true, BROWSER_TAB_SWITCH, 0,
          other_url, NULL, &transition, target) == BROWSER_TAB_REQUEST_LOAD
          && browser_engine_commit_html(engine, redirect_url, html, bytes, false)
          && browser_tabs_finish(tabs, engine, &transition, true, false, NULL)
          && !navigation->page.basic_presentation
          && focus_control_id(engine, "note")
          && browser_engine_text_value(engine, value, sizeof(value), NULL)
          && !strcmp(value, "original"));
    /* Leave the changed landing in the history and reload both tabs.
       Back in this tab must still request the original address and resume
       its saved Basic article, focus, viewport and private draft. */
    CHECK(browser_engine_commit_html(engine, other_url, other, sizeof(other) - 1u, true));
    CHECK(browser_tabs_request(tabs, engine, true, BROWSER_TAB_SWITCH, 1,
        other_url, NULL, &transition, target) == BROWSER_TAB_REQUEST_LOAD);
    CHECK(browser_engine_commit_html(engine, target, other, sizeof(other) - 1u, false)
          && browser_tabs_finish(tabs, engine, &transition, true, false, NULL));
    CHECK(browser_tabs_request(tabs, engine, true, BROWSER_TAB_SWITCH, 0,
        other_url, NULL, &transition, target) == BROWSER_TAB_REQUEST_LOAD);
    CHECK(browser_engine_commit_html(engine, target, other, sizeof(other) - 1u, false)
          && browser_tabs_finish(tabs, engine, &transition, true, false, NULL));
    CHECK(go_back(engine, url, html));
    CHECK(navigation->page.basic_presentation);
    CHECK(browser_engine_frontend_snapshot(engine, &snapshot)
          && snapshot.controller->focus_kind == CONTROLLER_FOCUS_LINK);
    CHECK(navigation_current(navigation)->scroll_y == saved_scroll);
    CHECK(focus_control_id(engine, READER_EXTRACTED_ANCHOR_PREFIX "note")
          && browser_engine_text_value(engine, value, sizeof(value), NULL)
          && !strcmp(value, "retained"));
    CHECK(browser_engine_commit_html(engine, redirect_url, html, bytes, true));
    /* A Basic tab with no edits has no allocated control records. It still
       owns its focused link and the viewport of the extracted article. */
    CHECK(browser_engine_prepare_basic_view(engine, NULL)
          && browser_engine_apply_basic_presentation(engine, css, strlen(css))
          && browser_engine_activate_basic_view(engine)
          && layout->link_count > 0u
          && browser_engine_focus_node(engine, layout->links[0].node));
    saved_scroll = navigation_current(navigation)->scroll_y;
    CHECK(saved_scroll > 0
          && browser_tabs_request(tabs, engine, true, BROWSER_TAB_SWITCH, 1,
             other_url, NULL, &transition, target) == BROWSER_TAB_REQUEST_LOAD
          && browser_engine_commit_html(engine, target, other, sizeof(other) - 1u, false)
          && browser_tabs_finish(tabs, engine, &transition, true, false, NULL)
          && browser_tabs_request(tabs, engine, true, BROWSER_TAB_SWITCH, 0,
             other_url, NULL, &transition, target) == BROWSER_TAB_REQUEST_LOAD
          && browser_engine_commit_html(engine, target, html, bytes, false)
          && browser_tabs_finish(tabs, engine, &transition, true, false, NULL)
          && browser_engine_frontend_snapshot(engine, &snapshot)
          && snapshot.controller->focus_kind == CONTROLLER_FOCUS_LINK
          && navigation_current(navigation)->scroll_y == saved_scroll);
    browser_tabs_destroy(tabs);
    CHECK(browser_engine_shutdown(engine) && budget->current == 0);
    browser_engine_destroy(engine);
    return 0;
}

static int test_split_tab_ownership(void)
{
    BrowserConfig config;
    CHECK(browser_config_init_psp(&config, BROWSER_PSP_MEMORY_STRICT));
    TilefinchView *v = tilefinch_device_create(&config, NULL, 0);
    CHECK(v);
    const char *first = "https://example.test/start", *next = "https://example.test/next";
    const char *later = "https://example.test/later";
    const char page[] = "<title>Article</title><p>one</p>";
    char session[160], url[TILEFINCH_URL_CAPACITY];
    snprintf(session, sizeof(session), "/tmp/tilefinch-split-tabs-%ld.bin", (long)getpid());
    CHECK(tilefinch_view_load_html(v, first, page, sizeof(page)-1));
    CHECK(tilefinch_view_load_html(v, next, page, sizeof(page)-1));
    CHECK(tilefinch_view_start_tabs(v, NULL) == TILEFINCH_TABS_CREATED);
    CHECK(tilefinch_view_queue_url(v, later, NULL));
    CHECK(tilefinch_view_checkpoint_tabs(v, true, session, NULL));
    CHECK(psp_tabs_request(v, true, PSP_UI_ACTION_SWITCH_TAB, 1, NULL, NULL, url)
          == TILEFINCH_TAB_LOAD && !strcmp(url, later));
    CHECK(tilefinch_view_tab_list(v).pending && tilefinch_view_tab_list(v).selected == 1);
    CHECK(psp_tabs_request(v, true, PSP_UI_ACTION_NEW_TAB, 0, first, NULL, url)
          == TILEFINCH_TAB_BUSY);
    CHECK(!tilefinch_view_capture_tab(v) && !tilefinch_view_checkpoint_tabs(v, true, session, NULL));
    CHECK(!tilefinch_view_switch_tab(v, 0) && !tilefinch_view_navigate(v, first));
    CHECK(tilefinch_view_begin_load(v, (TilefinchLoad){.url = later, .maximum_bytes = 65536,
          .timeout_ms = 10000}) == TILEFINCH_NAV_LOADING);
    CHECK(!tilefinch_view_retry_address(v, url, sizeof(url)));
    CHECK(tilefinch_view_stop_navigation(v, "cancel switch") == TILEFINCH_NAV_CANCELLED);
    CHECK(tilefinch_view_tab_list(v).pending); /* The split-phase host still owns settlement. */
    TilefinchTabCompletion done = tilefinch_view_finish_tabs(v, TILEFINCH_NAV_CANCELLED, false, NULL);
    CHECK(done.switching && !done.explicit_retry && done.closed_index == SIZE_MAX);
    CHECK(!tilefinch_view_tab_list(v).pending && tilefinch_view_tab_list(v).selected == 0);
    CHECK(tilefinch_view_tab_info(v, 1).queued);
    tilefinch_view_drop_temporary_tab(v); /* A probe alone never owns a tab. */
    CHECK(tilefinch_view_tab_list(v).count == 2);
    CHECK(tilefinch_view_begin_temporary_tab(v, first, "Temporary"));
    CHECK(!tilefinch_view_return_temporary_tab(v));
    tilefinch_view_drop_temporary_tab(v);
    CHECK(tilefinch_view_begin_temporary_tab(v, first, "Temporary"));
    CHECK(browser_engine_commit_html(tilefinch_view_engine(v), first, page, sizeof(page)-1, false));
    CHECK(tilefinch_view_finish_tabs(v, TILEFINCH_NAV_SUCCEEDED, false, NULL).switching);
    CHECK(!tilefinch_view_checkpoint_tabs(v, true, session, NULL));
    CHECK(!tilefinch_view_queue_url(v, later, NULL));
    CHECK(tilefinch_view_return_temporary_tab(v));
    CHECK(tilefinch_view_finish_tabs(v, TILEFINCH_NAV_FAILED, false, NULL).switching);
    tilefinch_view_drop_temporary_tab(v);
    CHECK(tilefinch_view_tab_list(v).count == 2 && tilefinch_view_tab_list(v).selected == 0);
    CHECK(!strcmp(tilefinch_view_tab_info(v, 0).url, next));
    CHECK(tilefinch_view_destroy(v));

    v = tilefinch_device_create(&config, NULL, 0);
    CHECK(v && tilefinch_view_load_html(v, next, page, sizeof(page)-1));
    CHECK(tilefinch_view_start_tabs(v, session) == TILEFINCH_TABS_RESTORED);
    CHECK(tilefinch_view_tab_list(v).count == 2 && tilefinch_view_tab_list(v).selected == 0);
    CHECK(tilefinch_view_history_target(v, false, url, sizeof(url)) && !strcmp(url, first));
    CHECK(psp_tabs_request(v, true, PSP_UI_ACTION_NEW_TAB, 0, TILEFINCH_HOMEPAGE_URL, NULL, url)
          == TILEFINCH_TAB_LOAD);
    CHECK(tilefinch_view_commit_native_tab(v, url, "Home", false, NULL));
    CHECK(!strcmp(tilefinch_view_tab_info(v, 2).url, TILEFINCH_HOMEPAGE_URL));
    CHECK(psp_tabs_request(v, false, PSP_UI_ACTION_CLOSE_TAB, 2, NULL, NULL, url)
          == TILEFINCH_TAB_LOAD && !strcmp(url, later));
    CHECK(browser_engine_commit_html(tilefinch_view_engine(v), url, page, sizeof(page)-1, false));
    done = tilefinch_view_finish_tabs(v, TILEFINCH_NAV_SUCCEEDED, false, NULL);
    CHECK(done.switching && done.restored && done.closed_index == 2);
    CHECK(tilefinch_view_tab_list(v).count == 2 && tilefinch_view_tab_list(v).selected == 1);
    CHECK(tilefinch_view_clear_tab_session(v, session) && access(session, F_OK) != 0);
    CHECK(tilefinch_view_destroy(v));
    return 0;
}

int main(int argc, char **argv)
{
    if (argc == 2 && !strcmp(argv[1], "--selection-only"))
        return test_retained_tab_selection_and_failure();
    if (argc == 2 && !strcmp(argv[1], "--draft-only"))
        return test_tab_draft_stays_with_its_form();
    if (argc == 2 && !strcmp(argv[1], "--tab-refusals-only"))
        return test_tab_refusals_precede_the_draft_question();
    if (argc == 2 && !strcmp(argv[1], "--script-draft-only"))
        return test_script_filled_field_is_not_a_draft();
    if (argc == 2 && !strcmp(argv[1], "--draft-slots-only"))
        return test_user_drafts_take_history_slots_first();
    if (argc == 2 && !strcmp(argv[1], "--basic-only"))
        return test_basic_tab_restores_its_own_view();
    if (test_local_action_document() || test_split_tab_ownership() || test_context_browsing() || test_text_picker()
        || test_link_tools() || test_image_hold()
        || test_native_surface_capture() || test_retained_tab_selection_and_failure()
        || test_session_storage_follows_tab_identity()
        || test_committed_tab_restore_boundaries()
        || test_tab_draft_stays_with_its_form()
        || test_script_filled_field_is_not_a_draft()
        || test_user_drafts_take_history_slots_first()
        || test_tab_refusals_precede_the_draft_question()
        || test_recovered_history_keeps_an_entry()
        || test_basic_tab_restores_its_own_view()) return 1;
    puts("tab lifecycle tests passed");
    return 0;
}

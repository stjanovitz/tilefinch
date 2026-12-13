/* Same public calls and assertions in two separately linked processes.
   The only target-specific operation is creating the view. */
#include "tilefinch/embed.h"
#include "tilefinch/advanced.h"
#include "tilefinch/view_tabs.h"
#ifdef PARITY_DEVICE
#include "tilefinch/device.h"
#endif
#include <stdio.h>
#include <string.h>

#define CHECK(e) do { if (!(e)) { fprintf(stderr, "line %d: %s\n", __LINE__, #e); return 1; } } while (0)

static TilefinchView *open_client(const char *font)
{
#ifdef PARITY_DEVICE
    TilefinchDeviceOptions options = {
        .policy = TILEFINCH_DEVICE_REALISTIC, .memory_bytes = 32u << 20,
        .heap_bytes = 5u << 20, .app_heap_bytes = 9u << 20, .scripts = 8,
        .script_bytes = 65536, .script_file_bytes = 65536, .script_timeout_ms = 1000,
        .sans = font, .serif = "DejaVuSerif-Latin.ttf", .italic = "DejaVuSans-Oblique-Latin.ttf",
        .bold = "DejaVuSans-Bold-Latin.ttf", .serif_bold = "DejaVuSerif-Bold-Latin.ttf",
        .metric = "TilefinchSans-Regular.ttf", .metric_bold = "TilefinchSans-Bold.ttf"
    };
    TilefinchDeviceSetup *setup = NULL;
    if (tilefinch_prepare_device(&options, &setup, NULL) != TILEFINCH_SETUP_OK)
        return NULL;
    return tilefinch_open_device(setup, NULL, 0);
#else
    TilefinchViewConfig options;
    tilefinch_view_config_init(&options);
    options.width = 480;
    options.height = 272;
    options.sans_font_path = font;
    return tilefinch_view_create(&options, NULL, 0);
#endif
}

int main(int argc, char **argv)
{
    CHECK(argc == 2);
    TilefinchView *v = open_client(argv[1]);
    CHECK(v);
    const char *first = "https://example.test/first", *next = "https://example.test/next";
    const char page[] = "<title>Form</title><input value=first><input value=second>"
                        "<div style='height:900px'>Article</div>";
    const char other[] = "<title>Second</title><p>Second article</p>";
    CHECK(tilefinch_view_load_html(v, first, page, sizeof(page)-1));
    CHECK(tilefinch_view_focus(v, true));
    TilefinchField field;
    char text[64];
    bool submit = true;
    CHECK(tilefinch_view_field(v, TILEFINCH_FIELD_CURRENT, &field));
    CHECK(tilefinch_view_commit_field(v, &field, "draft", 5, false, &submit) && !submit);
    CHECK(!tilefinch_view_commit_field(v, &field, "stale", 5, false, &submit));
    CHECK(tilefinch_view_field(v, TILEFINCH_FIELD_CURRENT, &field));
    CHECK(tilefinch_view_field_value(v, &field, text, sizeof(text)) && !strcmp(text, "draft"));
    CHECK(tilefinch_view_scroll(v, 40));
    TilefinchSnapshot before, now;
    CHECK(tilefinch_view_snapshot(v, &before) && before.state.scroll_y > 0);
    TilefinchLoad load = {.url = next, .record_history = true};
    CHECK(tilefinch_view_begin_load(v, load) == TILEFINCH_NAV_LOADING);
    CHECK(tilefinch_view_snapshot(v, &now) && now.navigation == TILEFINCH_NAV_LOADING
          && now.can_cancel && !strcmp(now.pending_url, next) && !strcmp(now.location, first));
    CHECK(!tilefinch_view_load_html(v, next, other, sizeof(other)-1));
    TilefinchFailure failure;
    CHECK(tilefinch_view_failure(v, &failure) && failure.code == TILEFINCH_FAILURE_BUSY);
    CHECK(tilefinch_view_stop_navigation(v, "cancel") == TILEFINCH_NAV_CANCELLED);
    CHECK(tilefinch_view_stop_navigation(v, "late") == TILEFINCH_NAV_CANCELLED);
    CHECK(tilefinch_view_snapshot(v, &now) && now.navigation == TILEFINCH_NAV_CANCELLED
          && !now.can_cancel && !now.can_retry && !now.pending_url[0]
          && before.document == now.document && before.state.scroll_y == now.state.scroll_y);
    CHECK(!tilefinch_view_failure(v, &failure));
    CHECK(tilefinch_view_field(v, TILEFINCH_FIELD_CURRENT, &field));
    CHECK(tilefinch_view_field_value(v, &field, text, sizeof(text)) && !strcmp(text, "draft"));

    CHECK(tilefinch_view_begin_load(v, (TilefinchLoad){.url = next, .maximum_bytes = SIZE_MAX})
          == TILEFINCH_NAV_FAILED);
    CHECK(tilefinch_view_failure(v, &failure) && failure.code == TILEFINCH_FAILURE_LIMIT);
    CHECK(tilefinch_view_begin_load(v, (TilefinchLoad){.url = next, .history_delta = -1})
          == TILEFINCH_NAV_FAILED);
    CHECK(tilefinch_view_failure(v, &failure) && failure.code == TILEFINCH_FAILURE_INVALID);
    /* A stalled request retires once. The old page survives and a fresh
       attempt is admitted without first clearing the view or its tabs. */
    CHECK(tilefinch_view_begin_load(v, load) == TILEFINCH_NAV_LOADING);
    TilefinchNavigationClock clock = {0};
    CHECK(tilefinch_view_supervise_navigation(v, &clock, UINT64_C(120000000), 0)
          == TILEFINCH_NAV_FAILED);
    CHECK(tilefinch_view_failure(v, &failure) && failure.retained_document
          && failure.page_loaded && failure.operation == TILEFINCH_OPERATION_NAVIGATION);
    CHECK(tilefinch_view_stop_navigation(v, "late") == TILEFINCH_NAV_FAILED);
    CHECK(tilefinch_view_begin_load(v, load) == TILEFINCH_NAV_LOADING);
    CHECK(!tilefinch_view_failure(v, &failure));
    CHECK(tilefinch_view_stop_navigation(v, "cancel retry") == TILEFINCH_NAV_CANCELLED);
    CHECK(tilefinch_view_load_html(v, next, other, sizeof(other)-1));
    CHECK(!tilefinch_view_failure(v, &failure));
    CHECK(tilefinch_view_history_html(v, false, first, page, sizeof(page)-1));
    CHECK(tilefinch_view_snapshot(v, &now) && now.state.can_forward
          && !strcmp(now.location, first) && now.state.scroll_y == before.state.scroll_y);
    CHECK(tilefinch_view_history_html(v, true, next, other, sizeof(other)-1));

    size_t index = 0;
    CHECK(tilefinch_view_queue_url(v, first, &index) && index == 1);
    char url[TILEFINCH_URL_CAPACITY];
    CHECK(tilefinch_view_begin_tab(v, true, TILEFINCH_TAB_SWITCH, index, NULL, NULL, url)
          == TILEFINCH_TAB_LOAD && !strcmp(url, first));
    CHECK(tilefinch_view_begin_load(v, (TilefinchLoad){.url = url}) == TILEFINCH_NAV_LOADING);
    CHECK(tilefinch_view_step(v, 0).navigation == TILEFINCH_NAV_LOADING);
    CHECK(tilefinch_view_cancel(v) && !tilefinch_view_cancel(v));
    CHECK(tilefinch_view_tab_list(v).pending);
    CHECK(tilefinch_view_finish_tabs(v, TILEFINCH_NAV_CANCELLED, false, NULL).switching);
    CHECK(!tilefinch_view_finish_tabs(v, TILEFINCH_NAV_CANCELLED, false, NULL).switching);
    CHECK(tilefinch_view_tab_list(v).selected == 0 && tilefinch_view_tab_info(v, 1).queued);
    CHECK(tilefinch_view_snapshot(v, &now) && !strcmp(now.location, next));
    CHECK(tilefinch_view_close_tab(v, index));
    /* Even a synchronous same-document Back needs one host settlement.
       A late Stop cannot turn its completed commit into cancellation. */
    const char link[] = "<a href=#here>Here</a><p id=here>Target</p>";
    CHECK(tilefinch_view_load_html(v, first, link, sizeof(link)-1));
    CHECK(tilefinch_view_focus(v, true) && tilefinch_view_activate(v));
    CHECK(tilefinch_view_history_local(v, -1));
    CHECK(tilefinch_view_begin_load(v, (TilefinchLoad){.history_delta = -1})
          == TILEFINCH_NAV_LOADING);
    CHECK(tilefinch_view_work(v, TILEFINCH_WORK_LOADING));
    CHECK(tilefinch_view_pump_navigation(v, NULL) == TILEFINCH_NAV_SUCCEEDED);
    CHECK(!tilefinch_view_work(v, TILEFINCH_WORK_LOADING));
    CHECK(tilefinch_view_stop_navigation(v, "late") == TILEFINCH_NAV_SUCCEEDED);
    CHECK(tilefinch_view_snapshot(v, &now) && now.navigation == TILEFINCH_NAV_SUCCEEDED
          && !strcmp(now.location, first) && now.state.can_forward);
    CHECK(tilefinch_view_destroy(v));
    return 0;
}

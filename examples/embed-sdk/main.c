#include <tilefinch/embed.h>

#include <stdio.h>
#include <string.h>

static const char first_url[] = "https://embedder.test/first";
static const char second_url[] = "https://embedder.test/second";
static const char first[] =
    "<!doctype html><meta name=viewport content='width=device-width, initial-scale=1'>"
    "<title>First</title><style>"
    "body{margin:0;height:960px;background:#101830}"
    "#status{position:absolute;left:8px;top:360px;width:32px;height:32px;background:#0000ff}"
    "#toggle{position:absolute;left:712px;top:680px;width:80px;height:64px;padding:0}"
    "#fragment{position:absolute;left:100px;top:650px;display:block;width:96px;height:32px}"
    "#top{position:absolute;top:0;left:0;width:32px;height:32px;background:#ff0000}"
    "</style><h1>Tilefinch core</h1><div style='height:960px'></div>"
    "<span id=top></span><div id=status></div><button id=toggle>Confirm</button>"
    "<a id=fragment href='#top'>Top</a><script>"
    "document.getElementById('toggle').addEventListener('click',function(){"
    "if(innerWidth===800 && innerHeight===480)"
    "document.getElementById('status').style.backgroundColor='#00ff00';});"
    "</script>";
static const char second[] = "<!doctype html><title>Second</title><p>Another page</p>";

/* Consume the frame within the borrow. A real window would upload it here. */
static bool sample(TilefinchView *view, int x, int y, uint16_t *color)
{
    for (unsigned i = 0; i < 128; i++) {
        TilefinchStep step = tilefinch_view_step(view, 16);
        if (step.paint == TILEFINCH_PAINT_READY) {
            TilefinchFrame f = step.frame;
            if (f.pixels == NULL || f.width != 800 || f.height != 480
                || f.stride_pixels != 800u) return false;
            *color = f.pixels[(size_t) y * f.stride_pixels + (size_t) x];
            return true;
        }
        if (step.frame.pixels != NULL || step.paint == TILEFINCH_PAINT_FAILED)
            return false;
    }
    return false;
}

static bool click(TilefinchView *view, int x, int y)
{
    return tilefinch_view_pointer(view, TILEFINCH_POINTER_DOWN, x, y)
        && tilefinch_view_pointer(view, TILEFINCH_POINTER_UP, x, y);
}

int main(void)
{
    if (!TILEFINCH_COMPATIBLE(0)) {
        fprintf(stderr, "Incompatible libtilefinch: headers %u, library %u\n",
                (unsigned)TILEFINCH_EMBED_API_VERSION, tilefinch_api_version());
        return 1;
    }
    TilefinchViewConfig config;
    tilefinch_view_config_init(&config);
    config.memory_bytes = 16u * 1024u * 1024u;
    char error[256] = {0};
    TilefinchView *view = tilefinch_view_create(&config, error, sizeof(error));
    if (view == NULL) {
        fprintf(stderr, "Failed to open the view: %s\n", error);
        return 1;
    }
    const char *failed = NULL;
    char url[128];
    uint16_t color = 0;
    TilefinchViewState state;
    TilefinchStep blank = tilefinch_view_step(view, 0);
#define CHECK(condition, message) do { \
    if (!(condition)) { failed = message; goto cleanup; } \
} while (0)
    CHECK(blank.paint == TILEFINCH_PAINT_IDLE && blank.frame.pixels == NULL
        && blank.navigation == TILEFINCH_NAV_IDLE && !blank.navigation_changed
        && tilefinch_view_state(view, &state) && !state.page_loaded,
        "blank view shouldn't expose a frame");
    CHECK(tilefinch_view_load_html(view, first_url, first, sizeof(first) - 1u)
        && sample(view, 16, 16, &color) && color == 0xf800u,
        "paint the local document");
    CHECK(tilefinch_view_scroll(view, 320)
        && sample(view, 16, 52, &color) && color == 0x001fu,
        "scroll to the blue status marker");
    CHECK(click(view, 752, 384) && sample(view, 16, 52, &color) && color == 0x07e0u,
        "dispatch a trusted click and publish its green result");
    CHECK(tilefinch_view_load_html(view, second_url, second, sizeof(second) - 1u),
        "commit a second local document");
    CHECK(tilefinch_view_history_target(view, false, url, sizeof(url))
        && strcmp(url, first_url) == 0
        && !tilefinch_view_history_html(view, false, second_url, first, sizeof(first) - 1u)
        && tilefinch_view_location(view, url, sizeof(url)) && strcmp(url, second_url) == 0,
        "refuse stale local history without moving");
    CHECK(tilefinch_view_history_html(view, false, first_url, first, sizeof(first) - 1u)
        && tilefinch_view_state(view, &state) && state.scroll_y == 320 && state.can_forward
        && sample(view, 16, 52, &color) && color == 0x001fu,
        "restore the local page and its scroll position");
    CHECK(click(view, 120, 346) && sample(view, 16, 16, &color) && color == 0xf800u
        && tilefinch_view_location(view, url, sizeof(url))
        && strcmp(url, "https://embedder.test/first#top") == 0,
        "activate a real link without a socket");
cleanup:
    if (failed != NULL) {
        (void) tilefinch_view_state(view, &state);
        fprintf(stderr, "%s (scroll=%d pixel=%04x; %s)\n",
                failed, state.scroll_y, (unsigned) color, tilefinch_view_error(view));
    }
    if (!tilefinch_view_destroy(view)) {
        fprintf(stderr, "The engine did not finish draining its budget\n");
        return 1;
    }
    if (failed == NULL) puts("PASS: installed Tilefinch API");
    return failed != NULL;
#undef CHECK
}

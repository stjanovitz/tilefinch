#include <tilefinch/advanced.h>
#include <stdio.h>
#include <string.h>

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "%d: %s\n", __LINE__, #x); return 1; } } while (0)

int main(int argc, char **argv)
{
    CHECK(argc == 2);
    const char *test = argv[1], *url = "https://local.test/page";
    TilefinchViewConfig cfg;
    tilefinch_view_config_init(&cfg);
    cfg.defer_links = true;
    char error[256] = {0};
    cfg.context = tilefinch_context_create(16u << 20, NULL);
    CHECK(cfg.context);
    TilefinchContext *owner = cfg.context;
    if (!strcmp(test, "sizes")) {
        TilefinchViewConfig short_config = cfg;
        CHECK(!tilefinch_view_config_init_sized(&short_config, sizeof(cfg)-1));
        CHECK(short_config.context == owner);
        short_config.struct_size--;
        CHECK(!tilefinch_view_create(&short_config, error, sizeof(error)) && *error);
        TilefinchStorage invalid = {0};
        TilefinchHostServices host = {.struct_size = sizeof(host), .storage = &invalid};
        CHECK(!tilefinch_context_create(16u << 20, &host));
        host.struct_size = offsetof(TilefinchHostServices, storage) + 1;
        CHECK(!tilefinch_context_create(16u << 20, &host));
        /* The absent trailing storage field must not be inspected. */
        host.struct_size = offsetof(TilefinchHostServices, storage);
        TilefinchContext *short_host = tilefinch_context_create(16u << 20, &host);
        CHECK(short_host && tilefinch_context_destroy(short_host));
        struct { TilefinchViewConfig config; int sentinel; } future = {.sentinel = 7};
        CHECK(tilefinch_view_config_init_sized(&future.config, sizeof(future)));
        CHECK(future.sentinel == 7 && future.config.struct_size == sizeof(cfg));
    } else if (!strcmp(test, "directories")) {
        TilefinchProfile profile = {.site_directory="profile", .script_cache_directory="./profile/."};
        CHECK(!tilefinch_context_set_profile(cfg.context, &profile));
        cfg.profile = &profile;
        CHECK(!tilefinch_view_create(&cfg, error, sizeof(error)) && *error);
        profile.script_cache_directory = "no-such-directory";
        CHECK(!tilefinch_view_create(&cfg, error, sizeof(error)) && *error);
        profile.script_cache_directory = "cache";
        TilefinchView *v = tilefinch_view_create(&cfg, error, sizeof(error));
        CHECK(v);
        TilefinchContext *other = tilefinch_context_create(16u << 20, NULL);
        CHECK(other);
        cfg.context = other;
        cfg.handle_downloads = true;
        CHECK(!tilefinch_view_create(&cfg, error, sizeof(error)));
        cfg.profile = NULL;
        TilefinchView *peer = tilefinch_view_create(&cfg, error, sizeof(error));
        CHECK(peer && !tilefinch_view_open_downloads(peer, "./profile/."));
        CHECK(tilefinch_view_destroy(peer) && tilefinch_context_destroy(other));
        CHECK(tilefinch_view_destroy(v));
    } else {
        TilefinchView *v = tilefinch_view_create(&cfg, error, sizeof(error));
        CHECK(v);
        TilefinchFailure failure;
        if (!strcmp(test, "profile")) {
            /* Round-trip the device's settings through this installed SDK. */
            const char body[] = "TILEFINCH_PROFILE\t1\nMEDIA\t240\t1\t0\t1\t0\t1\t0\n"
                "DISCOVERY\t0\nYTRESULTS\t1\nYTBANNER\t1\nYTCHSWITCH\t1\n"
                "YTLOGIN\t2\nQUICKSEARCH\t1\t1\n";
            const char *path = "device-profile.dat";
            uint32_t sum = 2166136261u;
            for (size_t i = 0; i < sizeof(body)-1; i++)
                sum = (sum ^ (unsigned char)body[i]) * 16777619u;
            FILE *file = fopen(path, "wb");
            CHECK(file && fprintf(file, "%sEND\t%zu\t%08X\n", body, sizeof(body)-1, (unsigned)sum) > 0);
            CHECK(!fclose(file) && tilefinch_view_open_profile(v, path));
            TilefinchPreferences prefs;
            CHECK(tilefinch_view_preferences(v, &prefs));
            prefs.zoom_percent = 125;
            CHECK(tilefinch_view_set_preferences(v, &prefs) && tilefinch_view_save_profile(v, path));
            char saved[4096] = {0};
            file = fopen(path, "rb");
            CHECK(file && fread(saved, 1, sizeof(saved)-1, file) && feof(file) && !fclose(file));
            CHECK(strstr(saved, "\nYTLOGIN\t2\n") && strstr(saved, "\nYTRESULTS\t1\n"));
            CHECK(strstr(saved, "\nYTBANNER\t1\n") && strstr(saved, "\nYTCHSWITCH\t1\n"));
            CHECK(strstr(saved, "\nDISCOVERY\t0\n") && strstr(saved, "\nQUICKSEARCH\t1\t1\n"));
            CHECK(strstr(saved, "\nMEDIA\t240\t1\t0\t1\t0\t1\t0\n"));
            CHECK(tilefinch_view_destroy(v));
            v = tilefinch_view_create(&cfg, error, sizeof(error));
            CHECK(v && tilefinch_view_open_profile(v, path));
            CHECK(tilefinch_view_preferences(v, &prefs) && prefs.zoom_percent == 125);
            CHECK(!remove(path));
        } else if (!strcmp(test, "field")) {
            char html[720], text[620];
            memset(text, 'a', 600);
            text[600] = 0;
            snprintf(html, sizeof(html), "<textarea>%s</textarea>", text);
            CHECK(tilefinch_view_load_html(v, url, html, strlen(html)));
            CHECK(tilefinch_view_focus(v, true));
            CHECK(tilefinch_view_insert_text(v, "z", 1));
            CHECK(tilefinch_view_select(v, 598, 601));
            CHECK(tilefinch_view_copy_selection(v, text, sizeof(text)) && !strcmp(text, "aaz"));
            CHECK(tilefinch_view_begin_composition(v) && tilefinch_view_end_composition(v, "é", 2));
            CHECK(!tilefinch_view_select(v, 599, 600));
            CHECK(tilefinch_view_backspace(v));
            CHECK(tilefinch_view_key(v, TILEFINCH_KEY_SELECT_ALL, false));
            CHECK(tilefinch_view_copy_selection(v, text, sizeof(text)) && strlen(text) == 598);
            char full[TILEFINCH_FIELD_BYTE_LIMIT+1], copy[sizeof(full)];
            memset(full, 'x', sizeof(full)-1);
            full[sizeof(full)-1] = 0;
            CHECK(tilefinch_view_insert_text(v, full, sizeof(full)-1));
            CHECK(!tilefinch_view_insert_text(v, "x", 1));
            CHECK(tilefinch_view_failure(v, &failure) && failure.code == TILEFINCH_FAILURE_LIMIT);
            CHECK(tilefinch_view_key(v, TILEFINCH_KEY_SELECT_ALL, false));
            CHECK(tilefinch_view_copy_selection(v, copy, sizeof(copy)) && !strcmp(copy, full));
        } else if (!strcmp(test, "wake")) {
            CHECK(tilefinch_view_step(NULL, 0).next_wakeup_ms > 0);
            CHECK(tilefinch_view_begin_load(v, (TilefinchLoad){.url=url}) == TILEFINCH_NAV_LOADING);
            TilefinchStep s = tilefinch_view_step(v, 0);
            CHECK(s.navigation == TILEFINCH_NAV_LOADING && s.next_wakeup_ms > 0);
            CHECK(tilefinch_view_cancel(v));
        } else {
            const char page[] = "<a href='/next'>Next</a>";
            CHECK(tilefinch_view_load_html(v, url, page, sizeof(page)-1));
            CHECK(tilefinch_view_focus(v, true) && tilefinch_view_activate(v));
            TilefinchEvent event;
            CHECK(tilefinch_view_poll_event(v, &event) && event.request_id);
            TilefinchStep before = tilefinch_view_step(v, 0);
            if (!strcmp(test, "invalid")) {
                CHECK(!tilefinch_view_navigate(v, "bad address"));
                CHECK(tilefinch_view_failure(v, &failure) && failure.code == TILEFINCH_FAILURE_INVALID);
            } else {
                CHECK(!tilefinch_view_activate(v));
                CHECK(tilefinch_view_failure(v, &failure) && *tilefinch_view_error(v)
                      && failure.code == TILEFINCH_FAILURE_REQUEST_PENDING);
                CHECK(!tilefinch_view_pointer(v, TILEFINCH_POINTER_DOWN, 10, 10));
                CHECK(!tilefinch_view_navigate(v, url));
                CHECK(tilefinch_view_failure(v, &failure) &&
                      failure.code == TILEFINCH_FAILURE_REQUEST_PENDING);
            }
            TilefinchStep after = tilefinch_view_step(v, 0);
            CHECK(after.navigation == before.navigation && !after.navigation_changed);
            CHECK(tilefinch_view_pending_request(v) == event.request_id);
            CHECK(tilefinch_view_answer_request(v, event.request_id, false));
            CHECK(!tilefinch_view_pending_request(v));
            CHECK(tilefinch_view_activate(v));
        }
        CHECK(tilefinch_view_destroy(v));
    }
    CHECK(tilefinch_context_destroy(owner));
    return 0;
}

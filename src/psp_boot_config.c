#include "tilefinch/psp_boot_config.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "media_backend_psp_policy.h"
#include "tilefinch/device_defaults.h"
#include "tilefinch/install_paths.h"
#include "tilefinch/frame_lite.h"
#include "tilefinch/platform.h"
#include "tilefinch/security_gate.h"
#include "tilefinch/site_adapter.h"
#include "tilefinch/update.h"

/* The defaults are the PSP app profile the host lab also uses
   (BROWSER_PSP_APP_* in tilefinch/device_defaults.h). */
#define PSP_DEFAULT_SCRIPT_HEAP_MB ((long) BROWSER_PSP_APP_SCRIPT_HEAP_MB)
#define PSP_DEFAULT_APP_HEAP_MB ((long) BROWSER_PSP_APP_INSTALLED_APP_HEAP_MB)
#define PSP_DEFAULT_SCRIPT_BOOT_WINDOW_KB \
    ((long) BROWSER_PSP_APP_SCRIPT_BOOT_WINDOW_KB)
#define PSP_DEFAULT_SCRIPT_TOTAL_MB ((long) BROWSER_PSP_APP_SCRIPT_TOTAL_MB)
#define PSP_DEFAULT_SCRIPT_FILE_KB ((long) BROWSER_PSP_APP_SCRIPT_FILE_KB)
#define PSP_DEFAULT_CSS_WIDTH 480L
#define PSP_DEFAULT_CSS_HEIGHT 272L

_Static_assert(
    PSP_DEFAULT_SCRIPT_FILE_KB
        <= PSP_DEFAULT_SCRIPT_TOTAL_MB * 1024L,
    "the PSP default per-script limit must fit the total script admission");

void psp_boot_config_defaults(PspBootConfig *config)
{
    if (config == NULL) return;
    memset(config, 0, sizeof(*config));
    snprintf(config->url, sizeof(config->url), "%s",
             TILEFINCH_HOMEPAGE_URL);
    snprintf(config->trace, sizeof(config->trace), "none");
    snprintf(config->profile, sizeof(config->profile), "realistic");
    config->tick_ms = 16;
    /*
     * Physical validation measured 43 MiB as allocatable through newlib
     * after the executable, VRAM, stacks, kernel modules, and network
     * reserve. This 32 MiB shared envelope leaves frontend/allocator
     * headroom while allowing a large page and the voice recognizer to
     * coexist.
     */
    /* Two thirds, which is where the fraction was hardcoded. */
    config->validation_media_seek_permille = 667;
    config->validation_media_stability_seconds = 120;
    config->validation_media_full_audio_window = 1;
    config->validation_js_profile = 1;
    config->validation_script_split = 2;
    config->validation_gc_pacing = 1;
    config->limit_mb = (long) BROWSER_PSP_APP_MEMORY_LIMIT_MB;
    config->heap_mb = PSP_DEFAULT_SCRIPT_HEAP_MB;
    config->app_heap_mb = PSP_DEFAULT_APP_HEAP_MB;
    /* Modern bootstraps and managed challenges can require one large,
       short-lived VM allocation even when their settled graph is much
       smaller.  This window is an allocator ceiling, not a reservation: all
       bytes remain charged to the 32 MiB page Budget, and the runtime returns
       the allowance after its bounded post-boot collection or at teardown.
       A live ChatGPT challenge qualified at a roughly 9.0 MiB QuickJS peak
       and 24.9 MiB total page peak with this 5 MiB + 4 MiB shape. */
    config->window_kb = PSP_DEFAULT_SCRIPT_BOOT_WINDOW_KB;
    config->total_mb = PSP_DEFAULT_SCRIPT_TOTAL_MB;
    config->file_kb = PSP_DEFAULT_SCRIPT_FILE_KB;
    config->count = (long) BROWSER_PSP_APP_SCRIPT_COUNT;
    config->gc_growth_pct = (long) BROWSER_PSP_APP_GC_GROWTH_PERCENT;
    config->lazy_functions = -1;
    config->page_task_yield = -1;
    config->interface_snapshot = -1;
    config->script_timeout_ms = (long) BROWSER_PSP_APP_SCRIPT_TIMEOUT_MS;
    config->css_width = PSP_DEFAULT_CSS_WIDTH;
    config->css_height = PSP_DEFAULT_CSS_HEIGHT;
    config->network_profile = 1;
}

#if !defined(__PSP__) || defined(TILEFINCH_PSP_VALIDATION_LOG)
static long boot_config_js_heap_detail;
static long boot_config_preconnect = 1;
static long boot_config_keyboard_warmup = 1;
static long boot_config_slice_parser_progress = 1;

bool psp_boot_config_validation_js_heap_detail(void)
{
    return boot_config_js_heap_detail == 1;
}

bool psp_boot_config_validation_preconnect_disabled(void)
{
    return boot_config_preconnect == 0;
}

bool psp_boot_config_validation_keyboard_warmup_disabled(void)
{
    return boot_config_keyboard_warmup == 0;
}

bool psp_boot_config_validation_slice_parser_progress_disabled(void)
{
    return boot_config_slice_parser_progress == 0;
}
#endif

bool psp_boot_config_automated(const PspBootConfig *config)
{
    if (config == NULL) return false;
    /* Every key psp_boot_config_disable_automation resets, away from its
       reset value. */
    return strcmp(config->trace, "none") != 0
        || config->trace_keyed != 0
        || config->trace_capture[0] != '\0'
        || config->ticks != 0
        || config->dump_frame != 0
        || config->exit_after_report != 0
        || config->interactive_validation_ticks != 0
        || config->validation_game_audio_reference != 0
        || config->validation_js_profile != 1
        || config->validation_js_outlier_us != 0
        || config->validation_game_audio_mute != 0
        || config->validation_script_split != 2
        || config->validation_execution_census != 0
        || config->validation_gc_pacing != 1
        || config->trace_ignore_request_body != 0
        || config->trace_volatile_uuids != 0
        || config->trace_replay_pump_us != 0
        || config->validation_cancel_after_ms != 0
        || config->validation_preview_scroll != 0
        || config->validation_media_play != 0
        || config->validation_media_stability_auto != 0
        || config->validation_media_stability_seconds != 120
        || config->validation_media_lifecycle_auto != 0
        || config->validation_media_seek_permille != 667
        || config->validation_media_au_dump != 0
        || config->validation_media_fixture_auto != 0
        || config->validation_raster_fixture_auto != 0
        || config->validation_power_test_auto != 0
        || config->validation_ge_present_probe != 0
        || config->validation_js_bench != 0
        || config->js_bench_dir[0] != '\0'
        || config->js_bench_only[0] != '\0'
        || config->validation_csc_order_probe != 0
        || config->validation_latch_probe != 0
        || config->validation_swdec_audio_scan != 0
        || config->validation_swdec_reference != 0
        || config->validation_playback_ab != 0
        || config->validation_swdec_present != 0
        || config->validation_media_range_probe != 0
        || config->validation_media_full_audio_window != 1
        || config->validation_update_auto != 0
        || config->validation_update_url[0] != '\0'
        || config->input_script[0] != '\0'
        || config->exit_to[0] != '\0';
}

void psp_boot_config_disable_automation(PspBootConfig *config)
{
    if (config == NULL) return;
    /* Any key reset below away from its reset value marks a boot.cfg an
       automated run left behind, whose url is not the user's. */
    bool was_automated = psp_boot_config_automated(config);
    if (was_automated)
        snprintf(config->url, sizeof(config->url), "%s",
                 TILEFINCH_HOMEPAGE_URL);
    snprintf(config->trace, sizeof(config->trace), "none");
    config->trace_keyed = 0;
    config->trace_capture[0] = '\0';
    config->ticks = 0;
    config->dump_frame = 0;
    config->exit_after_report = 0;
    config->interactive_validation_ticks = 0;
    config->validation_js_profile = 1;
    config->validation_js_outlier_us = 0;
    config->validation_game_audio_mute = 0;
    config->validation_game_audio_reference = 0;
    config->validation_script_split = 2;
    config->validation_execution_census = 0;
    config->validation_gc_pacing = 1;
    config->trace_ignore_request_body = 0;
    config->trace_volatile_uuids = 0;
    config->trace_replay_pump_us = 0;
    config->validation_cancel_after_ms = 0;
    config->validation_preview_scroll = 0;
    config->validation_media_play = 0;
    config->validation_media_stability_auto = 0;
    config->validation_media_stability_seconds = 120;
    config->validation_media_lifecycle_auto = 0;
    config->validation_media_seek_permille = 667;
    config->validation_media_au_dump = 0;
    config->validation_media_fixture_auto = 0;
    config->validation_raster_fixture_auto = 0;
    config->validation_power_test_auto = 0;
    config->validation_ge_present_probe = 0;
    config->validation_js_bench = 0;
    config->js_bench_dir[0] = '\0';
    config->js_bench_only[0] = '\0';
    config->validation_csc_order_probe = 0;
    config->validation_latch_probe = 0;
    config->validation_swdec_audio_scan = 0;
    config->validation_swdec_reference = 0;
    config->validation_playback_ab = 0;
    config->validation_swdec_present = 0;
    config->validation_media_range_probe = 0;
    config->validation_media_full_audio_window = 1;
    config->validation_update_auto = 0;
    config->validation_update_url[0] = '\0';
    config->module_cache_dir[0] = '\0';
    config->module_cache_write = 0;
    config->input_script[0] = '\0';
    config->exit_to[0] = '\0';
#if !defined(__PSP__) || defined(TILEFINCH_PSP_VALIDATION_LOG)
    boot_config_js_heap_detail = 0;
    boot_config_preconnect = 1;
    boot_config_keyboard_warmup = 1;
    boot_config_slice_parser_progress = 1;
    tilefinch_input_reference = false;
    tilefinch_frame_lite_reset();
#endif
}

typedef enum {
    BOOT_CONFIG_LOADED,
    /* The open said "not found" (ENOENT; the PSP firmware's 0x80010002,
       which libcglue maps to ENOENT). */
    BOOT_CONFIG_NOT_FOUND,
    /* Read whole, but a line was too long or a value invalid. */
    BOOT_CONFIG_REJECTED,
    /* Any other open failure, or a read or close error: the file may be
       there and in effect. */
    BOOT_CONFIG_UNREADABLE
} BootConfigLoad;

/* Opens PATH for reading; *absent is set when it failed as not found. */
static FILE *boot_config_open(const char *path, const char *mode,
                              bool *absent)
{
    /* libcglue sets errno only for 0x8001xxxx firmware errors, so a failure
       outside that range would otherwise leave an older ENOENT behind. */
    errno = 0;
    FILE *file = fopen(path, mode);
    *absent = file == NULL && errno == ENOENT;
    return file;
}

static bool boot_config_line_is(const char *line, size_t length,
                                const char *text)
{
    while (length != 0
           && (line[length - 1u] == '\n' || line[length - 1u] == '\r'))
        length--;
    return strlen(text) == length && memcmp(line, text, length) == 0;
}

static BootConfigLoad psp_boot_config_load_one(
    PspBootConfig *config, const char *path,
    PspBootConfigWarning warning, void *warning_context,
    bool *may_need_file_kb_migration)
{
    if (may_need_file_kb_migration != NULL) *may_need_file_kb_migration = false;
    if (config == NULL || path == NULL) return BOOT_CONFIG_UNREADABLE;
    bool absent = false;
    FILE *file = boot_config_open(path, "r", &absent);
    if (file == NULL)
        return absent ? BOOT_CONFIG_NOT_FOUND : BOOT_CONFIG_UNREADABLE;
    PspBootConfig loaded = *config;
    bool saw_migrated_mark = false;
    bool effective_file_kb_512 = false;
    long file_total_mb = PSP_DEFAULT_SCRIPT_TOTAL_MB;
#if !defined(__PSP__) || defined(TILEFINCH_PSP_VALIDATION_LOG)
    long loaded_js_heap_detail = boot_config_js_heap_detail;
    long loaded_preconnect = boot_config_preconnect;
    long loaded_keyboard_warmup = boot_config_keyboard_warmup;
    long loaded_slice_parser_progress = boot_config_slice_parser_progress;
    bool input_reference = tilefinch_input_reference;
    /* Frame-realm prototype switches (frame_lite_* keys, frame_lite.h):
       applied as they parse and restored if the file is not accepted. */
    TilefinchFrameLiteSwitches loaded_frame_lite = *tilefinch_frame_lite();
#endif
    char line[1600];
    size_t line_number = 0;
    bool complete = true;
    while (fgets(line, sizeof(line), file) != NULL) {
        line_number++;
        size_t raw_length = strlen(line);
        /* A line without its newline is the file's last line when the read
           stopped at the end of the file short of the buffer (hand-edited
           files often end so). One that filled the buffer was cut by it:
           reject the file rather than read part of a value. */
        if (raw_length == 0
            || (line[raw_length - 1u] != '\n'
                && line[raw_length - 1u] != '\r'
                && (raw_length >= sizeof(line) - 1u || !feof(file)))) {
            if (warning != NULL)
                warning(warning_context, path, line_number,
                        "(line too long)");
            complete = false;
            break;
        }
        if (line[0] == '#') {
            if (may_need_file_kb_migration != NULL
                && boot_config_line_is(line, raw_length,
                                       PSP_BOOT_CONFIG_FILE_KB_MIGRATED_MARK))
                saw_migrated_mark = true;
            continue;
        }
        char *equals = strchr(line, '=');
        if (equals == NULL) continue;
        *equals = '\0';
        char *value = equals + 1;
        value[strcspn(value, "\r\n")] = '\0';
        if (strcmp(line, "url") == 0) {
            snprintf(loaded.url, sizeof(loaded.url), "%s", value);
        } else if (strcmp(line, "trace") == 0) {
            snprintf(loaded.trace, sizeof(loaded.trace), "%s", value);
        } else if (strcmp(line, "trace_keyed") == 0) {
            loaded.trace_keyed = atol(value);
        } else if (strcmp(line, "trace_ignore_request_body") == 0) {
            loaded.trace_ignore_request_body = atol(value);
        } else if (strcmp(line, "trace_volatile_uuids") == 0) {
            loaded.trace_volatile_uuids = atol(value);
        } else if (strcmp(line, "trace_replay_pump_us") == 0) {
            loaded.trace_replay_pump_us = atol(value);
        } else if (strcmp(line, "module_cache_dir") == 0) {
            snprintf(loaded.module_cache_dir, sizeof(loaded.module_cache_dir),
                     "%s", value);
        } else if (strcmp(line, "module_cache_write") == 0) {
            loaded.module_cache_write = atol(value);
        } else if (strcmp(line, "trace_capture") == 0) {
            snprintf(loaded.trace_capture, sizeof(loaded.trace_capture),
                     "%s", value);
        } else if (strcmp(line, "input_script") == 0) {
            snprintf(loaded.input_script, sizeof(loaded.input_script),
                     "%s", value);
        } else if (strcmp(line, "exit_to") == 0) {
            snprintf(loaded.exit_to, sizeof(loaded.exit_to), "%s", value);
        } else if (strcmp(line, "profile") == 0) {
            snprintf(loaded.profile, sizeof(loaded.profile), "%s", value);
        } else if (strcmp(line, "ticks") == 0) {
            loaded.ticks = atol(value);
        } else if (strcmp(line, "tick_ms") == 0) {
            loaded.tick_ms = atol(value);
        } else if (strcmp(line, "limit_mb") == 0
                   || strcmp(line, "limit") == 0) {
            loaded.limit_mb = atol(value);
        } else if (strcmp(line, "heap_mb") == 0) {
            loaded.heap_mb = atol(value);
        } else if (strcmp(line, "app_heap_mb") == 0) {
            loaded.app_heap_mb = atol(value);
        } else if (strcmp(line, "total_mb") == 0) {
            loaded.total_mb = atol(value);
            file_total_mb = loaded.total_mb;
        } else if (strcmp(line, "file_kb") == 0) {
            loaded.file_kb = atol(value);
            effective_file_kb_512 = strcmp(value, "512") == 0;
        } else if (strcmp(line, "count") == 0) {
            loaded.count = atol(value);
        } else if (strcmp(line, "window_kb") == 0) {
            loaded.window_kb = atol(value);
        } else if (strcmp(line, "gc_growth_pct") == 0) {
            loaded.gc_growth_pct = atol(value);
        } else if (strcmp(line, "lazy_functions") == 0) {
            loaded.lazy_functions = atol(value);
        } else if (strcmp(line, "page_task_yield") == 0) {
            loaded.page_task_yield = atol(value);
        } else if (strcmp(line, "interface_snapshot") == 0) {
            loaded.interface_snapshot = atol(value);
        } else if (strcmp(line, "script_timeout_ms") == 0) {
            loaded.script_timeout_ms = atol(value);
        } else if (strcmp(line, "css_width") == 0) {
            loaded.css_width = atol(value);
        } else if (strcmp(line, "css_height") == 0) {
            loaded.css_height = atol(value);
        } else if (strcmp(line, "network_profile") == 0) {
            loaded.network_profile = atol(value);
        } else if (strcmp(line, "developer_update_url") == 0) {
            snprintf(loaded.developer_update_url,
                     sizeof(loaded.developer_update_url), "%s", value);
        } else if (strcmp(line, "developer_package_url") == 0) {
            snprintf(loaded.developer_package_url,
                     sizeof(loaded.developer_package_url), "%s", value);
        } else if (strcmp(line, "experimental_wide_video") == 0) {
            snprintf(loaded.experimental_wide_video,
                     sizeof(loaded.experimental_wide_video), "%s", value);
        } else if (strcmp(line, "dump_frame") == 0) {
            loaded.dump_frame = atol(value);
        } else if (strcmp(line, "exit_after_report") == 0) {
            loaded.exit_after_report = atol(value);
        } else if (strcmp(line, "interactive_validation_ticks") == 0) {
            loaded.interactive_validation_ticks = atol(value);
        } else if (strcmp(line, "validation_js_profile") == 0) {
            loaded.validation_js_profile = atol(value);
        } else if (strcmp(line, "validation_game_audio_mute") == 0) {
            loaded.validation_game_audio_mute = atol(value);
        } else if (strcmp(line, "validation_game_audio_reference") == 0) {
            /* Do not let atol turn a typo into a successful OFF selection. */
            const char *end = value + strlen(value);
            size_t tail = raw_length - (size_t) (end - line);
            /* Nothing after the value but its line end (none on a final
               line without a newline). */
            bool complete_value = tail == 0u || tail == 1u
                || (tail == 2u && end[1] == '\n');
            if (!complete_value || (strcmp(value, "0") != 0 && strcmp(value, "1") != 0)) {
                if (warning != NULL)
                    warning(warning_context, path, line_number, line);
                complete = false;
                break;
            }
            loaded.validation_game_audio_reference = value[0] == '1' ? 1 : 0;
        } else if (strcmp(line, "validation_js_outlier_us") == 0) {
            loaded.validation_js_outlier_us = atol(value);
        } else if (strcmp(line, "validation_script_split") == 0) {
            loaded.validation_script_split = atol(value);
        } else if (strcmp(line, "validation_gc_pacing") == 0) {
            loaded.validation_gc_pacing = atol(value);
        } else if (strcmp(line, "validation_execution_census") == 0) {
            loaded.validation_execution_census = atol(value);
        } else if (strcmp(line, "validation_cancel_after_ms") == 0) {
            loaded.validation_cancel_after_ms = atol(value);
        } else if (strcmp(line, "validation_preview_scroll") == 0) {
            loaded.validation_preview_scroll = atol(value);
        } else if (strcmp(line, "validation_media_play") == 0) {
            loaded.validation_media_play = atol(value);
        } else if (strcmp(line, "validation_media_stability_auto") == 0) {
            loaded.validation_media_stability_auto = atol(value);
        } else if (strcmp(line, "validation_media_stability_seconds") == 0) {
            loaded.validation_media_stability_seconds = atol(value);
        } else if (strcmp(line, "validation_media_lifecycle_auto") == 0) {
            loaded.validation_media_lifecycle_auto = atol(value);
        } else if (strcmp(line, "validation_media_seek_permille") == 0) {
            loaded.validation_media_seek_permille = atol(value);
        } else if (strcmp(line, "validation_media_au_dump") == 0) {
            loaded.validation_media_au_dump = atol(value);
        } else if (strcmp(line, "validation_media_refusal_reset") == 0) {
            loaded.validation_media_refusal_reset = atol(value);
        } else if (strcmp(line, "validation_media_reset_mode") == 0) {
            loaded.validation_media_reset_mode = atol(value);
        } else if (strcmp(line, "validation_media_fixture_auto") == 0) {
            loaded.validation_media_fixture_auto = atol(value);
        } else if (strcmp(line, "validation_raster_fixture_auto") == 0) {
            loaded.validation_raster_fixture_auto = atol(value);
        } else if (strcmp(line, "validation_ge_present_probe") == 0) {
            loaded.validation_ge_present_probe = atol(value);
        } else if (strcmp(line, "validation_js_bench") == 0) {
            loaded.validation_js_bench = atol(value);
        } else if (strcmp(line, "js_bench_dir") == 0) {
            snprintf(loaded.js_bench_dir, sizeof(loaded.js_bench_dir), "%s",
                     value);
        } else if (strcmp(line, "js_bench_only") == 0) {
            snprintf(loaded.js_bench_only, sizeof(loaded.js_bench_only), "%s",
                     value);
        } else if (strcmp(line, "validation_csc_order_probe") == 0) {
            loaded.validation_csc_order_probe = atol(value);
        } else if (strcmp(line, "validation_latch_probe") == 0) {
            loaded.validation_latch_probe = atol(value);
        } else if (strcmp(line, "validation_swdec_audio_scan") == 0) {
            loaded.validation_swdec_audio_scan = atol(value);
        } else if (strcmp(line, "validation_swdec_reference") == 0) {
            loaded.validation_swdec_reference = atol(value);
        } else if (strcmp(line, "validation_playback_ab") == 0) {
            loaded.validation_playback_ab = atol(value);
        } else if (strcmp(line, "validation_swdec_present") == 0) {
            loaded.validation_swdec_present = atol(value);
        } else if (strcmp(line, "validation_media_range_probe") == 0) {
            loaded.validation_media_range_probe = atol(value);
        } else if (strcmp(line, "validation_media_full_audio_window") == 0) {
            if ((value[0] != '0' && value[0] != '1') || value[1] != '\0') {
                if (warning != NULL)
                    warning(warning_context, path, line_number, line);
                complete = false;
                break;
            }
            loaded.validation_media_full_audio_window = value[0] - '0';
        } else if (strcmp(line, "validation_update_auto") == 0) {
            loaded.validation_update_auto = atol(value);
        } else if (strcmp(line, "validation_update_url") == 0) {
            snprintf(loaded.validation_update_url,
                     sizeof(loaded.validation_update_url), "%s", value);
        } else if (strcmp(line, "validation_power_test_auto") == 0) {
            loaded.validation_power_test_auto = atol(value);
#if !defined(__PSP__) || defined(TILEFINCH_PSP_VALIDATION_LOG)
        } else if (strcmp(line, "validation_js_heap_detail") == 0) {
            loaded_js_heap_detail = atol(value);
        } else if (strcmp(line, "validation_preconnect") == 0) {
            loaded_preconnect = atol(value);
        } else if (strcmp(line, "validation_keyboard_warmup") == 0) {
            loaded_keyboard_warmup = atol(value);
        } else if (strcmp(line, "validation_slice_parser_progress") == 0) {
            loaded_slice_parser_progress = atol(value);
        } else if (strcmp(line, "validation_input_reference") == 0) {
            if (strcmp(value, "0") && strcmp(value, "1")) {
                if (warning != NULL)
                    warning(warning_context, path, line_number, line);
                complete = false;
                break;
            }
            input_reference = *value == '1';
        } else if (strncmp(line, "frame_lite_", 11) == 0
                   && tilefinch_frame_lite_set(line + 11, value)) {
            /* applied; restored below unless the load is accepted */
#endif
        } else if (warning != NULL) {
            warning(warning_context, path, line_number, line);
        }
    }
    bool read_ok = !ferror(file);
#if !defined(__PSP__) || defined(TILEFINCH_PSP_VALIDATION_LOG)
    bool closed = fclose(file) == 0;
    if (!closed || !read_ok || !complete)
        tilefinch_frame_lite_restore(&loaded_frame_lite);
    if (!closed || !read_ok) return BOOT_CONFIG_UNREADABLE;
#else
    if (fclose(file) != 0 || !read_ok) return BOOT_CONFIG_UNREADABLE;
#endif
    if (!complete) return BOOT_CONFIG_REJECTED;
    *config = loaded;
#if !defined(__PSP__) || defined(TILEFINCH_PSP_VALIDATION_LOG)
    boot_config_js_heap_detail = loaded_js_heap_detail;
    boot_config_preconnect = loaded_preconnect;
    boot_config_keyboard_warmup = loaded_keyboard_warmup;
    boot_config_slice_parser_progress = loaded_slice_parser_progress;
    tilefinch_input_reference = input_reference;
#endif
    if (may_need_file_kb_migration != NULL) {
        *may_need_file_kb_migration = !saw_migrated_mark
            && effective_file_kb_512
            && file_total_mb * 1024L >= PSP_DEFAULT_SCRIPT_FILE_KB;
    }
    return BOOT_CONFIG_LOADED;
}

bool psp_boot_config_load(
    PspBootConfig *config, const char *path,
    PspBootConfigWarning warning, void *warning_context)
{
    if (config == NULL || path == NULL) return false;
    if (psp_boot_config_load_one(config, path, warning, warning_context, NULL)
        == BOOT_CONFIG_LOADED) return true;
    char backup[TILEFINCH_INSTALL_PATH_LIMIT + 8u];
    return tilefinch_platform_transaction_paths(path, NULL, backup, sizeof(backup))
        && psp_boot_config_load_one(
               config, backup, warning, warning_context, NULL)
               == BOOT_CONFIG_LOADED;
}

bool psp_boot_config_load_migrated(
    PspBootConfig *config, const char *path,
    PspBootConfigWarning warning, void *warning_context,
    PspBootConfigMigration *migration_out)
{
    if (migration_out != NULL)
        *migration_out = PSP_BOOT_CONFIG_MIGRATION_NOT_NEEDED;
    if (config == NULL || path == NULL) return false;
    bool may_need_migration = false;
    if (psp_boot_config_load_one(config, path, warning, warning_context,
                                 &may_need_migration)
        == BOOT_CONFIG_LOADED) {
        if (may_need_migration) {
            PspBootConfigMigration migration =
                psp_boot_config_migrate_file_kb(path);
            if (migration_out != NULL) *migration_out = migration;
            if (migration == PSP_BOOT_CONFIG_MIGRATION_DONE)
                config->file_kb = PSP_DEFAULT_SCRIPT_FILE_KB;
        }
        return true;
    }
    char backup[TILEFINCH_INSTALL_PATH_LIMIT + 8u];
    return tilefinch_platform_transaction_paths(path, NULL, backup, sizeof(backup))
        && psp_boot_config_load_one(
               config, backup, warning, warning_context, NULL)
               == BOOT_CONFIG_LOADED;
}

/* A boot file is small; one larger than this is not one an in-app edit
   rewrites. The two in-place edits (a settings save, the file_kb migration)
   share this buffer: both run on the browser thread, never at once. */
#define BOOT_CONFIG_EDIT_MAX_BYTES (16u * 1024u)
static char boot_config_edit_text[BOOT_CONFIG_EDIT_MAX_BYTES + 1u];

typedef enum {
    BOOT_CONFIG_TEXT_READ,
    BOOT_CONFIG_TEXT_ABSENT,
    /* Any other open failure, a read error, too large for the buffer, or
       not text. */
    BOOT_CONFIG_TEXT_UNUSABLE
} BootConfigText;

static BootConfigText boot_config_read_edit_text(const char *path,
                                                 size_t *length)
{
    *length = 0;
    bool absent = false;
    FILE *file = boot_config_open(path, "rb", &absent);
    if (file == NULL)
        return absent ? BOOT_CONFIG_TEXT_ABSENT : BOOT_CONFIG_TEXT_UNUSABLE;
    size_t read = fread(boot_config_edit_text, 1,
                        BOOT_CONFIG_EDIT_MAX_BYTES + 1u, file);
    bool read_ok = !ferror(file);
    (void) fclose(file);
    if (!read_ok || read > BOOT_CONFIG_EDIT_MAX_BYTES
        || memchr(boot_config_edit_text, '\0', read) != NULL)
        return BOOT_CONFIG_TEXT_UNUSABLE;
    boot_config_edit_text[read] = '\0';
    *length = read;
    return BOOT_CONFIG_TEXT_READ;
}

static const char *const boot_config_override_keys[] = {
    "url", "network_profile", "developer_update_url",
    "developer_package_url", "experimental_wide_video", "exit_to"
};
#define BOOT_CONFIG_OVERRIDE_KEY_COUNT \
    (sizeof(boot_config_override_keys) / sizeof(boot_config_override_keys[0]))
_Static_assert(PSP_BOOT_CONFIG_KEYS_OVERRIDES
                   == (1u << BOOT_CONFIG_OVERRIDE_KEY_COUNT) - 1u,
               "one PSP_BOOT_CONFIG_KEY_* bit per override key");

/* The loader's key is everything before the first '='. */
static bool boot_config_line_has_key(const char *line, size_t length,
                                     const char *key)
{
    size_t key_length = strlen(key);
    return line[0] != '#' && length > key_length
        && memcmp(line, key, key_length) == 0 && line[key_length] == '=';
}

static bool boot_config_write_key(FILE *file, const PspBootConfig *config,
                                  size_t key, const char *eol)
{
    const char *name = boot_config_override_keys[key];
    char number[24];
    const char *value;
    switch (key) {
    case 0: value = config->url; break;
    case 1:
        (void) snprintf(number, sizeof(number), "%ld",
                        config->network_profile);
        value = number;
        break;
    case 2: value = config->developer_update_url; break;
    case 3: value = config->developer_package_url; break;
    case 4: value = config->experimental_wide_video; break;
    default: value = config->exit_to; break;
    }
    for (const unsigned char *p = (const unsigned char *) value; *p != '\0'; p++) {
        if (*p < 0x20u || *p == 0x7fu) return false;
    }
    return fputs(name, file) >= 0 && fputc('=', file) != EOF
        && fputs(value, file) >= 0 && fputs(eol, file) >= 0;
}

bool psp_boot_config_write_overrides(
    const PspBootConfig *config, const char *path, unsigned keys)
{
    keys &= PSP_BOOT_CONFIG_KEYS_OVERRIDES;
    if (config == NULL || path == NULL || keys == 0u) return false;
    char temporary[TILEFINCH_INSTALL_PATH_LIMIT + 8u];
    char backup[TILEFINCH_INSTALL_PATH_LIMIT + 8u];
    if (!tilefinch_platform_transaction_paths(
            path, temporary, backup, sizeof(temporary))) return false;

    /* Start from what the loader reads (psp_boot_config_load): the file,
       else its backup. One that is not there, or that the loader rejects,
       was not in effect: the next is tried, and with neither the save
       starts a fresh file. One that cannot be read (any open failure but
       "not found", a read error) may be the file in effect, and a loadable
       one that cannot be read whole would lose its lines: both fail the
       save and nothing is written. */
    size_t length = 0;
    const char *const sources[] = {path, backup};
    for (size_t at = 0; at < sizeof(sources) / sizeof(sources[0]); at++) {
        PspBootConfig probe;
        psp_boot_config_defaults(&probe);
        BootConfigLoad loaded =
            psp_boot_config_load_one(&probe, sources[at], NULL, NULL, NULL);
        if (loaded == BOOT_CONFIG_UNREADABLE) return false;
        if (loaded != BOOT_CONFIG_LOADED) continue;
        if (boot_config_read_edit_text(sources[at], &length)
                != BOOT_CONFIG_TEXT_READ)
            return false;
        break;
    }
    const char *text = boot_config_edit_text;
    if (length == 0) boot_config_edit_text[0] = '\0';

    /* The loader takes the last line of a repeated key; that line changes. */
    size_t last[BOOT_CONFIG_OVERRIDE_KEY_COUNT];
    for (size_t key = 0; key < BOOT_CONFIG_OVERRIDE_KEY_COUNT; key++)
        last[key] = SIZE_MAX;
    const char *eol = "\n";
    bool eol_known = false;
    for (size_t at = 0; at < length;) {
        const char *line = text + at;
        const char *end = memchr(line, '\n', length - at);
        size_t line_length = end == NULL ? length - at
                                         : (size_t) (end - line) + 1u;
        if (!eol_known && end != NULL) {
            eol = line_length >= 2u && line[line_length - 2u] == '\r'
                ? "\r\n" : "\n";
            eol_known = true;
        }
        for (size_t key = 0; key < BOOT_CONFIG_OVERRIDE_KEY_COUNT; key++) {
            if ((keys & (1u << key)) != 0u
                && boot_config_line_has_key(line, line_length,
                                            boot_config_override_keys[key]))
                last[key] = at;
        }
        at += line_length;
    }

    FILE *file = fopen(temporary, "wb");
    bool ok = file != NULL;
    for (size_t at = 0; ok && at < length;) {
        const char *line = text + at;
        const char *end = memchr(line, '\n', length - at);
        size_t line_length = end == NULL ? length - at
                                         : (size_t) (end - line) + 1u;
        size_t replaced = BOOT_CONFIG_OVERRIDE_KEY_COUNT;
        for (size_t key = 0; key < BOOT_CONFIG_OVERRIDE_KEY_COUNT; key++) {
            if (last[key] == at) replaced = key;
        }
        if (replaced < BOOT_CONFIG_OVERRIDE_KEY_COUNT) {
            /* Keep the line's own ending; a final line without one gets
               the file's. */
            const char *line_eol = end == NULL ? eol
                : line_length >= 2u && line[line_length - 2u] == '\r'
                    ? "\r\n" : "\n";
            ok = boot_config_write_key(file, config, replaced, line_eol);
        } else {
            ok = fwrite(line, 1, line_length, file) == line_length;
            if (ok && end == NULL) ok = fputs(eol, file) >= 0;
        }
        at += line_length;
    }
    for (size_t key = 0; ok && key < BOOT_CONFIG_OVERRIDE_KEY_COUNT; key++) {
        if ((keys & (1u << key)) != 0u && last[key] == SIZE_MAX)
            ok = boot_config_write_key(file, config, key, eol);
    }
    return tilefinch_platform_finish_file(file, ok, temporary, path, backup);
}

unsigned psp_boot_config_drop_invalid_developer_urls(PspBootConfig *config)
{
    if (config == NULL) return 0u;
    unsigned dropped = 0u;
    if (config->developer_update_url[0] != '\0'
        && !tilefinch_update_url_is_valid(
               config->developer_update_url,
               sizeof(config->developer_update_url))) {
        config->developer_update_url[0] = '\0';
        dropped |= PSP_BOOT_CONFIG_DROPPED_DEVELOPER_UPDATE_URL;
    }
    if (config->developer_package_url[0] != '\0'
        && !tilefinch_update_url_is_valid(
               config->developer_package_url,
               sizeof(config->developer_package_url))) {
        config->developer_package_url[0] = '\0';
        dropped |= PSP_BOOT_CONFIG_DROPPED_DEVELOPER_PACKAGE_URL;
    }
    return dropped;
}

static bool exit_to_names_an_eboot(const char *path)
{
    /* A whole Memory Stick path, so the leaf-name rule input_script uses
       does not apply. What is required is only enough to be a handoff
       target the firmware could load: one of the devices a PSP can boot an
       EBOOT from, no parent-directory escape, and the EBOOT name itself.
       Anything past that is the firmware's judgement, not this parser's. */
    static const char *const devices[] = {"ms0:/", "ef0:/", "host0:/"};
    bool device_known = false;
    for (size_t i = 0; i < sizeof(devices) / sizeof(devices[0]); i++) {
        if (strncmp(path, devices[i], strlen(devices[i])) == 0) {
            device_known = true;
            break;
        }
    }
    if (!device_known || strstr(path, "..") != NULL) return false;
    size_t length = strlen(path);
    static const char suffix[] = "/EBOOT.PBP";
    size_t suffix_length = sizeof(suffix) - 1u;
    return length > suffix_length
        && strcmp(path + length - suffix_length, suffix) == 0;
}

bool psp_boot_config_drop_unusable_exit_to(PspBootConfig *config)
{
    if (config == NULL || config->exit_to[0] == '\0') return false;
    if (exit_to_names_an_eboot(config->exit_to)) return false;
    config->exit_to[0] = '\0';
    return true;
}

bool psp_boot_config_validate(
    const PspBootConfig *config, const char **invalid_field)
{
    if (invalid_field != NULL) *invalid_field = "unknown";
#define REQUIRE_CONFIG(condition, field) \
    do { \
        if (!(condition)) { \
            if (invalid_field != NULL) *invalid_field = field; \
            return false; \
        } \
    } while (0)
    REQUIRE_CONFIG(config != NULL, "config");
    bool url_clean = strncmp(config->url, "https://", 8) == 0
        || strncmp(config->url, "http://", 7) == 0;
    for (const unsigned char *p = (const unsigned char *) config->url;
         url_clean && *p != '\0'; p++) {
        if (*p < 0x20u || *p == 0x7fu) url_clean = false;
    }
    REQUIRE_CONFIG(url_clean, "url");
    REQUIRE_CONFIG(config->ticks >= 0 && config->ticks <= 600000, "ticks");
    REQUIRE_CONFIG(
        config->tick_ms >= 1 && config->tick_ms <= 1000, "tick_ms");
    REQUIRE_CONFIG(
        config->limit_mb >= 12 && config->limit_mb <= 52, "limit_mb");
    REQUIRE_CONFIG(
        config->heap_mb >= 2 && config->heap_mb <= 32, "heap_mb");
    REQUIRE_CONFIG(
        config->app_heap_mb >= 2 && config->app_heap_mb <= 16
            && config->app_heap_mb < config->limit_mb,
        "app_heap_mb");
    REQUIRE_CONFIG(
        config->total_mb >= 1 && config->total_mb <= 16,
        "total_mb");
    REQUIRE_CONFIG(
        config->file_kb >= 64 && config->file_kb <= 4096
            && config->file_kb <= config->total_mb * 1024,
        "file_kb");
    REQUIRE_CONFIG(config->count >= 1
                   && config->count <= (long) BROWSER_PSP_APP_SCRIPT_COUNT,
                   "count");
    REQUIRE_CONFIG(
        config->window_kb >= 0 && config->window_kb <= 16384, "window_kb");
    REQUIRE_CONFIG(
        config->gc_growth_pct >= 100 && config->gc_growth_pct <= 400,
        "gc_growth_pct");
    REQUIRE_CONFIG(
        config->lazy_functions >= -1 && config->lazy_functions <= 65536,
        "lazy_functions");
    REQUIRE_CONFIG(
        config->page_task_yield >= -1 && config->page_task_yield <= 1,
        "page_task_yield");
    REQUIRE_CONFIG(
        config->interface_snapshot >= -1 && config->interface_snapshot <= 1,
        "interface_snapshot");
    REQUIRE_CONFIG(
        config->module_cache_write == 0 || config->module_cache_write == 1,
        "module_cache_write");
    REQUIRE_CONFIG(
        config->script_timeout_ms >= 1000
            && config->script_timeout_ms <= 600000,
        "script_timeout_ms");
    REQUIRE_CONFIG(
        config->css_width >= 240 && config->css_width <= 960, "css_width");
    REQUIRE_CONFIG(
        config->css_height >= 136 && config->css_height <= 544, "css_height");
    REQUIRE_CONFIG(
        config->network_profile >= 1 && config->network_profile <= 100,
        "network_profile");
    REQUIRE_CONFIG(
        config->developer_update_url[0] == '\0'
            || tilefinch_update_url_is_valid(
                   config->developer_update_url,
                   sizeof(config->developer_update_url)),
        "developer_update_url");
    REQUIRE_CONFIG(
        config->developer_package_url[0] == '\0'
            || tilefinch_update_url_is_valid(
                   config->developer_package_url,
                   sizeof(config->developer_package_url)),
        "developer_package_url");
    /* A typo here must halt at the config gate rather than quietly reading as
       "off": the whole point of the knob is that a developer knows which
       decoder program the next boot will attempt. */
    REQUIRE_CONFIG(
        psp_media_wide_program_name_valid(config->experimental_wide_video),
        "experimental_wide_video");
    REQUIRE_CONFIG(
        strcmp(config->profile, "lab") == 0
            || strcmp(config->profile, "realistic") == 0
            || strcmp(config->profile, "strict") == 0,
        "profile");
    REQUIRE_CONFIG(
        config->dump_frame >= 0 && config->dump_frame <= 2, "dump_frame");
    REQUIRE_CONFIG(
        config->exit_after_report == 0 || config->exit_after_report == 1,
        "exit_after_report");
    REQUIRE_CONFIG(
        config->interactive_validation_ticks >= 0
            && config->interactive_validation_ticks <= 36000,
        "interactive_validation_ticks");
    REQUIRE_CONFIG(
        config->validation_cancel_after_ms >= 0
            && config->validation_cancel_after_ms <= 30000,
        "validation_cancel_after_ms");
    REQUIRE_CONFIG(
        config->validation_preview_scroll >= 0
            && config->validation_preview_scroll <= 2,
        "validation_preview_scroll");
    REQUIRE_CONFIG(
        config->trace_keyed == 0 || config->trace_keyed == 1,
        "trace_keyed");
    REQUIRE_CONFIG(
        config->trace_ignore_request_body == 0
            || config->trace_ignore_request_body == 1,
        "trace_ignore_request_body");
    REQUIRE_CONFIG(
        config->trace_volatile_uuids == 0
            || config->trace_volatile_uuids == 1,
        "trace_volatile_uuids");
    REQUIRE_CONFIG(
        config->trace_replay_pump_us >= 0
            && config->trace_replay_pump_us <= 1000000,
        "trace_replay_pump_us");
    /* A plain directory name beside the EBOOT, and never while replaying. */
    bool capture_name_valid = true;
    for (const char *at = config->trace_capture; *at != '\0'; at++) {
        if (!isalnum((unsigned char) *at) && *at != '-' && *at != '_')
            capture_name_valid = false;
    }
    REQUIRE_CONFIG(
        capture_name_valid && (config->trace_capture[0] == '\0'
                               || strcmp(config->trace, "none") == 0),
        "trace_capture");
    REQUIRE_CONFIG(
        config->validation_media_play == 0
            || config->validation_media_play == 1,
        "validation_media_play");
    REQUIRE_CONFIG(
        config->validation_media_stability_auto == 0
            || config->validation_media_stability_auto == 1,
        "validation_media_stability_auto");
    REQUIRE_CONFIG(
        config->validation_media_stability_seconds >= 10
            && config->validation_media_stability_seconds <= 900,
        "validation_media_stability_seconds");
    REQUIRE_CONFIG(
        config->validation_media_lifecycle_auto == 0
            || config->validation_media_lifecycle_auto == 1,
        "validation_media_lifecycle_auto");
    /* Zero explicitly disables scripted seeks so the stability harness can
       measure ordinary uninterrupted playback. Nonzero targets must land
       inside the stream and leave something after them to play. */
    REQUIRE_CONFIG(
        config->validation_media_seek_permille >= 0
            && config->validation_media_seek_permille < 1000,
        "validation_media_seek_permille");
    REQUIRE_CONFIG(
        config->validation_media_au_dump == 0
            || config->validation_media_au_dump == 1,
        "validation_media_au_dump");
    REQUIRE_CONFIG(
        config->validation_media_refusal_reset == 0
            || config->validation_media_refusal_reset == 1,
        "validation_media_refusal_reset");
    /* A typo must halt at the config gate rather than read as "in place": the
       whole point of setting it is that the run knows which reposition shape
       it is measuring. */
    REQUIRE_CONFIG(
        config->validation_media_reset_mode >= PSP_MEDIA_RESET_MODE_IN_PLACE
            && config->validation_media_reset_mode
                   <= PSP_MEDIA_RESET_MODE_NO_TOUCH,
        "validation_media_reset_mode");
    REQUIRE_CONFIG(
        config->validation_media_fixture_auto == 0
            || config->validation_media_fixture_auto == 1,
        "validation_media_fixture_auto");
    REQUIRE_CONFIG(
        config->validation_raster_fixture_auto == 0
            || config->validation_raster_fixture_auto == 1,
        "validation_raster_fixture_auto");
    REQUIRE_CONFIG(
        config->validation_power_test_auto == 0
            || config->validation_power_test_auto == 1,
        "validation_power_test_auto");
    REQUIRE_CONFIG(
        config->validation_js_profile == 0
            || config->validation_js_profile == 1,
        "validation_js_profile");
    REQUIRE_CONFIG(config->validation_game_audio_mute == 0
               || config->validation_game_audio_mute == 1,
               "validation_game_audio_mute");
    REQUIRE_CONFIG(config->validation_game_audio_reference == 0
               || config->validation_game_audio_reference == 1,
               "validation_game_audio_reference");
    REQUIRE_CONFIG(
        config->validation_js_outlier_us >= 0
            && config->validation_js_outlier_us <= 10000000,
        "validation_js_outlier_us");
    REQUIRE_CONFIG(
        config->validation_script_split >= 0
            && config->validation_script_split <= 2,
        "validation_script_split");
    REQUIRE_CONFIG(
        config->validation_gc_pacing == 0 || config->validation_gc_pacing == 1,
        "validation_gc_pacing");
    REQUIRE_CONFIG(config->validation_execution_census >= 0
               && config->validation_execution_census <= 2,
               "validation_execution_census");
    REQUIRE_CONFIG(
        config->validation_ge_present_probe == 0
            || config->validation_ge_present_probe == 1,
        "validation_ge_present_probe");
    REQUIRE_CONFIG(
        config->validation_js_bench >= 0 && config->validation_js_bench <= 64,
        "validation_js_bench");
    REQUIRE_CONFIG(
        config->validation_csc_order_probe == 0
            || config->validation_csc_order_probe == 1,
        "validation_csc_order_probe");
    REQUIRE_CONFIG(
        config->validation_latch_probe == 0
            || config->validation_latch_probe == 1,
        "validation_latch_probe");
    REQUIRE_CONFIG(
        config->validation_swdec_audio_scan == 0
            || config->validation_swdec_audio_scan == 1,
        "validation_swdec_audio_scan");
    REQUIRE_CONFIG(
        config->validation_swdec_reference >= 0
            && config->validation_swdec_reference <= 2047,
        "validation_swdec_reference");
    REQUIRE_CONFIG(
        config->validation_playback_ab >= 0
            && config->validation_playback_ab <= 31,
        "validation_playback_ab");
    REQUIRE_CONFIG(
        config->validation_swdec_present >= 0
            && config->validation_swdec_present <= 3,
        "validation_swdec_present");
    REQUIRE_CONFIG(
        config->validation_media_range_probe == 0
            || config->validation_media_range_probe == 1,
        "validation_media_range_probe");
    REQUIRE_CONFIG(
        config->validation_media_full_audio_window == 0
            || config->validation_media_full_audio_window == 1,
        "validation_media_full_audio_window");
    REQUIRE_CONFIG(
        config->validation_update_auto == 0
            || config->validation_update_auto == 1,
        "validation_update_auto");
    REQUIRE_CONFIG(
        config->validation_update_url[0] == '\0'
            || tilefinch_update_url_is_valid(
                   config->validation_update_url,
                   sizeof(config->validation_update_url)),
        "validation_update_url");
    REQUIRE_CONFIG(
        config->validation_update_auto == 0
            || config->validation_update_url[0] != '\0',
        "validation_update_url");
    /* A leaf name beside the EBOOT. Rejecting separators keeps a boot file
       from naming an arbitrary path on the Memory Stick. */
    REQUIRE_CONFIG(
        tilefinch_security_gate_safe_path(
            config->input_script, TILEFINCH_SAFE_PATH_LEAF),
        "input_script");
    REQUIRE_CONFIG(
        tilefinch_security_gate_safe_path(
            config->module_cache_dir, TILEFINCH_SAFE_PATH_CONFIG),
        "module_cache_dir");
    REQUIRE_CONFIG(
        tilefinch_security_gate_safe_path(
            config->js_bench_dir, TILEFINCH_SAFE_PATH_CONFIG),
        "js_bench_dir");
    REQUIRE_CONFIG(
        tilefinch_security_gate_safe_path(
            config->trace, TILEFINCH_SAFE_PATH_CONFIG),
        "trace");
#undef REQUIRE_CONFIG
    return true;
}

bool psp_boot_config_automation_requires_engine_first(
    const PspBootConfig *config)
{
    if (config == NULL) return true;
    /* These probes act on an initial document or its load. Frame capture is
       deliberately absent: it observes whichever native surface shipping
       boot selected and must not change that selection. The media-play flag
       is included explicitly even though today's runner also supplies an
       external URL; the policy must remain correct without that coupling.
       validation_preview_scroll=2 follows only loads under an input script,
       which arms after the boot navigation, so it leaves boot alone. */
    return config->validation_cancel_after_ms != 0
        || config->validation_preview_scroll == 1
        || config->validation_media_play != 0
        || config->validation_media_stability_auto != 0
        || config->validation_media_fixture_auto != 0
        || config->validation_raster_fixture_auto != 0
        || config->ticks > 0;
}

long psp_boot_config_default_file_kb(void)
{
    return PSP_DEFAULT_SCRIPT_FILE_KB;
}

PspBootConfigMigration psp_boot_config_migrate_file_kb(const char *path)
{
    if (path == NULL) return PSP_BOOT_CONFIG_MIGRATION_NOT_NEEDED;
    char sibling[TILEFINCH_INSTALL_PATH_LIMIT + 32u];
    int written = snprintf(sibling, sizeof(sibling),
                           "%s.tilefinch-game-stage", path);
    if (written <= 0 || (size_t) written >= sizeof(sibling))
        return PSP_BOOT_CONFIG_MIGRATION_FAILED;
    FILE *file = fopen(path, "rb");
    if (file == NULL) return PSP_BOOT_CONFIG_MIGRATION_NOT_NEEDED;
    char *text = boot_config_edit_text;
    size_t length = fread(text, 1, BOOT_CONFIG_EDIT_MAX_BYTES + 1u, file);
    bool read_ok = !ferror(file);
    (void) fclose(file);
    if (!read_ok) return PSP_BOOT_CONFIG_MIGRATION_FAILED;
    if (length > BOOT_CONFIG_EDIT_MAX_BYTES
        || memchr(text, '\0', length) != NULL)
        return PSP_BOOT_CONFIG_MIGRATION_NOT_NEEDED;
    text[length] = '\0';
    /* The loader takes the last file_kb line; total_mb likewise. */
    const char *effective = NULL;
    size_t effective_length = 0;
    long total_mb = PSP_DEFAULT_SCRIPT_TOTAL_MB;
    for (const char *line = text; *line != '\0';) {
        const char *end = strchr(line, '\n');
        size_t line_length = end == NULL ? strlen(line)
                                         : (size_t) (end - line) + 1u;
        if (boot_config_line_is(line, line_length,
                                PSP_BOOT_CONFIG_FILE_KB_MIGRATED_MARK))
            return PSP_BOOT_CONFIG_MIGRATION_ALREADY;
        if (line_length >= 8u && memcmp(line, "file_kb=", 8u) == 0) {
            effective = line;
            effective_length = line_length;
        } else if (line_length >= 9u && memcmp(line, "total_mb=", 9u) == 0) {
            total_mb = atol(line + 9u);
        }
        line += line_length;
    }
    if (effective == NULL
        || !boot_config_line_is(effective, effective_length, "file_kb=512")
        || total_mb * 1024L < PSP_DEFAULT_SCRIPT_FILE_KB)
        return PSP_BOOT_CONFIG_MIGRATION_NOT_NEEDED;
    FILE *marker = fopen(sibling, "rb");
    if (marker != NULL) {
        (void) fclose(marker);
        return PSP_BOOT_CONFIG_MIGRATION_NOT_NEEDED;
    }

    char temporary[TILEFINCH_INSTALL_PATH_LIMIT + 8u];
    char backup[TILEFINCH_INSTALL_PATH_LIMIT + 8u];
    if (!tilefinch_platform_transaction_paths(
            path, temporary, backup, sizeof(temporary)))
        return PSP_BOOT_CONFIG_MIGRATION_FAILED;
    FILE *out = fopen(temporary, "wb");
    if (out == NULL) return PSP_BOOT_CONFIG_MIGRATION_FAILED;
    size_t before = (size_t) (effective - text);
    const char *after = effective + effective_length;
    bool crlf = effective_length >= 2u
        && effective[effective_length - 2u] == '\r';
    const char *eol = crlf ? "\r\n" : "\n";
    bool ok = fwrite(text, 1, before, out) == before
        && tilefinch_platform_file_printf(
               out, "file_kb=%ld%s", PSP_DEFAULT_SCRIPT_FILE_KB, eol) > 0
        && fwrite(after, 1, strlen(after), out) == strlen(after)
        && (length == 0 || text[length - 1u] == '\n'
            || fputs(eol, out) >= 0)
        && tilefinch_platform_file_printf(
               out,
               "# Memory-based script admission replaced the old "
               "file_kb=512 default.%s%s%s",
               eol, PSP_BOOT_CONFIG_FILE_KB_MIGRATED_MARK, eol) > 0;
    return tilefinch_platform_finish_file(out, ok, temporary, path, backup)
        ? PSP_BOOT_CONFIG_MIGRATION_DONE : PSP_BOOT_CONFIG_MIGRATION_FAILED;
}

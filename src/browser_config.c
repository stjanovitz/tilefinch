#include "tilefinch/browser_engine.h"

#include <stdio.h>
#include <string.h>

#define KIB (1024u)
#define MIB (1024u * 1024u)
#define BROWSER_PAINT_AHEAD_TILE_CAPACITY 24u

static bool copy_path(char output[BROWSER_ENGINE_PATH_LIMIT],
                      const char *path)
{
    if (path == NULL) path = "";
    size_t length = strlen(path);
    if (length >= BROWSER_ENGINE_PATH_LIMIT) return false;
    memcpy(output, path, length + 1);
    return true;
}

static bool fixed_string_terminated(const char *value, size_t capacity)
{
    return value != NULL && memchr(value, '\0', capacity) != NULL;
}

void browser_device_profile_psp3000(BrowserDeviceProfile *profile)
{
    if (profile == NULL) return;
    *profile = (BrowserDeviceProfile) {
        .name = "psp-3000-333mhz",
        .target_clock_mhz = 333,
        .framebuffer_width = 480,
        .framebuffer_height = 272,
        .navigation_viewport_width = 480,
        .recommended_memory_limit = BROWSER_PSP_RECOMMENDED_CONTENT_LIMIT,
        .minimum_non_page_reserve =
            BROWSER_PSP_MINIMUM_NON_PAGE_RESERVE,
        /* One screen (up to sixteen 128 px tiles at 480x272) plus two rows
           of paint-ahead. Only the first eight are reserved; the rest are
           admitted with budget headroom and reclaimed first. */
        .maximum_tile_capacity = BROWSER_PAINT_AHEAD_TILE_CAPACITY
    };
}

void browser_config_init(BrowserConfig *config,
                         const BrowserDeviceProfile *profile)
{
    if (config == NULL) return;
    BrowserDeviceProfile selected;
    if (profile == NULL) browser_device_profile_psp3000(&selected);
    else selected = *profile;
    *config = (BrowserConfig) {
        .device = selected,
        .non_page_memory_reserve = selected.minimum_non_page_reserve,
        .memory_limit = selected.recommended_memory_limit,
        .history_capacity = 16,
        .session_cache_limit = 1u * MIB,
        .module_bytecode_cache_limit = BROWSER_MODULE_BYTECODE_CACHE_BYTES,
        .classic_bytecode_cache_limit = BROWSER_CLASSIC_BYTECODE_CACHE_BYTES,
        .maximum_document_bytes = 8u * MIB,
        .navigation_timeout_ms = 20000,
        .navigation_replacement_mode =
            NAVIGATION_REPLACEMENT_TRANSACTIONAL,
        .declared_css_width = 0,
        .declared_css_height = 0,
        .progressive_first_paint = true,
        .relayout_preview_threshold_us = UINT64_C(150000),
        .tile_capacity = selected.maximum_tile_capacity
                             < BROWSER_PAINT_AHEAD_TILE_CAPACITY
                         ? selected.maximum_tile_capacity
                         : BROWSER_PAINT_AHEAD_TILE_CAPACITY,
        .idle_work_budget_us = 500,
        .idle_work_maximum_units = 8,
        .canvas_2d = canvas_2d_default_limits(),
        .javascript = {
            .enabled = false,
            .document_scripts_enabled = false,
            .game_audio_internal_slots = true,
            .heap_limit = 4u * MIB,
            .runtime_timeout_ms = 10000,
            .maximum_scripts = 48,
            .maximum_total_bytes = 4u * MIB,
            /* The realistic PSP execution policy admits one bounded Game
               Profile script up to 512 KiB. Keep the ordinary aggregate
               quota unchanged; strict mode narrows this unit to 256 KiB. */
            .maximum_file_bytes = 512u * KIB,
            .network_timeout_ms = 10000
        },
        /* About 22 us per layout work unit on the PSP-3000: a page above
           200,000 units would spend more than four seconds reflowing for an
           optional font or image batch. */
        .startup_resource_deferral_us = 3000000u,
        .resources = {
            .maximum_publication_work_units = 200000u,
            .enabled = false,
            .web_fonts_enabled = true,
            .web_font_mode = WEB_FONTS_SMART,
            .maximum_stylesheets = 16,
            .maximum_stylesheet_bytes = 2u * MIB,
            .maximum_stylesheet_file_bytes = 512u * KIB,
            .maximum_font_attempts = 24,
            .maximum_font_bytes = 256u * KIB,
            /* A useful variable subset may exceed 96 KiB. Repartition the
               unchanged 256 KiB total; this does not enlarge page storage. */
            .maximum_font_file_bytes = 128u * KIB,
            .maximum_font_face_backend_bytes = 256u * KIB,
            .maximum_images = 24,
            .maximum_image_bytes = 4u * MIB,
            .maximum_image_file_bytes = 1u * MIB,
            .maximum_decoded_image_bytes = 4u * MIB,
            .timeout_ms = 10000
        },
        .fonts = {
            .maximum_publication_work_units = 200000u,
            .enabled = false,
            .maximum_total_bytes = 1536u * KIB
        }
    };
    (void) script_execution_policy_for_profile(
        SCRIPT_EXECUTION_PROFILE_PSP_REALISTIC,
        &config->javascript.execution_policy);
}

bool browser_config_init_psp(BrowserConfig *config, BrowserPspMemoryProfile profile)
{
    if (!config || (profile != BROWSER_PSP_MEMORY_STRICT
                    && profile != BROWSER_PSP_MEMORY_REALISTIC)) return false;
    browser_config_init(config, NULL);
    return browser_config_apply_psp_memory_profile(config, profile);
}

/* Admission ceilings for larger non-device views. Do not reserve the
   amounts up front, or scale timeouts, concurrency or parser work limits. */
static bool scale_view_resources(BrowserConfig *config, bool desktop);

static bool init_view(BrowserConfig *config, const BrowserDeviceProfile *device,
                      bool javascript)
{
    if (!config || device->recommended_memory_limit < TILEFINCH_MIN_MIB * MIB
        || device->recommended_memory_limit > TILEFINCH_MAX_MIB * MIB) return false;
    browser_config_init(config, device);
    config->tile_capacity = device->maximum_tile_capacity;
    config->javascript.enabled = javascript;
    config->javascript.document_scripts_enabled = javascript;
    config->resources.enabled = true;
    config->maximum_document_bytes = BROWSER_VIEW_DOCUMENT_BYTES;
    config->navigation_timeout_ms = 10000;
    return true;
}

bool browser_config_init_view(BrowserConfig *config, int width, int height,
                              size_t memory_bytes, bool javascript, bool desktop)
{
    if (width <= 0 || width > TILEFINCH_MAX_WIDTH || height <= 0 || height > TILEFINCH_MAX_HEIGHT) return false;
    /* At the worst vertical scroll offset a partial row is visible at
       both edges. Keep one additional full row for paint-ahead. */
    size_t columns = ((size_t) width + TILEFINCH_TILE_SIZE - 1u) / TILEFINCH_TILE_SIZE;
    size_t rows = ((size_t) height + 2u * TILEFINCH_TILE_SIZE - 2u) / TILEFINCH_TILE_SIZE;
    const BrowserDeviceProfile device = {
        .name = "Tilefinch view",
        .framebuffer_width = width,
        .framebuffer_height = height, .navigation_viewport_width = width,
        .recommended_memory_limit = memory_bytes,
        /* Keep the measured default desktop paint-ahead allowance. */
        .maximum_tile_capacity = desktop && width == TILEFINCH_DEFAULT_WIDTH
            && height == TILEFINCH_DEFAULT_HEIGHT ? 40u : columns * (rows + 1u)
    };
    return init_view(config, &device, javascript)
        && scale_view_resources(config, desktop);
}

bool browser_config_init_embedded(BrowserConfig *config, int width, int height,
                                  size_t memory_bytes, bool javascript)
{
    return browser_config_init_view(config, width, height, memory_bytes, javascript, false);
}

bool browser_config_init_desktop(BrowserConfig *config, size_t memory_bytes)
{
    return browser_config_init_view(config, TILEFINCH_DEFAULT_WIDTH,
                                    TILEFINCH_DEFAULT_HEIGHT, memory_bytes, true, true);
}

static bool scale_view_resources(BrowserConfig *config, bool desktop)
{
    size_t memory_bytes = config->memory_limit;
    if (!desktop && memory_bytes <= TILEFINCH_DEFAULT_MIB * MIB) return true;
    config->canvas_2d = (Canvas2DLimits) {
        TILEFINCH_DEFAULT_WIDTH, TILEFINCH_DEFAULT_HEIGHT,
        TILEFINCH_DEFAULT_WIDTH * TILEFINCH_DEFAULT_HEIGHT * 4u, 4u * MIB
    };
    config->fonts.maximum_total_bytes = 3u * MIB;
    if (memory_bytes >= TILEFINCH_DEFAULT_MIB * MIB) {
        config->javascript.maximum_file_bytes = BROWSER_PSP_APP_SCRIPT_FILE_KB * KIB;
        config->resources.maximum_font_file_bytes = config->resources.maximum_font_bytes;
    }
    if (memory_bytes <= TILEFINCH_DEFAULT_MIB * MIB) return true;
    /* A rotated layer can need the viewport diagonal on either axis.
       Admit two such surfaces only on larger budgets. */
    if (memory_bytes >= 128u * MIB)
        config->canvas_2d = (Canvas2DLimits) {1024, 1024, 4u * MIB, 8u * MIB};
    config->javascript.heap_limit = 8u * MIB;
    /* Double the aggregate allowances at 128 and 256 MiB. Single
       resources and fixed-size tracking tables reach their caps earlier. */
    size_t factor = memory_bytes >= 256u * MIB ? 4u :
                    memory_bytes >= 128u * MIB ? 2u : 1u;
    if (!browser_config_apply_script_limits(config,
            desktop ? SCRIPT_EXECUTION_PROFILE_LAB : SCRIPT_EXECUTION_PROFILE_PSP_REALISTIC,
            factor > 1 ? 256u : 128u, 16u * factor * MIB, 4u * MIB)) return false;
    if (memory_bytes >= 64u * MIB) {
        /* The desktop execution policy otherwise stops at 8192 live DOM
           handles. Keep the small initial table and allow budgeted growth. */
        config->javascript.execution_policy.dom_handle_slot_capacity =
            SCRIPT_DOM_HANDLE_SLOT_CAPACITY_MAX;
        size_t unit = factor > 1 ? 2u : 1u;
        config->maximum_document_bytes = 4u * unit * MIB;
        config->resources.maximum_stylesheets = STYLESHEET_DOCUMENT_RESOURCE_LIMIT;
        config->resources.maximum_stylesheet_bytes = 4u * unit * MIB;
        config->resources.maximum_stylesheet_file_bytes = unit * MIB;
        config->resources.maximum_font_attempts = 16u * unit;
        config->resources.maximum_font_bytes = 512u * factor * KIB;
        config->resources.maximum_font_file_bytes = 512u * unit * KIB;
        config->resources.maximum_font_face_backend_bytes = 512u * unit * KIB;
        config->fonts.maximum_total_bytes = 3u * unit * MIB;
        config->session_cache_limit *= factor;
        config->module_bytecode_cache_limit *= factor;
        config->classic_bytecode_cache_limit *= factor;
    }
    /* Scale live images, not simultaneous transfers or single downloads.
       A full table of 256px RGBA tiles needs 48 MiB. These are ceilings,
       not allocations; all tables still share the same view Budget. */
    size_t count = memory_bytes / MIB * 3u / 4u;
    if (count > IMAGE_TRACKED_NODE_LIMIT) count = IMAGE_TRACKED_NODE_LIMIT;
    config->resources.maximum_images = count;
    size_t pixels = memory_bytes / 8u;
    if (pixels > SCRIPT_DETACHED_IMAGE_BYTES_MAX)
        pixels = SCRIPT_DETACHED_IMAGE_BYTES_MAX;
    config->resources.maximum_decoded_image_bytes = pixels;
    config->resources.maximum_image_bytes = pixels / 2u > 4u * MIB
        ? pixels / 2u : 4u * MIB;
    config->maximum_detached_image_bytes = pixels > 12u * MIB ? pixels : 12u * MIB;
    return true;
}

bool browser_config_apply_psp_memory_profile(
    BrowserConfig *config, BrowserPspMemoryProfile profile)
{
    if (config == NULL) return false;
    if (profile == BROWSER_PSP_MEMORY_REALISTIC)
        return browser_config_apply_psp_app_defaults(config);
    if (profile != BROWSER_PSP_MEMORY_STRICT) return false;
    config->memory_limit = BROWSER_PSP_STRICT_CONTENT_LIMIT;
    config->non_page_memory_reserve =
        BROWSER_PSP_MINIMUM_NON_PAGE_RESERVE;
    config->history_capacity = 8;
    config->session_cache_limit = 512u * KIB;
    config->module_bytecode_cache_limit =
        BROWSER_MODULE_BYTECODE_CACHE_STRICT_BYTES;
    config->classic_bytecode_cache_limit =
        BROWSER_CLASSIC_BYTECODE_CACHE_STRICT_BYTES;
    config->tile_capacity = config->device.maximum_tile_capacity
            < BROWSER_PAINT_AHEAD_TILE_CAPACITY
        ? config->device.maximum_tile_capacity
        : BROWSER_PAINT_AHEAD_TILE_CAPACITY;
    config->javascript.heap_limit = 4u * MIB;
    config->javascript.installed_app_heap_limit =
        BROWSER_PSP_STRICT_INSTALLED_APP_HEAP;
    if (config->javascript.maximum_total_bytes > 1u * MIB)
        config->javascript.maximum_total_bytes = 1u * MIB;
    if (config->javascript.maximum_file_bytes > 256u * KIB)
        config->javascript.maximum_file_bytes = 256u * KIB;
    if (config->resources.maximum_font_file_bytes > 128u * KIB)
        config->resources.maximum_font_file_bytes = 128u * KIB;
    return script_execution_policy_for_profile(
        SCRIPT_EXECUTION_PROFILE_PSP_STRICT,
        &config->javascript.execution_policy);
}

bool browser_config_apply_psp_app_defaults(BrowserConfig *config)
{
    if (config == NULL) return false;
    config->memory_limit = (size_t) BROWSER_PSP_APP_MEMORY_LIMIT_MB * MIB;
    config->history_capacity = BROWSER_PSP_APP_HISTORY_CAPACITY;
    config->session_cache_limit = BROWSER_PSP_APP_SESSION_CACHE_BYTES;
    config->maximum_document_bytes = BROWSER_PSP_APP_DOCUMENT_BYTES;
    config->navigation_timeout_ms = BROWSER_PSP_APP_NAVIGATION_TIMEOUT_MS;
    /* One screen plus two rows of optional paint-ahead (only the first
       eight tiles are reserved up front). */
    config->tile_capacity = config->device.maximum_tile_capacity;
    config->javascript.enabled = true;
    config->javascript.document_scripts_enabled = true;
    config->javascript.heap_limit =
        (size_t) BROWSER_PSP_APP_SCRIPT_HEAP_MB * MIB;
    config->javascript.installed_app_heap_limit =
        (size_t) BROWSER_PSP_APP_INSTALLED_APP_HEAP_MB * MIB;
    config->javascript.runtime_timeout_ms =
        BROWSER_PSP_APP_SCRIPT_TIMEOUT_MS;
    config->javascript.maximum_scripts = BROWSER_PSP_APP_SCRIPT_COUNT;
    config->javascript.maximum_total_bytes =
        (size_t) BROWSER_PSP_APP_SCRIPT_TOTAL_MB * MIB;
    config->javascript.maximum_file_bytes =
        (size_t) BROWSER_PSP_APP_SCRIPT_FILE_KB * KIB;
    config->javascript.network_timeout_ms =
        BROWSER_PSP_APP_NETWORK_TIMEOUT_MS;
    config->resources.enabled = true;
    /* A single useful face may use the shared encoded-font allowance.
       Aggregate downloads and retained decoded-face storage do not grow. */
    config->resources.maximum_font_file_bytes =
        config->resources.maximum_font_bytes;
    /* Modern mobile shells split their critical component rules across many
       small sheets and occasionally one 700 KiB decoded module. Keep the
       limits hard, but retain a small tail allowance for late mobile-header
       and accessibility components. The parse-admission gate still uses
       actual page headroom. */
    config->resources.maximum_stylesheets = BROWSER_PSP_APP_STYLESHEETS;
    config->resources.maximum_stylesheet_bytes =
        BROWSER_PSP_APP_STYLESHEET_BYTES;
    config->resources.maximum_stylesheet_file_bytes =
        BROWSER_PSP_APP_STYLESHEET_FILE_BYTES;
    config->resources.maximum_images = BROWSER_PSP_APP_IMAGES;
    config->resources.maximum_image_bytes = BROWSER_PSP_APP_IMAGE_BYTES;
    /* Keep the aggregate image ceiling, but let one visible mobile hero
       consume up to a third of it: CDNs commonly produce display-sized PNG
       fallbacks just above 384 KiB. */
    config->resources.maximum_image_file_bytes =
        BROWSER_PSP_APP_IMAGE_FILE_BYTES;
    config->resources.maximum_decoded_image_bytes =
        BROWSER_PSP_APP_DECODED_IMAGE_BYTES;
    config->resources.timeout_ms = BROWSER_PSP_APP_NETWORK_TIMEOUT_MS;
    return script_execution_policy_for_profile(
        SCRIPT_EXECUTION_PROFILE_PSP_REALISTIC,
        &config->javascript.execution_policy);
}

bool browser_config_apply_script_limits(
    BrowserConfig *config, ScriptExecutionProfile profile,
    size_t maximum_scripts, size_t maximum_total_bytes,
    size_t maximum_file_bytes)
{
    if (config == NULL || !script_execution_policy_for_profile(
            profile, &config->javascript.execution_policy)) return false;
    config->javascript.maximum_scripts = maximum_scripts;
    config->javascript.maximum_total_bytes = maximum_total_bytes;
    if (maximum_file_bytes > maximum_total_bytes)
        maximum_file_bytes = maximum_total_bytes;
    size_t maximum_compile_bytes = config->javascript.execution_policy
                                       .maximum_host_compile_source_bytes;
    if (maximum_compile_bytes != 0 && maximum_file_bytes > maximum_compile_bytes)
        maximum_file_bytes = maximum_compile_bytes;
    config->javascript.maximum_file_bytes = maximum_file_bytes;
    return true;
}

bool browser_config_set_font_paths(
    BrowserConfig *config, const char *sans_path, const char *serif_path,
    const char *sans_italic_path, const char *sans_bold_path,
    const char *serif_bold_path, const char *metric_sans_path,
    const char *metric_sans_bold_path, size_t maximum_total_bytes)
{
    if (config == NULL || maximum_total_bytes == 0
        || ((sans_path == NULL || sans_path[0] == '\0')
            && (serif_path == NULL || serif_path[0] == '\0')
            && (sans_italic_path == NULL || sans_italic_path[0] == '\0')
            && (sans_bold_path == NULL || sans_bold_path[0] == '\0')
            && (serif_bold_path == NULL || serif_bold_path[0] == '\0')
            && (metric_sans_path == NULL || metric_sans_path[0] == '\0')
            && (metric_sans_bold_path == NULL
                || metric_sans_bold_path[0] == '\0'))) {
        return false;
    }
    BrowserFontConfig candidate = config->fonts;
    if (!copy_path(candidate.sans_path, sans_path)
        || !copy_path(candidate.serif_path, serif_path)
        || !copy_path(candidate.sans_italic_path, sans_italic_path)
        || !copy_path(candidate.sans_bold_path, sans_bold_path)
        || !copy_path(candidate.serif_bold_path, serif_bold_path)
        || !copy_path(candidate.metric_sans_path, metric_sans_path)
        || !copy_path(candidate.metric_sans_bold_path,
                      metric_sans_bold_path)) {
        return false;
    }
    candidate.maximum_total_bytes = maximum_total_bytes;
    candidate.enabled = true;
    config->fonts = candidate;
    return true;
}

void browser_config_set_staged_font_loading(
    BrowserConfig *config, bool staged)
{
    if (config != NULL) config->fonts.staged_loading = staged;
}

bool browser_config_validate(const BrowserConfig *config,
                             char *error, size_t error_capacity)
{
    const char *failure;
#define CONFIG_REQUIRE(condition, message) do {                              \
    if (!(condition)) { failure = (message); goto invalid; }                 \
} while (0)
    CONFIG_REQUIRE(config != NULL, "configuration is required");
    CONFIG_REQUIRE(fixed_string_terminated(
                       config->device.name, sizeof(config->device.name))
                       && config->device.name[0] != '\0',
                   "device profile name must be bounded and nonempty");
    CONFIG_REQUIRE(config->device.framebuffer_width > 0
                       && config->device.framebuffer_height > 0
                       && config->device.navigation_viewport_width > 0,
                   "device dimensions must be positive");
    CONFIG_REQUIRE(config->device.framebuffer_width <= 4096
                       && config->device.framebuffer_height <= 4096,
                   "device dimensions exceed the bounded renderer limit");
    size_t width = (size_t) config->device.framebuffer_width;
    size_t height = (size_t) config->device.framebuffer_height;
    CONFIG_REQUIRE(width <= SIZE_MAX / height
                       && width * height <= SIZE_MAX / sizeof(uint16_t),
                   "framebuffer dimensions overflow size_t");
    CONFIG_REQUIRE(config->memory_limit != 0,
                   "content memory limit must be nonzero");
    CONFIG_REQUIRE(config->maximum_detached_image_bytes
                       <= SCRIPT_DETACHED_IMAGE_BYTES_MAX,
                   "invalid detached-image byte limit");
    CONFIG_REQUIRE(canvas_2d_limits_valid(config->canvas_2d),
                   "Canvas 2D limits must be bounded positive RGBA sizes");
    CONFIG_REQUIRE(config->non_page_memory_reserve
                       <= SIZE_MAX - config->memory_limit,
                   "content limit and non-page reserve overflow size_t");
    CONFIG_REQUIRE(config->non_page_memory_reserve
                       >= config->device.minimum_non_page_reserve,
                   "non-page reserve is below the device profile minimum");
    CONFIG_REQUIRE(config->history_capacity != 0
                       && config->history_capacity <= 64,
                   "history capacity must be between 1 and 64");
    CONFIG_REQUIRE(config->session_cache_limit != 0
                       && config->session_cache_limit < config->memory_limit,
                   "session cache must fit inside the content budget");
    CONFIG_REQUIRE(config->module_bytecode_cache_limit
                       < config->memory_limit,
                   "module bytecode cache must fit inside the content budget");
    CONFIG_REQUIRE(config->classic_bytecode_cache_limit
                       < config->memory_limit,
                   "classic bytecode cache must fit inside the content budget");
    CONFIG_REQUIRE(config->maximum_document_bytes != 0
                       && config->navigation_timeout_ms > 0,
                   "navigation limits must be nonzero");
    CONFIG_REQUIRE(
        config->navigation_replacement_mode
                == NAVIGATION_REPLACEMENT_TRANSACTIONAL
            || config->navigation_replacement_mode
                == NAVIGATION_REPLACEMENT_LOW_MEMORY,
        "navigation replacement mode is invalid");
    CONFIG_REQUIRE(
        (config->declared_css_width == 0
         && config->declared_css_height == 0)
            || (config->declared_css_width > 0
                && config->declared_css_width <= 4096
                && config->declared_css_height > 0
                && config->declared_css_height <= 4096),
        "declared CSS viewport must be zero or a bounded dimension pair");
    CONFIG_REQUIRE(config->device.maximum_tile_capacity == 0
                       || config->tile_capacity
                              <= config->device.maximum_tile_capacity,
                   "tile capacity exceeds the device profile");
    CONFIG_REQUIRE(config->idle_work_budget_us > 0
                       && config->idle_work_budget_us <= 1000000
                       && config->idle_work_maximum_units > 0
                       && config->idle_work_maximum_units <= 64,
                   "idle work limits must be bounded and nonzero");
    CONFIG_REQUIRE(!config->javascript.enabled
                       || (config->javascript.heap_limit != 0
                           && config->javascript.runtime_timeout_ms != 0),
                   "JavaScript heap and runtime limits must be nonzero");
    CONFIG_REQUIRE(!config->javascript.document_scripts_enabled
                       || (config->javascript.enabled
                           && config->javascript.maximum_scripts != 0
                           && config->javascript.maximum_total_bytes != 0
                           && config->javascript.maximum_file_bytes != 0
                           && config->javascript.network_timeout_ms > 0),
                   "document scripts require complete JavaScript limits");
    CONFIG_REQUIRE(
        !config->javascript.document_scripts_enabled
            || config->javascript.execution_policy
                       .maximum_host_compile_source_bytes == 0
            || config->javascript.maximum_file_bytes
                 <= config->javascript.execution_policy
                        .maximum_host_compile_source_bytes,
        "script response limit exceeds the host compile admission limit");
    CONFIG_REQUIRE(
        (config->javascript.execution_policy
                 .maximum_host_compile_projected_us == 0)
            == (config->javascript.execution_policy
                    .modeled_compile_bytes_per_ms == 0),
        "projected compile admission requires both the time budget and the "
        "modeled throughput");
    CONFIG_REQUIRE(!config->resources.enabled
                       || (config->resources.maximum_stylesheets != 0
                           && config->resources.maximum_stylesheet_bytes != 0
                           && config->resources.maximum_stylesheet_file_bytes
                                  != 0
                           && config->resources.maximum_images != 0
                           && config->resources.maximum_image_bytes != 0
                           && config->resources.maximum_image_file_bytes != 0
                           && config->resources.maximum_decoded_image_bytes
                                  != 0
                           && config->resources.timeout_ms > 0),
                   "external resources require complete bounded limits");
    CONFIG_REQUIRE(config->resources.web_font_mode >= WEB_FONTS_ON
                       && config->resources.web_font_mode < WEB_FONTS_MODE_COUNT,
                   "invalid website font mode");
    CONFIG_REQUIRE(
        !config->resources.enabled
            || !config->resources.web_fonts_enabled
            || (config->resources.maximum_font_attempts != 0
                && config->resources.maximum_font_attempts
                    <= TILEFINCH_WEB_FONT_FAMILY_LIMIT * 2u
                       * STYLE_WEB_FONT_SOURCE_LIMIT
                && config->resources.maximum_font_bytes != 0
                && config->resources.maximum_font_file_bytes != 0
                && config->resources.maximum_font_file_bytes
                    <= config->resources.maximum_font_bytes
                && config->resources.maximum_font_face_backend_bytes != 0),
        "web fonts require complete bounded limits");
    CONFIG_REQUIRE(!config->fonts.enabled
                       || config->fonts.maximum_total_bytes != 0,
                   "enabled fonts require a nonzero byte limit");
    CONFIG_REQUIRE(
        !config->fonts.enabled
            || (fixed_string_terminated(
                    config->fonts.sans_path,
                    sizeof(config->fonts.sans_path))
                && fixed_string_terminated(
                    config->fonts.serif_path,
                    sizeof(config->fonts.serif_path))
                && fixed_string_terminated(
                    config->fonts.sans_italic_path,
                    sizeof(config->fonts.sans_italic_path))
                && fixed_string_terminated(
                    config->fonts.sans_bold_path,
                    sizeof(config->fonts.sans_bold_path))
                && fixed_string_terminated(
                    config->fonts.serif_bold_path,
                    sizeof(config->fonts.serif_bold_path))
                && fixed_string_terminated(
                    config->fonts.metric_sans_path,
                    sizeof(config->fonts.metric_sans_path))
                && fixed_string_terminated(
                    config->fonts.metric_sans_bold_path,
                    sizeof(config->fonts.metric_sans_bold_path))),
        "font paths must be bounded strings");
    CONFIG_REQUIRE(
        !config->fonts.enabled
            || config->fonts.sans_path[0] != '\0'
            || config->fonts.serif_path[0] != '\0'
            || config->fonts.sans_italic_path[0] != '\0'
            || config->fonts.sans_bold_path[0] != '\0'
            || config->fonts.serif_bold_path[0] != '\0'
            || config->fonts.metric_sans_path[0] != '\0'
            || config->fonts.metric_sans_bold_path[0] != '\0',
        "enabled fonts require at least one font path");
    CONFIG_REQUIRE(config->diagnostics.minimum_severity
                       >= TILEFINCH_DIAGNOSTIC_DEBUG
                       && config->diagnostics.minimum_severity
                              <= TILEFINCH_DIAGNOSTIC_ERROR,
                   "diagnostic severity is invalid");
    if (error && error_capacity) error[0] = '\0';
    return true;
#undef CONFIG_REQUIRE
invalid:
    if (error && error_capacity) snprintf(error, error_capacity, "%s", failure);
    return false;
}

#include "tilefinch/device.h"

/* Before there is a page budget. The setup owns only the configuration,
   never a session or a second copy of the view. */
struct TilefinchDeviceSetup { BrowserConfig config; };

void tilefinch_discard_device(TilefinchDeviceSetup *setup)
{
    free(setup);
}

TilefinchSetupStatus tilefinch_prepare_device(const TilefinchDeviceOptions *o,
                                             TilefinchDeviceSetup **out, size_t *file_limit)
{
    if (file_limit) *file_limit = 0;
    if (!out) return TILEFINCH_SETUP_POLICY;
    *out = NULL;
    if (!o || (unsigned)o->policy > TILEFINCH_DEVICE_LAB) return TILEFINCH_SETUP_POLICY;
    TilefinchDeviceSetup *setup = calloc(1, sizeof(*setup));
    if (!setup) return TILEFINCH_SETUP_MEMORY;
    BrowserConfig *c = &setup->config;
    TilefinchSetupStatus failure = TILEFINCH_SETUP_POLICY;
    if (!browser_config_init_psp(c, BROWSER_PSP_MEMORY_REALISTIC)) goto fail;
    if (o->memory_bytes) c->memory_limit = o->memory_bytes;
    if (o->cache_directory && *o->cache_directory) {
        size_t n = strlen(o->cache_directory);
        if (n >= sizeof(c->script_cache_dir)) goto fail;
        memcpy(c->script_cache_dir, o->cache_directory, n + 1);
        c->script_cache_write = o->write_cache;
    }
    if (o->reference_audio) c->javascript.game_audio_internal_slots = false;
    c->javascript.heap_limit = o->heap_bytes;
    c->javascript.installed_app_heap_limit =
        o->app_heap_bytes > o->heap_bytes ? o->app_heap_bytes : o->heap_bytes;
    c->javascript.runtime_timeout_ms = o->script_timeout_ms;
    ScriptExecutionProfile policy = o->policy == TILEFINCH_DEVICE_STRICT
        ? SCRIPT_EXECUTION_PROFILE_PSP_STRICT : o->policy == TILEFINCH_DEVICE_REALISTIC
        ? SCRIPT_EXECUTION_PROFILE_PSP_REALISTIC : SCRIPT_EXECUTION_PROFILE_LAB;
    if (!browser_config_apply_script_limits(c, policy, o->scripts,
            o->script_bytes, o->script_file_bytes)) goto fail;
    failure = TILEFINCH_SETUP_FONTS;
    if (!browser_config_set_font_paths(c, o->sans, o->serif, o->italic, o->bold,
            o->serif_bold, o->metric, o->metric_bold, c->fonts.maximum_total_bytes)) goto fail;
    browser_config_set_staged_font_loading(c, true);
    if (file_limit) *file_limit = c->javascript.maximum_file_bytes;
    *out = setup;
    return TILEFINCH_SETUP_OK;
fail:
    tilefinch_discard_device(setup);
    return failure;
}

TilefinchView *tilefinch_open_device(TilefinchDeviceSetup *setup, char *error, size_t capacity)
{
    if (!setup) return NULL;
    TilefinchView *v = open_view(&setup->config, NULL, error, capacity);
    tilefinch_discard_device(setup);
    return v;
}

Budget *tilefinch_view_allocator(TilefinchView *view)
{
    return active(view) ? browser_engine_budget(view->engine) : NULL;
}

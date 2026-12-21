/* PSP browser boot phases; see psp_app_boot.h. Each body is a verbatim
   move out of main (src/psp_script_main.c). */
#include "psp_app_internal.h"
#include "psp_app_boot.h"
#include "psp_app_validation.h"
#include "psp_app_probes.h"
#include "tilefinch/ca_bundle_validate.h"
#include "tilefinch/psp_swdec_component.h"
#include "tilefinch/psp_time.h"
#include "tilefinch_compiler.h"

static TILEFINCH_COLD_PATH void psp_storage_paths_init(
    PspStoragePaths *storage, const TilefinchInstallPaths *install_paths)
{
    if (storage == NULL || install_paths == NULL) return;
    memset(storage, 0, sizeof(*storage));
    tilefinch_install_data_path(
        install_paths, "profile.cfg", storage->profile,
        sizeof(storage->profile));
    tilefinch_install_data_path(
        install_paths, "tab-hibernation.bin", storage->tab_hibernation,
        sizeof(storage->tab_hibernation));
    tilefinch_install_data_path(
        install_paths, "tabs-session.bin", storage->tab_session,
        sizeof(storage->tab_session));
    tilefinch_install_data_path(
        install_paths, "recovery.cfg", storage->recovery,
        sizeof(storage->recovery));
    tilefinch_install_data_path(
        install_paths, "http-cache.bin", storage->persistent_cache,
        sizeof(storage->persistent_cache));
    tilefinch_install_data_path(
        install_paths, "local-storage.bin", storage->local_storage,
        sizeof(storage->local_storage));
    tilefinch_install_data_path(
        install_paths, "tls-sessions.bin", storage->tls_sessions,
        sizeof(storage->tls_sessions));
    tilefinch_install_data_path(
        install_paths, "adblock.txt", storage->content_blocker,
        sizeof(storage->content_blocker));
    tilefinch_install_data_path(
        install_paths, "adblock-allow.txt", storage->content_allowlist,
        sizeof(storage->content_allowlist));
    tilefinch_install_data_path(
        install_paths, "offline", storage->offline_library,
        sizeof(storage->offline_library));
    tilefinch_install_data_path(
        install_paths, "site-storage", storage->site_storage,
        sizeof(storage->site_storage));
    tilefinch_install_data_path(
        install_paths, "script-cache", storage->script_cache,
        sizeof(storage->script_cache));
    tilefinch_install_data_path(install_paths, "youtube-login.bin",
        storage->youtube_login, sizeof(storage->youtube_login));
}

/* Env-driven engine knobs (newlib setenv works in-process). Kept out of
   main, whose size is an instruction-cache ratchet. */
__attribute__((noinline, cold))
static void psp_apply_engine_env_knobs(const PspBootConfig *config)
{
    char scratch[32];
    psp_validation_apply_env_knobs(config);
    if (config->window_kb > 0) {
        snprintf(scratch, sizeof(scratch), "%ld", config->window_kb);
        setenv("TILEFINCH_JS_BOOT_WINDOW_KB", scratch, 1);
    }
    if (config->gc_growth_pct > 0) {
        snprintf(scratch, sizeof(scratch), "%ld", config->gc_growth_pct);
        setenv("TILEFINCH_JS_GC_GROWTH_PCT", scratch, 1);
    }
    if (config->lazy_functions >= 0) {
        snprintf(scratch, sizeof(scratch), "%ld", config->lazy_functions);
        setenv("TILEFINCH_JS_LAZY_FUNCTIONS", scratch, 1);
    }
    if (config->interface_snapshot == 0)
        setenv("TILEFINCH_JS_INTERFACE_SNAPSHOT", "0", 1);
    /* Device profile: bound any single JS array's value buffer; a page
       once grouped a multi-megabyte binary string per character, which
       can never fit beside hydration on the 50MB heap. */
    snprintf(scratch, sizeof(scratch), "%u",
             (unsigned) BROWSER_PSP_APP_JS_ARRAY_CAP_KB);
    setenv("TILEFINCH_JS_ARRAY_CAP_KB", scratch, 1);
}

/* Single-pass load + one-time file_kb migration for a user-owned boot
   configuration file. Shipping builds only: validation harnesses write their
   own boot.cfg for each run, and staged games keep their deliberate 512 KiB
   Game Profile ceiling. The slot's signed boot-defaults.cfg is never rewritten. */
static TILEFINCH_COLD_PATH bool psp_load_user_boot_config(
    PspBootConfig *config, const char *path)
{
#ifdef TILEFINCH_PSP_VALIDATION_LOG
    return psp_boot_config_load(config, path, psp_config_warning, NULL);
#else
    PspBootConfigMigration migration = PSP_BOOT_CONFIG_MIGRATION_NOT_NEEDED;
    bool loaded = psp_boot_config_load_migrated(
        config, path, psp_config_warning, NULL, &migration);
    if (migration == PSP_BOOT_CONFIG_MIGRATION_DONE
        || migration == PSP_BOOT_CONFIG_MIGRATION_FAILED) {
        printf("tilefinch-config: file_kb-migration=%s file_kb=%ld\n",
               migration == PSP_BOOT_CONFIG_MIGRATION_DONE ? "done"
                                                           : "failed",
               psp_boot_config_default_file_kb());
    }
    return loaded;
#endif
}

TILEFINCH_COLD_PATH PspStartupFailure psp_boot_load_config(
    PspProcessResources *process, const char *argv0)
{
    psp_log_set_phase(PSP_LOG_PHASE_CONFIG);
    psp_boot_config_defaults(&process->config);
    char path[768];
    bool config_loaded = false;
    if (process->install_paths.slotted) {
        if (tilefinch_install_program_path(
                &process->install_paths, "boot-defaults.cfg",
                path, sizeof(path))) {
            config_loaded = psp_boot_config_load(
                &process->config, path, psp_config_warning, NULL);
        }
        char overrides_path[TILEFINCH_INSTALL_PATH_LIMIT];
        bool have_overrides_path = tilefinch_install_data_path(
            &process->install_paths, "boot-overrides.cfg",
            overrides_path, sizeof(overrides_path));
        bool overrides_loaded = have_overrides_path
            && psp_load_user_boot_config(&process->config, overrides_path);
        if (!overrides_loaded) {
            char legacy_path[TILEFINCH_INSTALL_PATH_LIMIT];
            int legacy_length = snprintf(
                legacy_path, sizeof(legacy_path), "%s/boot-live.cfg",
                process->install_paths.install_root);
            if (legacy_length > 0
                && (size_t) legacy_length < sizeof(legacy_path)
                && psp_load_user_boot_config(&process->config, legacy_path)) {
                overrides_loaded = have_overrides_path
                    && psp_boot_config_write_overrides(
                        &process->config, overrides_path,
                        PSP_BOOT_CONFIG_KEYS_OVERRIDES);
                printf("tilefinch-config: legacy-overrides=%s\n",
                       overrides_loaded ? "migrated" : "active-not-saved");
            }
        }
        config_loaded = config_loaded || overrides_loaded;
    } else if (psp_sibling_path(path, sizeof(path), argv0, "boot.cfg")) {
        config_loaded = psp_load_user_boot_config(&process->config, path);
    }
#ifndef TILEFINCH_PSP_VALIDATION_LOG
    /* A shipping EBOOT never executes a copied validation scenario. This is
       intentionally after both configuration layers: stale automation in
       either one is inert, while user-facing URL/network/update choices keep
       their ordinary precedence. */
    psp_boot_config_disable_automation(&process->config);
#endif
    if (!config_loaded)
        printf("tilefinch-psp: boot configuration missing, using defaults\n");
    /* Keep existing Memory Stick installs with `url=` compatible with the
       built-in start page, while an explicit boot.cfg URL remains an
       intentional direct-navigation override. */
    if (process->config.url[0] == '\0') {
        snprintf(process->config.url, sizeof(process->config.url), "%s",
                 TILEFINCH_HOMEPAGE_URL);
    }
    /*
     * A typo in the two hand-edited developer update keys must not brick a
     * Memory Stick install. They are optional and their only effect is to
     * offer the Developer channel, so an unusable value is treated as an
     * absent one: the channel stays hidden and the browser boots. Every
     * other key keeps the halt-on-invalid posture it had before this
     * channel existed.
     */
    unsigned dropped_developer_urls =
        psp_boot_config_drop_invalid_developer_urls(&process->config);
    if (dropped_developer_urls != 0u) {
        printf("tilefinch-config: ignoring unusable developer endpoint "
               "update-url=%d package-url=%d; the Developer update channel "
               "stays hidden\n",
               (dropped_developer_urls
                & PSP_BOOT_CONFIG_DROPPED_DEVELOPER_UPDATE_URL) != 0u,
               (dropped_developer_urls
                & PSP_BOOT_CONFIG_DROPPED_DEVELOPER_PACKAGE_URL) != 0u);
    }
#ifdef TILEFINCH_PSP_VALIDATION_LOG
    /* Same posture, and the same reason: the exit handoff is a developer
       convenience whose only cost when it is wrong is that the console
       returns to the XMB, which is what happens with no key at all. The
       parser reads the key in every build; only a validation EBOOT can act
       on it, so only a validation EBOOT spends anything deciding. */
    if (psp_boot_config_drop_unusable_exit_to(&process->config)) {
        printf("tilefinch-config: ignoring unusable exit_to; this EBOOT "
               "will exit to the XMB\n");
    }
#endif
    const char *invalid_field = NULL;
    if (!psp_boot_config_validate(&process->config, &invalid_field)) {
        printf("tilefinch-psp-script: invalid boot configuration field=%s\n",
               invalid_field == NULL ? "unknown" : invalid_field);
        return psp_startup_failure(
            "Invalid boot configuration",
            "STARTUP FAILED: SETTINGS");
    }
#ifdef TILEFINCH_PSP_VALIDATION_LOG
    psp_display_set_latch_probe_enabled(
        process->config.validation_latch_probe != 0);
    printf("tilefinch-display: latch-probe=%s\n",
           process->config.validation_latch_probe != 0
               ? "enabled" : "disabled");
#endif
    /* Publish the decoder-program knob before anything can open a video.
       The backend owns the parse so this boot path stays a single call. */
    media_psp_backend_set_wide_program(process->config.experimental_wide_video);
    media_psp_backend_set_au_dump(
        process->config.validation_media_au_dump != 0 ? 1 : 0);
    /* And how a refused access unit is recovered, published here for the same
       reason and in the same breath: boot decides it, and it has to be decided
       before anything can open a video. */
    psp_media_set_refusal_reset(
        process->config.validation_media_refusal_reset != 0);
    media_psp_backend_set_reset_mode(
        (int) process->config.validation_media_reset_mode);
    media_psp_swdec_set_audio_scan(
        process->config.validation_swdec_audio_scan != 0);
#ifdef TILEFINCH_PSP_VALIDATION_LOG
    psp_swdec_component_set_validation_flags(
        (uint32_t) process->config.validation_swdec_reference);
    media_psp_swdec_set_legacy_audio_clock(
        (process->config.validation_swdec_reference & 256) != 0);
    media_psp_swdec_set_legacy_due_wait(
        (process->config.validation_swdec_reference & 512) != 0);
    media_psp_swdec_set_fixed_nine_slots(
        (process->config.validation_swdec_reference & 1024) != 0);
    media_psp_swdec_set_full_quality(
        (process->config.validation_playback_ab & 1) != 0);
    media_psp_swdec_set_keep_high_slots(
        (process->config.validation_playback_ab & 4) != 0);
    media_psp_swdec_set_drop_ladder(
        (process->config.validation_playback_ab & 8) != 0);
    media_psp_swdec_set_legacy_deadline(
        (process->config.validation_playback_ab & 16) != 0);
    psp_vprobe_swdec_mode = (int) process->config.validation_swdec_present;
    psp_media_present_ge_unsliced(psp_vprobe_swdec_mode == 2);
    printf("tilefinch-swdec-present: validation mode=%d\n",
           psp_vprobe_swdec_mode);
#endif
    printf("tilefinch-psp-script: url=%s trace=%s ticks=%ld limit=%ldMB "
           "heap=%ldMB window=%ldKB profile=%s network-profile=%ld "
           "dump-frame=%ld validation-cancel-ms=%ld "
           "validation-preview-scroll=%ld validation-media-stability=%ld "
           "validation-media-fixture=%ld "
           "validation-raster-fixture=%ld "
           "validation-power-auto=%ld input-script=%s "
           /* Appended, never inserted: a soak log has to say which seek and
              which refusal recovery produced it without the boot file it was
              produced from, and every harvester reads this line by key. */
           "validation-media-seek-permille=%ld "
           "validation-media-lifecycle=%ld "
           "validation-media-refusal-reset=%ld "
           "validation-media-reset-mode=%ld app-heap=%ldMB\n",
           process->config.url, process->config.trace, process->config.ticks, process->config.limit_mb,
           process->config.heap_mb, process->config.window_kb, process->config.profile,
           process->config.network_profile, process->config.dump_frame,
           process->config.validation_cancel_after_ms,
           process->config.validation_preview_scroll,
           process->config.validation_media_stability_auto,
           process->config.validation_media_fixture_auto,
           process->config.validation_raster_fixture_auto,
           process->config.validation_power_test_auto,
           process->config.input_script[0] == '\0' ? "none" : process->config.input_script,
           process->config.validation_media_seek_permille,
           process->config.validation_media_lifecycle_auto,
           process->config.validation_media_refusal_reset,
           process->config.validation_media_reset_mode,
           process->config.app_heap_mb);
    TF_PROBE(psp_app_boot_exit_to(process->config.exit_to));
    psp_log_checkpoint("config-accepted");
    return psp_startup_failure(NULL, NULL);
}

TILEFINCH_COLD_PATH PspStartupFailure psp_boot_configure_engine(
    PspProcessResources *process, TilefinchDeviceSetup **engine_config_out)
{
    if (strcmp(process->config.trace, "none") == 0) {
#ifdef TILEFINCH_PSP_LIVE_NETWORK
        psp_log_set_phase(PSP_LOG_PHASE_ASSETS);
        char ca_bundle_path[768];
        if (!tilefinch_install_program_path(
                &process->install_paths, "roots.pem",
                ca_bundle_path, sizeof(ca_bundle_path))) {
            return psp_startup_failure(
                "Trust bundle path is unavailable",
                "STARTUP FAILED: INSTALL FILES");
        }
#ifdef TILEFINCH_PSP_VALIDATION_LOG
        size_t ca_bundle_bytes = 0;
        uint8_t ca_bundle_digest[TILEFINCH_SHA256_DIGEST_BYTES];
        if (!psp_probe_file(
                ca_bundle_path, 256u * KIB, &ca_bundle_bytes,
                ca_bundle_digest)) {
            /* This read exists only to enrich validation diagnostics. The
               transport independently loads the bundle and fails closed on
               the first HTTPS request, so a diagnostic allocation/I/O
               refusal must not brick local Home, Settings, or Library. */
            memset(ca_bundle_digest, 0, sizeof(ca_bundle_digest));
            printf("tilefinch-network: trust bundle diagnostic unavailable: %s\n",
                   ca_bundle_path);
        }
#endif
        if (!fetch_set_ca_bundle_path(ca_bundle_path)) {
            printf("tilefinch-network: trust bundle configuration failed\n");
            return psp_startup_failure(
                "Trust bundle configuration failed",
                "STARTUP FAILED: INSTALL FILES");
        }
        time_t tls_time = 0;
        PspTimeFields rtc = {0};
        PspTimeStatus rtc_status = psp_time_read_utc_fields(
            &rtc, &tls_time);
        if (rtc_status != PSP_TIME_OK) {
            /* Home, Settings, Library, and installed apps do not need TLS.
               Keep time() fail-closed at epoch zero and let an eventual
               certificate failure show the existing date/time guidance;
               an unreadable clock must not brick the entire browser-> */
            printf("tilefinch-network: RTC unavailable for TLS status=%s "
                   "action=continue-offline\n",
                   psp_time_status_name(rtc_status));
        }
#ifdef TILEFINCH_PSP_VALIDATION_LOG
        psp_report_tls_assets(
            ca_bundle_bytes, ca_bundle_digest,
            tls_time, &rtc, rtc_status);
#else
        /*
         * CURLOPT_CAINFO still verifies the bundle on the first HTTPS
         * request and fails closed if it is absent or invalid. Avoid reading,
         * allocating, and hashing the entire file before a local homepage
         * that does not need transport. Validation builds retain that
         * diagnostic so device reports still attest to the copied asset.
        */
        (void) rtc;
        (void) tls_time;
#endif
        psp_log_checkpoint("tls-assets-ready");
#else
        printf("tilefinch-network: live transport unavailable in replay "
               "build\n");
        return psp_startup_failure(
            "Live network transport is unavailable",
            "STARTUP FAILED: NETWORK BUILD");
#endif
    }

    psp_apply_engine_env_knobs(&process->config);

    printf("tilefinch-psp-script: env window=%s growth=%s\n",
           getenv("TILEFINCH_JS_BOOT_WINDOW_KB") == NULL
               ? "(null)" : getenv("TILEFINCH_JS_BOOT_WINDOW_KB"),
           getenv("TILEFINCH_JS_GC_GROWTH_PCT") == NULL
               ? "(null)" : getenv("TILEFINCH_JS_GC_GROWTH_PCT"));
    script_runtime_configure_deterministic_replay(
        strcmp(process->config.trace, "none") != 0, 7);

    psp_log_set_phase(PSP_LOG_PHASE_ENGINE);
    psp_log_checkpoint("engine-config-begin");

    char sans[300], serif[300], sans_italic[300], sans_bold[300];
    char serif_bold[300], metric_sans[300], metric_sans_bold[300];
    tilefinch_install_program_path(
        &process->install_paths, "fonts/DejaVuSans-Latin.ttf", sans, sizeof(sans));
    tilefinch_install_program_path(
        &process->install_paths, "fonts/DejaVuSerif-Latin.ttf", serif, sizeof(serif));
    tilefinch_install_program_path(
        &process->install_paths, "fonts/DejaVuSans-Oblique-Latin.ttf",
        sans_italic, sizeof(sans_italic));
    tilefinch_install_program_path(
        &process->install_paths, "fonts/DejaVuSans-Bold-Latin.ttf",
        sans_bold, sizeof(sans_bold));
    tilefinch_install_program_path(
        &process->install_paths, "fonts/DejaVuSerif-Bold-Latin.ttf",
        serif_bold, sizeof(serif_bold));
    tilefinch_install_program_path(
        &process->install_paths, "fonts/TilefinchSans-Regular.ttf",
        metric_sans, sizeof(metric_sans));
    tilefinch_install_program_path(
        &process->install_paths, "fonts/TilefinchSans-Bold.ttf",
        metric_sans_bold, sizeof(metric_sans_bold));
    const PspBootConfig *cfg = &process->config;
    TilefinchDeviceOptions options = {
        .policy = strcmp(cfg->profile, "strict") == 0 ? TILEFINCH_DEVICE_STRICT
            : strcmp(cfg->profile, "realistic") == 0 ? TILEFINCH_DEVICE_REALISTIC
            : TILEFINCH_DEVICE_LAB,
        .memory_bytes = (size_t)cfg->limit_mb * MIB,
        .heap_bytes = (size_t)cfg->heap_mb * MIB,
        .app_heap_bytes = (size_t)cfg->app_heap_mb * MIB,
        .scripts = (size_t)cfg->count,
        .script_bytes = (size_t)cfg->total_mb * MIB,
        .script_file_bytes = (size_t)cfg->file_kb * KIB,
        .script_timeout_ms = (unsigned long)cfg->script_timeout_ms,
        .cache_directory = cfg->module_cache_dir, .write_cache = cfg->module_cache_write == 1,
        .sans = sans, .serif = serif, .italic = sans_italic, .bold = sans_bold,
        .serif_bold = serif_bold, .metric = metric_sans, .metric_bold = metric_sans_bold
    };
#ifdef TILEFINCH_PSP_VALIDATION_LOG
    options.reference_audio = cfg->validation_game_audio_reference == 1;
    if (*options.cache_directory)
        printf("tilefinch-script-cache: configured source=boot.cfg dir=%s write=%d\n",
               options.cache_directory, options.write_cache ? 1 : 0);
#endif
    size_t file_limit;
    TilefinchSetupStatus result = tilefinch_prepare_device(&options, engine_config_out, &file_limit);
    if (result == TILEFINCH_SETUP_MEMORY)
        return psp_startup_failure("Browser configuration allocation failed", "STARTUP FAILED: LOW MEMORY");
    if (result == TILEFINCH_SETUP_FONTS)
        return psp_startup_failure("Font configuration failed", "STARTUP FAILED: INSTALL FILES");
    if (result != TILEFINCH_SETUP_OK)
        return psp_startup_failure("JavaScript execution policy is unavailable", "STARTUP FAILED: BROWSER POLICY");
    if (file_limit != options.script_file_bytes)
        printf("tilefinch-psp-script: script-file-limit clamped=%zu/%zuB\n",
               file_limit, options.script_file_bytes);
    return psp_startup_failure(NULL, NULL);
}

TILEFINCH_COLD_PATH PspStartupFailure psp_boot_open_profile_services(
    PspProcessResources *process, PspBrowserResources *browser,
    PspBootProfileState *state)
{
    /* Native HOME uses the regular page sans face for its card labels. Load
       that one face before the first HOME frame so the visible UI never
       switches from bitmap fallback to scalable glyphs. Metric sans and all
       optional faces remain staged behind interaction/network work. */
    if (!tilefinch_view_prepare_fonts(browser->view, TILEFINCH_FONT_HOME, NULL)) {
        printf("tilefinch-fonts: native-home face unavailable; "
               "using stable fallback\n");
    }
    psp_presentation_init(&process->presentation);
    psp_presentation_bind_chrome_fonts(&process->presentation, browser->view);
    /* The client snapshots carry bounded manifest tables and would enlarge
       main's already-large stack frame enough to pessimize every frame-local
       access on Allegrex. The browser has exactly one optional-component
       engine, so give that singleton static storage instead. */
    static PspVoiceComponentSession voice_component;
    browser->voice_component_session = &voice_component;
    static PspGlyphComponentSession glyph_component;
    browser->glyph_component_session = &glyph_component;
    psp_storage_paths_init(&process->storage, &process->install_paths);
    /* Cross-boot TLS session resumption store
       (docs/engineering/PSP_TRANSPORT.md). The blobs are resumption
       secrets: stick-only, cleared by CLEAR HTTP CACHES below. The store is
       active only with the owned live-network transport; profile policy is
       applied below before the first network request. */
    (void) fetch_set_tls_session_store_path(process->storage.tls_sessions);
    browser->profile = tilefinch_view_open_profile(browser->view, NULL)
        ? tilefinch_view_settings(browser->view) : NULL;
    if (browser->profile == NULL) {
        printf("tilefinch-profile: allocation failed\n");
        return psp_startup_failure(
            "Profile allocation failed",
            "STARTUP FAILED: LOW MEMORY");
    }
    if (tilefinch_settings_load_without_content_blocker_sites(
            browser->profile, process->storage.profile))
        printf("tilefinch-profile: loaded\n");
    (void) tilefinch_view_use_image_preferences(browser->view);
    (void) psp_web_font_setting_boot(browser->profile, browser->view);
    (void) psp_failure_report_configure(
        tilefinch_settings_save_diagnostic_reports(browser->profile), false);
#ifdef TILEFINCH_PSP_VALIDATION_LOG
    /* Automated device runs must never enter Sony's modal OSK: it outlives a
       stopped test process on some firmware and poisons the next PSPLink
       launch. This is an in-memory harness override; shipping profiles and
       the profile file on host0 remain unchanged. */
    if (process->config.input_script[0] != '\0') {
        tilefinch_settings_set_text_entry_mode(
            browser->profile, BROWSER_TEXT_ENTRY_DANZEFF);
        printf("tilefinch-input-script: text-entry=danzeff\n");
    }
#endif
    bool tls_session_persistence =
        tilefinch_settings_tls_session_persistence(browser->profile);
    (void) fetch_set_tls_session_persistence_enabled(
        tls_session_persistence);
    bool custom_ca_bundle =
        tilefinch_settings_custom_ca_bundle(browser->profile);
    bool custom_ca_bundle_checked = false;
    bool custom_ca_bundle_active = false;
#ifdef TILEFINCH_PSP_LIVE_NETWORK
    custom_ca_bundle_checked = custom_ca_bundle
        && strcmp(process->config.trace, "none") == 0;
    if (custom_ca_bundle_checked) {
        /* No transport user exists yet (the transport starts in the
           interactive loop), so only a bad path refuses the pin. The pin
           makes the transport trust these validated bytes or the bundled
           roots configured above, never a later different file. */
        char custom_ca_path[TILEFINCH_INSTALL_PATH_LIMIT];
        TilefinchCaBundleSummary ca_summary = {0};
        const char *reason = "path";
        if (tilefinch_install_data_path(
                &process->install_paths, "custom-roots.pem",
                custom_ca_path, sizeof(custom_ca_path))) {
            if (!tilefinch_ca_bundle_validate_file(
                    custom_ca_path, TILEFINCH_CA_BUNDLE_MAX_BYTES,
                    &ca_summary))
                reason = tilefinch_ca_bundle_error_name(ca_summary.error);
            else if (!fetch_set_pinned_ca_bundle_path(
                         custom_ca_path, ca_summary.sha256))
                reason = "transport-refused";
            else
                custom_ca_bundle_active = true;
        }
        if (custom_ca_bundle_active) {
            printf("tilefinch-network: custom root bundle active certs=%zu "
                   "bytes=%zu\n",
                   ca_summary.cert_count, ca_summary.bytes);
        } else {
            printf("tilefinch-network: custom root bundle unavailable "
                   "reason=%s; using bundled roots\n", reason);
        }
    }
#endif
    BrowserGlyphLanguage ui_glyphs = psp_ui_language_glyphs(browser->profile);
    /* Native HOME needs only the UI language pack before its first frame.
       Page glyph packs and color emoji attach after interactive-ready (keeping
       page-before-interface priority whenever a non-Latin UI is active). */
    bool defer_page_glyphs = state->defer_non_home
        && ui_glyphs == BROWSER_GLYPH_LANGUAGE_EMBEDDED;
    BrowserGlyphLanguage boot_page_glyphs = defer_page_glyphs
        ? BROWSER_GLYPH_LANGUAGE_EMBEDDED
        : tilefinch_settings_glyph_language(browser->profile);
    bool boot_color_emoji = state->defer_non_home
        ? false
        : tilefinch_settings_color_emoji(browser->profile);
    if (!psp_glyph_component_session_attach_selected(
            browser->glyph_component_session, browser->budget,
            &process->install_paths, boot_page_glyphs,
            ui_glyphs, boot_color_emoji)) {
        printf("tilefinch-glyph-component: selected packs unavailable\n");
    }
    unsigned locale = tilefinch_settings_ui_language(browser->profile);
    if (psp_ui_language_font_available(browser))
        browser->ui_translation = tilefinch_ui_translation_load(browser->budget,
            &process->install_paths, locale);
    tilefinch_ui_translation_bind(browser->ui_translation);
    /* Do not enumerate optional packs during ordinary boot. Selected packs
       were verified above; the Options screen probes the rest on demand. */
    state->tls_session_persistence = tls_session_persistence;
    state->custom_ca_bundle = custom_ca_bundle;
    state->custom_ca_bundle_checked = custom_ca_bundle_checked;
    state->custom_ca_bundle_active = custom_ca_bundle_active;
    return psp_startup_failure(NULL, NULL);
}

static TILEFINCH_COLD_PATH ContentBlockerMode psp_boot_start_content_blocker(
    const PspProcessResources *process, PspBrowserResources *browser,
    size_t *requests_blocked_out)
{
    ContentBlockerMode content_blocker_mode = tilefinch_view_start_blocker(
        browser->view, process->storage.content_blocker);
    if (content_blocker_mode != tilefinch_settings_content_blocker_mode(browser->profile)) {
        printf(
            "tilefinch-content-blocker: custom list unavailable; "
            "using basic mode\n");
    }
    if (!tilefinch_view_sync_blocker_exceptions(browser->view)) {
        printf("tilefinch-content-blocker: allowlist unavailable\n");
    }
    ContentBlockerMetrics startup_blocker_metrics = {0};
    if (tilefinch_view_blocker_stats(browser->view, &startup_blocker_metrics)) {
        printf(
            "tilefinch-content-blocker: mode=%u rules=%zu allow-rules=%zu "
            "ignored=%zu allowed-sites=%zu retained=%zu\n",
            (unsigned) startup_blocker_metrics.mode,
            startup_blocker_metrics.rule_count,
            startup_blocker_metrics.allow_rule_count,
            startup_blocker_metrics.ignored_rule_count,
            startup_blocker_metrics.allowed_site_count,
            startup_blocker_metrics.retained_bytes);
    }
    if (requests_blocked_out != NULL)
        *requests_blocked_out = startup_blocker_metrics.requests_blocked;
    return content_blocker_mode;
}

static TILEFINCH_COLD_PATH void psp_boot_import_profile_blocker_allowlist(
    PspProcessResources *process, PspBrowserResources *browser,
    const char *current_url, ContentBlockerMode content_blocker_mode)
{
    TilefinchSettingsAllowlistImport startup_allowlist = {0};
    if (!tilefinch_settings_import_content_blocker_allowed_sites(
            browser->profile, process->storage.profile, &startup_allowlist))
        return;
    if (!tilefinch_view_sync_blocker_exceptions(browser->view)) {
        /* Keep the imported profile entries even if this session cannot
           allocate the engine-side exception table. A later unrelated
           profile save must never erase durable user state. */
        printf(
            "tilefinch-content-blocker: deferred allowlist retained; "
            "session apply refused\n");
        return;
    }
    const char *url = current_url != NULL ? current_url : "";
    process->presentation.ui.content_blocker_site_allowed =
        content_blocker_mode != CONTENT_BLOCKER_OFF
        && tilefinch_settings_content_blocker_site_allowed(
               browser->profile, url);
    if (url[0] != '\0') {
        (void) psp_set_presentation_css(
            browser->view, &process->presentation.ui, browser->profile, false,
            url, process->presentation.ui.page_font_percent, false);
    }
    printf(
        "tilefinch-content-blocker: deferred-sites=%zu "
        "duplicate=%zu ignored=%zu full=%s\n",
        startup_allowlist.added, startup_allowlist.duplicate,
        startup_allowlist.ignored,
        startup_allowlist.resident_full ? "yes" : "no");
}

TILEFINCH_COLD_PATH const char *psp_boot_sync_non_home_services(
    PspProcessResources *process, PspBrowserResources *browser,
    const char *startup_url, ContentBlockerMode content_blocker_mode)
{
    const char *youtube_login_notice = psp_app_youtube_login_boot(process, browser);
    psp_boot_import_profile_blocker_allowlist(
        process, browser, startup_url, content_blocker_mode);
    return youtube_login_notice;
}

/* Boot-only download recovery must not expand main when player-owned
   metadata changes the browser owner's layout. */
TILEFINCH_COLD_PATH bool psp_boot_resume_download(
    TilefinchSettings *profile, PspOfflineStore *store, PspUiState *ui)
{
    if (!tilefinch_settings_resume_offline_downloads(profile)
        || !offline_library_load(store->library)) return false;
    uint32_t resumed_id = 0;
    for (size_t index = 0; index < store->library->count; index++) {
        OfflineLibraryItem *item = &store->library->items[index];
        if (item->type == OFFLINE_ITEM_YOUTUBE
            && (item->state == OFFLINE_ITEM_PAUSED
                || item->state == OFFLINE_ITEM_QUEUED)
            && tilefinch_view_start_download(store->view, item->id)) {
            resumed_id = item->id;
            break;
        }
    }
    if (resumed_id != 0) {
        printf("tilefinch-offline: event=auto-resume id=%u\n", (unsigned) resumed_id);
        psp_ui_show_status(ui, "RESUMING SAVED VIDEO", 240);
        return true;
    }
    return false;
}

TILEFINCH_COLD_PATH bool psp_boot_run_deferred_services(
    PspProcessResources *process, PspBrowserResources *browser,
    PspInteractiveState *interactive, const char *current_url)
{
    if (process == NULL || browser == NULL || interactive == NULL
        || !interactive->deferred_boot_services_pending)
        return false;
    interactive->deferred_boot_services_pending = false;
    bool visual_changed = false;
    ContentBlockerMode mode = psp_boot_start_content_blocker(
        process, browser, NULL);
    process->presentation.ui.content_blocker_mode = (uint8_t) mode;
    psp_boot_import_profile_blocker_allowlist(
        process, browser, current_url, mode);
    if (psp_glyph_component_session_attach_deferred(
            browser->glyph_component_session, &process->install_paths,
            tilefinch_settings_glyph_language(browser->profile),
            tilefinch_settings_color_emoji(browser->profile))) {
        psp_ui_set_glyph_component(
            &process->presentation.ui,
            browser->glyph_component_session->installed_mask, 0,
            PSP_UI_GLYPH_COMPONENT_UNKNOWN, -1);
        (void) tilefinch_view_glyph_update(browser->view, TILEFINCH_GLYPH_ATTACH);
        visual_changed = true;
    }
    const char *youtube_login_notice = psp_app_youtube_login_boot(process, browser);
    if (youtube_login_notice != NULL) {
        psp_ui_show_status(&process->presentation.ui, youtube_login_notice, 360);
        visual_changed = true;
    }
    if (psp_boot_resume_download(
            browser->profile, &browser->offline_store,
            &process->presentation.ui)) {
        visual_changed = true;
    }
    return visual_changed;
}

TILEFINCH_COLD_PATH void psp_boot_apply_profile_policy(
    PspProcessResources *process, PspBrowserResources *browser,
    PspBootProfileState *state)
{
    bool javascript_enabled =
        tilefinch_settings_javascript_enabled(browser->profile);
    bool site_data_allowed =
        tilefinch_settings_site_data_allowed(browser->profile);
    tilefinch_view_allow_site_data(browser->view, site_data_allowed);
    psp_profile_store_init(&browser->profile_store, browser->profile, process->storage.profile);
    size_t startup_requests_blocked = 0;
    ContentBlockerMode content_blocker_mode = state->defer_non_home
        ? tilefinch_settings_content_blocker_mode(browser->profile)
        : psp_boot_start_content_blocker(
              process, browser, &startup_requests_blocked);
    unsigned persistent_cache_mb =
        tilefinch_settings_persistent_cache_mb(browser->profile);
    unsigned live_cache_kib =
        tilefinch_settings_live_cache_kib(browser->profile);
    process->persistent_site_data_available =
        strcmp(process->config.trace, "none") == 0;
    /* Before any localStorage snapshot loads, so a site kept on the
       Memory Stick is never overridden by it. */
    psp_app_site_storage_boot(process, browser);
    psp_app_script_cache_boot(process, browser);
    size_t live_cache_bytes = (size_t) live_cache_kib * KIB;
    bool live_cache_limit_set =
        tilefinch_view_cache_limit(browser->view, live_cache_bytes);
    if (!live_cache_limit_set) {
        printf("tilefinch-site-data: cache limit unavailable bytes=%zu\n",
               live_cache_bytes);
    }
    state->javascript_enabled = javascript_enabled;
    state->site_data_allowed = site_data_allowed;
    state->content_blocker_mode = content_blocker_mode;
    state->startup_requests_blocked = startup_requests_blocked;
    state->persistent_cache_mb = persistent_cache_mb;
    state->live_cache_kib = live_cache_kib;
    state->live_cache_limit_set = live_cache_limit_set;
}

TILEFINCH_COLD_PATH PspBootNavigation psp_boot_initial_navigation(
    PspProcessResources *process, PspBrowserResources *browser,
    PspEngineViews *engine_views, const char *startup_url,
    bool native_home_boot, bool restoring_last_page,
    const TilefinchRecoveryCheckpoint *startup_recovery, const char *argv0)
{
    psp_log_set_phase(PSP_LOG_PHASE_NAVIGATION);
    psp_log_checkpoint("initial-navigation-begin");
    psp_validation_cancel_after_ms = (unsigned) PSP_VALIDATION_KNOB(
        process->config.validation_cancel_after_ms);
    psp_validation_preview_scroll = (unsigned) PSP_VALIDATION_KNOB(
        process->config.validation_preview_scroll);
    __sync_synchronize();
    uint64_t load_started_us = (uint64_t) sceKernelGetSystemTimeWide();
    bool initial_load_stopped = false;
    PspProfilePageKind initial_profile_page =
        psp_profile_page_kind(startup_url);
    bool loaded;
    if (native_home_boot) {
        /* Native HOME does not wait on a document. The empty committed page
           gives shell, tab, and history code a valid engine shape while HOME
           owns the first visible frame. Nothing here touches the network. */
        loaded = tilefinch_view_start_empty(browser->view, TILEFINCH_HOMEPAGE_URL);
        if (loaded) {
            psp_home_sync_ui(&process->presentation.ui, &process->presentation.home_surface, browser->profile, NULL, false);
            psp_ui_show_home(&process->presentation.ui);
            /* The first HOME frame is the settled, ordinary surface. Do not
               spend ten uninterruptible full-screen presents on an entrance
               animation immediately before the input loop starts. */
            psp_present(engine_views->frame, &process->presentation.ui);
            PSP_BOOT_TIMING_MARK("native-home-presented");
        }
    } else if (initial_profile_page != PSP_PROFILE_PAGE_NONE) {
        loaded = psp_profile_open_page(
            browser, &process->presentation.ui, browser->profile,
            initial_profile_page);
    } else if (psp_offline_url(startup_url)) {
        PspOfflineRouteResult offline_result =
            psp_offline_store_handle_url(
                &browser->offline_store, browser->profile,
                startup_url,
                NULL, true);
        loaded = offline_result == PSP_OFFLINE_ROUTE_PAGE
            || offline_result == PSP_OFFLINE_ROUTE_STATE_CHANGED;
    } else {
        loaded = psp_run_initial_page_load(
            browser, &process->presentation.ui, engine_views->frame,
            startup_url, PSP_NAVIGATION_DOCUMENT_BYTES, PSP_NAVIGATION_TIMEOUT_MS, argv0,
            PSP_VALIDATION_KNOB(process->config.dump_frame == 2),
            &initial_load_stopped);
    }
    psp_validation_cancel_after_ms = 0;
    /* 1 is spent on the initial load; 2 (the journeys' reader) is for the
       loads the input script makes after it. */
    psp_validation_preview_scroll =
        PSP_VALIDATION_KNOB(psp_validation_preview_scroll == 2) ? 2u : 0u;
    __sync_synchronize();
    bool initial_download_offer = !loaded && psp_offline_store_open_startup_download(
        &browser->offline_store);
    if (initial_download_offer) loaded = true;
    bool initial_error_page = false;
    uint64_t load_elapsed_ms =
        ((uint64_t) sceKernelGetSystemTimeWide() - load_started_us) / 1000u;
    TilefinchLoadReport load;
    (void) tilefinch_view_load_report(browser->view, &load);
    printf("tilefinch-psp-script: load %s elapsed=%llums http=%ld "
           "server=\"%.32s\" mitigated=\"%.16s\" error=\"%.300s\" "
           "full-relayouts=%llu images=%zu/%zu stream=%zuB/%zu "
           "peak-buffer=%zu cancelled=%d truncated=%d system-free=%d "
           "system-largest=%d\n",
           loaded ? "ok" : "failed",
           (unsigned long long) load_elapsed_ms,
           load.http_status, load.server,
           load.cf_mitigated,
           initial_load_stopped ? "stopped by user"
                                : load.error,
           (unsigned long long) load.full_relayouts,
           load.images_loaded,
           load.images_discovered,
           load.bytes_received,
           load.chunks_received,
           load.peak_buffered_bytes,
           load.cancelled ? 1 : 0,
           load.truncated ? 1 : 0,
           sceKernelTotalFreeMemSize(), sceKernelMaxFreeMemSize());
    psp_log_checkpoint(
        loaded ? "initial-navigation-complete"
               : "initial-navigation-failed");
    if (!loaded && !initial_load_stopped) {
        (void) psp_write_navigation_failure_report(
            "initial-navigation", load.error, startup_url,
            browser->view);
    }
    psp_ui_set_loading(&process->presentation.ui, false, loaded ? 1000 : 0);
    if (loaded) {
        /* The restored page is opened from behind HOME on a native boot, so
           its scroll is applied when it arrives, not to the blank document
           standing in for "nothing open yet". */
        if (restoring_last_page && !native_home_boot
            && startup_recovery->scroll_y > 0) {
            bool changed;
            (void) tilefinch_view_request_scroll(browser->view, TILEFINCH_SCROLL_PIXELS,
                startup_recovery->scroll_y, &changed);
            psp_ui_show_status(&process->presentation.ui, "LAST PAGE RESTORED", 180);
        }
        psp_profile_record_current(
            browser->profile, &browser->profile_store, browser->view,
            (uint64_t) sceKernelGetSystemTimeWide());
        (void) tilefinch_view_checkpoint_recovery(
            browser->view, process->storage.recovery, (uint64_t) sceKernelGetSystemTimeWide());
    } else {
        if (restoring_last_page) {
            (void) tilefinch_view_clear_recovery(browser->view, process->storage.recovery);
            printf("tilefinch-recovery: failed page cleared\n");
        }
        static const char failure_html[] =
            "<!doctype html><meta name=viewport "
            "content=\"width=device-width,initial-scale=1\">"
            "<title>Page unavailable</title>"
            "<style>*{box-sizing:border-box}body{font:16px sans-serif;"
            "margin:0;padding:22px;background:#f4f7f7;color:#18202a}"
            ".card{max-width:420px;padding:20px;background:#fff;border:1px "
            "solid #d5dfe2;border-radius:12px}h1{font-size:25px;margin:0 0 "
            "8px}p{line-height:1.4;color:#52636c}.actions{display:flex;gap:"
            "9px;margin-top:16px}.action{padding:10px 14px;border-radius:8px;"
            "background:#123040;color:#fff;text-decoration:none}.primary{"
            "background:#34d3b0;color:#08211d}</style><div class=card>"
            "<h1>Page unavailable</h1><p>Tilefinch could not open this page."
            " Check the connection, try again, or return home.</p>"
            "<div class=actions><a autofocus class=\"action primary\" "
            "href=\"tilefinch://retry\">Try again</a><a class=action "
            "href=\"tilefinch://home\">Go home</a></div></div>";
        static const char stopped_html[] =
            "<!doctype html><meta name=viewport "
            "content=\"width=device-width,initial-scale=1\">"
            "<title>Page load stopped</title>"
            "<style>*{box-sizing:border-box}body{font:16px sans-serif;"
            "margin:0;padding:22px;background:#f4f7f7;color:#18202a}"
            ".card{padding:20px;background:#fff;border:1px solid #d5dfe2;"
            "border-radius:12px}h1{font-size:25px;margin:0 0 8px}p{color:"
            "#52636c}.action{display:inline-block;margin:12px 7px 0 0;"
            "padding:10px 14px;border-radius:8px;background:#34d3b0;color:"
            "#08211d;text-decoration:none}</style><div class=card>"
            "<h1>Loading stopped</h1><p>The page stayed unchanged. You can "
            "retry when ready or return home.</p><a autofocus class=action "
            "href=\"tilefinch://retry\">Try again</a><a class=action "
            "href=\"tilefinch://home\">Go home</a></div>";
        const char *fallback_html =
            initial_load_stopped ? stopped_html : failure_html;
        size_t fallback_length = initial_load_stopped
            ? sizeof(stopped_html) - 1u : sizeof(failure_html) - 1u;
        initial_error_page = tilefinch_view_commit_local_html(
            browser->view, startup_url, fallback_html, fallback_length, true, false)
            && tilefinch_view_refresh_page(browser->view, false);
        loaded = initial_error_page;
        if (initial_error_page) {
            (void) psp_engine_views_refresh(engine_views, browser->view);
            psp_ui_show_status(
                &process->presentation.ui, initial_load_stopped
                    ? "PAGE LOAD STOPPED"
                    : "PAGE FAILED - START OPENS ADDRESS",
                300);
        }
    }
    return (PspBootNavigation) {
        .loaded = loaded,
        .download_offer = initial_download_offer,
        .error_page = initial_error_page,
        .load_started_us = load_started_us
    };
}

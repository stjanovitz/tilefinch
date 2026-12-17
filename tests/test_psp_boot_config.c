#include "tilefinch/psp_boot_config.h"

/* The gate this file exercises is spelled in the decoder policy header,
   and so is the table the in-app picker may write from. Both have to
   agree. */
#include "../src/media_backend_psp_policy.h"
#include "../src/psp_boot_timing.h"

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "tilefinch/browser_engine.h"
#include "tilefinch/site_adapter.h"

#define CHECK(condition) do { \
    if (!(condition)) { \
        fprintf(stderr, "CHECK failed at %s:%d: %s\n", \
                __FILE__, __LINE__, #condition); \
        return 1; \
    } \
} while (0)

typedef struct {
    size_t calls;
    size_t line;
    char key[64];
} WarningCapture;

static void capture_warning(
    void *context, const char *path, size_t line, const char *key)
{
    (void) path;
    WarningCapture *capture = context;
    capture->calls++;
    capture->line = line;
    snprintf(capture->key, sizeof(capture->key), "%s", key);
}

static int test_linked_collections_selector(void)
{
    char path[] = "/tmp/tilefinch-boot-collections-XXXXXX";
    int descriptor = mkstemp(path);
    CHECK(descriptor >= 0 && close(descriptor) == 0);
    PspBootConfig config;
    psp_boot_config_defaults(&config);
    CHECK(config.validation_linked_collections == 0);
    for (long mask = 0; mask <= 3; mask++) {
        FILE *file = fopen(path, "wb");
        CHECK(file != NULL);
        CHECK(fprintf(file, "validation_linked_collections=%ld\n", mask) > 0);
        CHECK(fclose(file) == 0);
        CHECK(psp_boot_config_load(&config, path, NULL, NULL));
        CHECK(config.validation_linked_collections == mask);
        CHECK(psp_boot_config_validate(&config, NULL));
        CHECK(psp_boot_config_automated(&config) == (mask != 0));
        psp_boot_config_disable_automation(&config);
        CHECK(config.validation_linked_collections == 0);
    }
    FILE *file = fopen(path, "wb");
    CHECK(file != NULL);
    CHECK(fputs("validation_linked_collections=1junk\n", file) >= 0);
    CHECK(fclose(file) == 0);
    CHECK(!psp_boot_config_load(&config, path, NULL, NULL));
    CHECK(unlink(path) == 0);
    return 0;
}

static int test_first_audio_window_selector(void)
{
    PspBootConfig config;
    psp_boot_config_defaults(&config);
    CHECK(config.validation_media_full_audio_window == 1);
    CHECK(!psp_boot_config_automated(&config));

    char path[] = "/tmp/tilefinch-boot-audio-window-XXXXXX";
    int descriptor = mkstemp(path);
    CHECK(descriptor >= 0 && close(descriptor) == 0);
    for (long full = 0; full <= 1; full++) {
        FILE *file = fopen(path, "wb");
        CHECK(file != NULL);
        CHECK(fprintf(file, "validation_media_full_audio_window=%ld\n", full) > 0);
        CHECK(fclose(file) == 0);
        CHECK(psp_boot_config_load(&config, path, NULL, NULL));
        CHECK(config.validation_media_full_audio_window == full);
        CHECK(psp_boot_config_validate(&config, NULL));
        CHECK(psp_boot_config_automated(&config) == (full == 0));
        psp_boot_config_disable_automation(&config);
        CHECK(config.validation_media_full_audio_window == 1);
    }

    FILE *file = fopen(path, "wb");
    CHECK(file != NULL);
    CHECK(fputs("validation_media_full_audio_window=off\n", file) >= 0);
    CHECK(fclose(file) == 0);
    CHECK(!psp_boot_config_load(&config, path, NULL, NULL));
    CHECK(config.validation_media_full_audio_window == 1);
    CHECK(unlink(path) == 0);
    return 0;
}

static int test_game_audio_reference_selector(void)
{
    char path[] = "/tmp/tilefinch-boot-audio-slots-XXXXXX";
    int descriptor = mkstemp(path);
    CHECK(descriptor >= 0 && close(descriptor) == 0);
    PspBootConfig config;
    psp_boot_config_defaults(&config);
    CHECK(config.validation_game_audio_reference == 0);
    CHECK(psp_boot_config_load(&config, path, NULL, NULL));
    CHECK(config.validation_game_audio_reference == 0);

    for (long selected = 0; selected <= 1; selected++) {
        FILE *file = fopen(path, "wb");
        CHECK(file != NULL);
        CHECK(fprintf(file, "validation_game_audio_reference=%ld\n", selected) > 0);
        CHECK(fclose(file) == 0);
        config.validation_game_audio_reference = 1 - selected;
        WarningCapture warning = {0};
        CHECK(psp_boot_config_load(&config, path, capture_warning, &warning));
        CHECK(config.validation_game_audio_reference == selected && warning.calls == 0);
        CHECK(psp_boot_config_validate(&config, NULL));
    }

    static const char *const rejected[] = {
        "", "yes", "false", "2", "-1", "+1", "00", "01", "1.0", "0x1",
        "1junk", " 1", "1 ", "1\t", "1\rignored",
        "999999999999999999999999999999999999"
    };
    for (size_t at = 0; at < sizeof(rejected) / sizeof(rejected[0]); at++) {
        FILE *file = fopen(path, "wb");
        CHECK(file != NULL);
        CHECK(fprintf(file, "network_profile=2\nvalidation_game_audio_reference=%s\n",
                      rejected[at]) > 0);
        CHECK(fclose(file) == 0);
        PspBootConfig before = config;
        WarningCapture warning = {0};
        CHECK(!psp_boot_config_load(&config, path, capture_warning, &warning));
        CHECK(memcmp(&config, &before, sizeof(config)) == 0);
        CHECK(warning.calls == 1 && warning.line == 2);
        CHECK(strcmp(warning.key, "validation_game_audio_reference") == 0);
    }

    const char *invalid = NULL;
    config.validation_game_audio_reference = -1;
    CHECK(!psp_boot_config_validate(&config, &invalid));
    CHECK(strcmp(invalid, "validation_game_audio_reference") == 0);
    config.validation_game_audio_reference = 2;
    CHECK(!psp_boot_config_validate(&config, &invalid));
    CHECK(strcmp(invalid, "validation_game_audio_reference") == 0);
    config.validation_game_audio_reference = 0;
    config.validation_swdec_reference = 1536;
    CHECK(psp_boot_config_validate(&config, &invalid));
    config.validation_swdec_reference = 2047;
    CHECK(psp_boot_config_validate(&config, &invalid));
    config.validation_swdec_reference = 2048;
    CHECK(!psp_boot_config_validate(&config, &invalid));
    CHECK(strcmp(invalid, "validation_swdec_reference") == 0);
    config.validation_swdec_reference = 0;
    config.validation_playback_ab = 31;
    CHECK(psp_boot_config_validate(&config, &invalid));
    config.validation_playback_ab = 32;
    CHECK(!psp_boot_config_validate(&config, &invalid));
    CHECK(strcmp(invalid, "validation_playback_ab") == 0);
    config.validation_playback_ab = 0;
    config.validation_swdec_present = 3;
    CHECK(psp_boot_config_validate(&config, &invalid));
    config.validation_swdec_present = 4;
    CHECK(!psp_boot_config_validate(&config, &invalid));
    CHECK(strcmp(invalid, "validation_swdec_present") == 0);
    config.validation_swdec_present = 0;
    /* 1 pages down once at the first preview; 2 is the journeys' reader. */
    config.validation_preview_scroll = 2;
    CHECK(psp_boot_config_validate(&config, &invalid));
    config.validation_preview_scroll = 3;
    CHECK(!psp_boot_config_validate(&config, &invalid));
    CHECK(strcmp(invalid, "validation_preview_scroll") == 0);
    config.validation_preview_scroll = -1;
    CHECK(!psp_boot_config_validate(&config, &invalid));
    config.validation_preview_scroll = 0;

    /* Automation is any automation key away from its reset value: an input
       script counts as much as a trace replay (the missing-catalog offer
       is suppressed for both), and the defaults and a scrubbed
       configuration are not automated. */
    psp_boot_config_defaults(&config);
    CHECK(!psp_boot_config_automated(&config));
    snprintf(config.input_script, sizeof(config.input_script), "%s",
             "steps.txt");
    CHECK(psp_boot_config_automated(&config));
    psp_boot_config_disable_automation(&config);
    CHECK(!psp_boot_config_automated(&config));
    snprintf(config.trace, sizeof(config.trace), "%s", "replay");
    CHECK(psp_boot_config_automated(&config));

    /* This selector alone makes a copied boot file a validation configuration;
       shipping must clear both it and the validation landing URL. */
    psp_boot_config_defaults(&config);
    config.validation_game_audio_reference = 1;
    snprintf(config.url, sizeof(config.url), "%s", "https://audio-slots.test/");
    CHECK(!psp_boot_config_automation_requires_engine_first(&config));
    psp_boot_config_disable_automation(&config);
    CHECK(config.validation_game_audio_reference == 0);
    CHECK(strcmp(config.url, TILEFINCH_HOMEPAGE_URL) == 0);
    CHECK(psp_boot_config_validate(&config, NULL));

    /* Saving ordinary user settings cannot persist a diagnostic backend. */
    config.validation_game_audio_reference = 1;
    CHECK(psp_boot_config_write_overrides(
        &config, path, PSP_BOOT_CONFIG_KEYS_OVERRIDES));
    PspBootConfig saved;
    psp_boot_config_defaults(&saved);
    CHECK(psp_boot_config_load(&saved, path, NULL, NULL));
    CHECK(saved.validation_game_audio_reference == 0);
    FILE *file = fopen(path, "rb");
    CHECK(file != NULL);
    char line[1600];
    while (fgets(line, sizeof(line), file) != NULL)
        CHECK(strstr(line, "validation_game_audio_reference") == NULL);
    CHECK(!ferror(file) && fclose(file) == 0);
    char backup[sizeof(path) + 4u];
    CHECK(snprintf(backup, sizeof(backup), "%s.bak", path) > 0);
    CHECK(remove(path) == 0 && remove(backup) == 0);
    return 0;
}

static int test_app_heap_key(void)
{
    char path[] = "/tmp/tilefinch-boot-app-heap-XXXXXX";
    int descriptor = mkstemp(path);
    CHECK(descriptor >= 0 && close(descriptor) == 0);
    FILE *file = fopen(path, "wb");
    CHECK(file != NULL && fprintf(file, "app_heap_mb=11\n") > 0
          && fclose(file) == 0);
    PspBootConfig config;
    psp_boot_config_defaults(&config);
    CHECK(psp_boot_config_load(&config, path, NULL, NULL)
          && config.app_heap_mb == 11 && config.heap_mb == 5
          && psp_boot_config_validate(&config, NULL));
    CHECK(remove(path) == 0);
    return 0;
}

/* A boot.cfg that still carries one of the retired decoder A/B spellings
   must boot on the default wide program: no warning, no config-gate halt. */
static int test_retired_decoder_spellings_boot(void)
{
    static const char *const retired[] = {
        "wide-annexb", "boot4", "edram-real", "no-boot"
    };
    for (size_t i = 0; i < sizeof(retired) / sizeof(retired[0]); i++) {
        char path[] = "/tmp/tilefinch-boot-retired-XXXXXX";
        int descriptor = mkstemp(path);
        CHECK(descriptor >= 0 && close(descriptor) == 0);
        FILE *file = fopen(path, "wb");
        CHECK(file != NULL
              && fprintf(file, "experimental_wide_video=%s\n", retired[i]) > 0
              && fclose(file) == 0);
        PspBootConfig config;
        psp_boot_config_defaults(&config);
        WarningCapture warning = {0};
        const char *invalid = NULL;
        CHECK(psp_boot_config_load(&config, path, capture_warning, &warning));
        CHECK(warning.calls == 0);
        CHECK(psp_boot_config_validate(&config, &invalid));
        CHECK(psp_media_wide_program_configured(config.experimental_wide_video)
              == PSP_MEDIA_WIDE_PROGRAM_WIDE);
        CHECK(psp_media_wide_program_choice_index(config.experimental_wide_video)
              == (unsigned) PSP_MEDIA_WIDE_PROGRAM_WIDE);
        CHECK(remove(path) == 0);
    }
    return 0;
}

static int write_text(const char *path, const char *text)
{
    FILE *file = fopen(path, "wb");
    CHECK(file != NULL && fputs(text, file) >= 0 && fclose(file) == 0);
    return 0;
}

static int read_text(const char *path, char *out, size_t capacity)
{
    FILE *file = fopen(path, "rb");
    CHECK(file != NULL);
    size_t length = fread(out, 1, capacity - 1u, file);
    out[length] = '\0';
    CHECK(fclose(file) == 0);
    return 0;
}

/* file_kb=512, the default before memory-based script admission, becomes
   the current default once, with a comment recording it; any other value,
   a migrated file whose user set 512 again, a staged game's boot.cfg and a
   file whose total_mb cannot hold the new default are never touched. */
static int test_file_kb_migration(void)
{
    char path[] = "/tmp/tilefinch-boot-file-kb-XXXXXX";
    int descriptor = mkstemp(path);
    CHECK(descriptor >= 0 && close(descriptor) == 0);
    char text[4096], expected[512];
    long current = psp_boot_config_default_file_kb();
    CHECK(current == 4096);

    /* The old default migrates, other lines kept in place. */
    CHECK(write_text(path, "# comment\nnetwork_profile=2\nfile_kb=512\n"
                           "limit_mb=32\n") == 0);
    CHECK(psp_boot_config_migrate_file_kb(path)
          == PSP_BOOT_CONFIG_MIGRATION_DONE);
    CHECK(read_text(path, text, sizeof(text)) == 0);
    snprintf(expected, sizeof(expected),
             "# comment\nnetwork_profile=2\nfile_kb=%ld\nlimit_mb=32\n",
             current);
    CHECK(strncmp(text, expected, strlen(expected)) == 0);
    CHECK(strstr(text, PSP_BOOT_CONFIG_FILE_KB_MIGRATED_MARK "\n") != NULL);
    PspBootConfig config;
    psp_boot_config_defaults(&config);
    WarningCapture warnings = {0};
    const char *invalid = NULL;
    bool loaded = psp_boot_config_load(&config, path, capture_warning,
                                       &warnings);
    bool valid = psp_boot_config_validate(&config, &invalid);
    if (!loaded || !valid || warnings.calls != 0)
        fprintf(stderr, "migrated load=%d valid=%d invalid=%s warnings=%zu "
                "key=%s file_kb=%ld\n", loaded, valid,
                invalid == NULL ? "" : invalid, warnings.calls, warnings.key,
                config.file_kb);
    CHECK(loaded && config.file_kb == current && warnings.calls == 0
          && valid);

    /* Idempotent: a second run changes nothing. */
    char once[4096];
    snprintf(once, sizeof(once), "%s", text);
    CHECK(psp_boot_config_migrate_file_kb(path)
          == PSP_BOOT_CONFIG_MIGRATION_ALREADY);
    CHECK(read_text(path, text, sizeof(text)) == 0
          && strcmp(text, once) == 0);

    /* A user who sets 512 again after the migration keeps it. */
    snprintf(text, sizeof(text), "file_kb=512\n%s\n",
             PSP_BOOT_CONFIG_FILE_KB_MIGRATED_MARK);
    CHECK(write_text(path, text) == 0);
    CHECK(psp_boot_config_migrate_file_kb(path)
          == PSP_BOOT_CONFIG_MIGRATION_ALREADY);
    CHECK(read_text(path, expected, sizeof(expected)) == 0
          && strcmp(expected, text) == 0);

    /* Custom values, and lookalikes, are never touched. */
    static const char *const untouched[] = {
        "file_kb=384\n", "file_kb=1024\n", "file_kb=5120\n",
        "file_kb=512 \n", "#file_kb=512\n", "url=\n",
        /* The loader takes the last line: 768 is the effective value. */
        "file_kb=512\nfile_kb=768\n",
        /* total_mb=2 cannot hold a 4 MiB file; migrating would fail
           validation and halt the boot. */
        "total_mb=2\nfile_kb=512\n"
    };
    for (size_t i = 0; i < sizeof(untouched) / sizeof(untouched[0]); i++) {
        CHECK(write_text(path, untouched[i]) == 0);
        CHECK(psp_boot_config_migrate_file_kb(path)
              == PSP_BOOT_CONFIG_MIGRATION_NOT_NEEDED);
        CHECK(read_text(path, text, sizeof(text)) == 0
              && strcmp(text, untouched[i]) == 0);
    }

    /* CRLF files and files without a final newline keep their form. */
    CHECK(write_text(path, "url=\r\nfile_kb=512\r\n") == 0);
    CHECK(psp_boot_config_migrate_file_kb(path)
          == PSP_BOOT_CONFIG_MIGRATION_DONE);
    CHECK(read_text(path, text, sizeof(text)) == 0
          && strncmp(text, "url=\r\nfile_kb=4096\r\n", 20) == 0
          && strstr(text, PSP_BOOT_CONFIG_FILE_KB_MIGRATED_MARK "\r\n")
                 != NULL);
    CHECK(write_text(path, "file_kb=512") == 0);
    CHECK(psp_boot_config_migrate_file_kb(path)
          == PSP_BOOT_CONFIG_MIGRATION_DONE);
    psp_boot_config_defaults(&config);
    CHECK(psp_boot_config_load(&config, path, NULL, NULL)
          && config.file_kb == current);

    /* A boot.cfg that scripts/stage-psp-game.sh manages keeps its
       deliberate 512 KiB Game Profile ceiling. */
    char staged[sizeof(path) + 32u];
    snprintf(staged, sizeof(staged), "%s.tilefinch-game-stage", path);
    CHECK(write_text(staged, "name=treadline\n") == 0);
    CHECK(write_text(path, "file_kb=512\n") == 0);
    CHECK(psp_boot_config_migrate_file_kb(path)
          == PSP_BOOT_CONFIG_MIGRATION_NOT_NEEDED);
    CHECK(read_text(path, text, sizeof(text)) == 0
          && strcmp(text, "file_kb=512\n") == 0);
    CHECK(remove(staged) == 0);

    /* Single-pass load_migrated: migrates legacy file_kb=512 once and leaves
       already-migrated or non-512 files untouched without re-reading. */
    CHECK(write_text(path, "url=https://example.org/\nfile_kb=512\n") == 0);
    psp_boot_config_defaults(&config);
    PspBootConfigMigration migrated = PSP_BOOT_CONFIG_MIGRATION_FAILED;
    CHECK(psp_boot_config_load_migrated(&config, path, NULL, NULL, &migrated)
          && migrated == PSP_BOOT_CONFIG_MIGRATION_DONE
          && config.file_kb == current
          && strcmp(config.url, "https://example.org/") == 0);
    /* Second load sees the migrated mark and does not run migration again. */
    psp_boot_config_defaults(&config);
    migrated = PSP_BOOT_CONFIG_MIGRATION_FAILED;
    CHECK(psp_boot_config_load_migrated(&config, path, NULL, NULL, &migrated)
          && migrated == PSP_BOOT_CONFIG_MIGRATION_NOT_NEEDED
          && config.file_kb == current);
    /* Staged game file keeps file_kb=512 under load_migrated too. */
    CHECK(write_text(staged, "name=treadline\n") == 0);
    CHECK(write_text(path, "file_kb=512\n") == 0);
    psp_boot_config_defaults(&config);
    migrated = PSP_BOOT_CONFIG_MIGRATION_FAILED;
    CHECK(psp_boot_config_load_migrated(&config, path, NULL, NULL, &migrated)
          && migrated == PSP_BOOT_CONFIG_MIGRATION_NOT_NEEDED
          && config.file_kb == 512L);
    CHECK(remove(staged) == 0);

    /* No file (and no backup), nothing to do. */
    char backup[sizeof(path) + 8u];
    snprintf(backup, sizeof(backup), "%s.bak", path);
    (void) remove(backup);
    CHECK(remove(path) == 0);
    CHECK(psp_boot_config_migrate_file_kb(path)
          == PSP_BOOT_CONFIG_MIGRATION_NOT_NEEDED);
    psp_boot_config_defaults(&config);
    CHECK(!psp_boot_config_load_migrated(&config, path, NULL, NULL, &migrated)
          && migrated == PSP_BOOT_CONFIG_MIGRATION_NOT_NEEDED);
    return 0;
}

/* A hand-edited file's last line often has no newline. It is read like any
   other line; only a line too long for the reader rejects the file, and the
   warning callback says so. */
static int test_final_line_without_newline(void)
{
    char path[] = "/tmp/tilefinch-boot-final-line-XXXXXX";
    int descriptor = mkstemp(path);
    CHECK(descriptor >= 0 && close(descriptor) == 0);
    CHECK(write_text(path, "url=https://example.org/\nnetwork_profile=3") == 0);
    PspBootConfig config;
    psp_boot_config_defaults(&config);
    WarningCapture warning = {0};
    CHECK(psp_boot_config_load(&config, path, capture_warning, &warning));
    CHECK(config.network_profile == 3 && warning.calls == 0);
    CHECK(strcmp(config.url, "https://example.org/") == 0);
    /* The strict selector accepts its value at the end of the file too. */
    CHECK(write_text(path, "validation_game_audio_reference=1") == 0);
    CHECK(psp_boot_config_load(&config, path, capture_warning, &warning));
    CHECK(config.validation_game_audio_reference == 1 && warning.calls == 0);
    config.validation_game_audio_reference = 0;
    /* The heap-census key lives outside the struct (shipping layout is
       unchanged); a load sets it and disable_automation clears it. */
    CHECK(!psp_boot_config_validation_js_heap_detail());
    CHECK(write_text(path, "validation_js_heap_detail=1\n") == 0);
    CHECK(psp_boot_config_load(&config, path, capture_warning, &warning));
    CHECK(psp_boot_config_validation_js_heap_detail() && warning.calls == 0);
    psp_boot_config_disable_automation(&config);
    CHECK(!psp_boot_config_validation_js_heap_detail());
    /* So does the offline-harness preconnect switch: on unless a load says
       0, kept by a later file that omits it, restored by a rejected file,
       and back on once automation is disabled. */
    CHECK(!psp_boot_config_validation_preconnect_disabled());
    CHECK(write_text(path, "validation_preconnect=0\n") == 0);
    CHECK(psp_boot_config_load(&config, path, capture_warning, &warning));
    CHECK(psp_boot_config_validation_preconnect_disabled()
          && warning.calls == 0);
    CHECK(write_text(path, "network_profile=1\n") == 0);
    CHECK(psp_boot_config_load(&config, path, capture_warning, &warning));
    CHECK(psp_boot_config_validation_preconnect_disabled());
    psp_boot_config_disable_automation(&config);
    CHECK(!psp_boot_config_validation_preconnect_disabled());
    CHECK(write_text(path, "validation_preconnect=0\n"
                           "validation_game_audio_reference=2\n") == 0);
    CHECK(!psp_boot_config_load(&config, path, capture_warning, &warning));
    CHECK(!psp_boot_config_validation_preconnect_disabled());
    CHECK(!psp_boot_config_validation_keyboard_warmup_disabled());
    CHECK(write_text(path, "validation_keyboard_warmup=0\n") == 0
          && psp_boot_config_load(&config, path, capture_warning, &warning)
          && psp_boot_config_validation_keyboard_warmup_disabled());
    psp_boot_config_disable_automation(&config);
    CHECK(!psp_boot_config_validation_keyboard_warmup_disabled());
    /* And the style rule index's tree-group A/B switch. */
    warning = (WarningCapture) {0};
    CHECK(!psp_boot_config_validation_rule_tree_groups_disabled());
    CHECK(write_text(path, "validation_rule_tree_groups=0\n") == 0);
    CHECK(psp_boot_config_load(&config, path, capture_warning, &warning));
    CHECK(psp_boot_config_validation_rule_tree_groups_disabled()
          && warning.calls == 0);
    CHECK(write_text(path, "network_profile=1\n") == 0);
    CHECK(psp_boot_config_load(&config, path, capture_warning, &warning));
    CHECK(psp_boot_config_validation_rule_tree_groups_disabled());
    psp_boot_config_disable_automation(&config);
    CHECK(!psp_boot_config_validation_rule_tree_groups_disabled());
    CHECK(write_text(path, "validation_rule_tree_groups=0\n"
                           "validation_game_audio_reference=2\n") == 0);
    CHECK(!psp_boot_config_load(&config, path, capture_warning, &warning));
    CHECK(!psp_boot_config_validation_rule_tree_groups_disabled());
    /* And the navigation slice's parser-progress A/B switch. */
    warning = (WarningCapture) {0};
    CHECK(!psp_boot_config_validation_slice_parser_progress_disabled());
    CHECK(write_text(path, "validation_slice_parser_progress=0\n") == 0);
    CHECK(psp_boot_config_load(&config, path, capture_warning, &warning));
    CHECK(psp_boot_config_validation_slice_parser_progress_disabled()
          && warning.calls == 0);
    CHECK(write_text(path, "network_profile=1\n") == 0);
    CHECK(psp_boot_config_load(&config, path, capture_warning, &warning));
    CHECK(psp_boot_config_validation_slice_parser_progress_disabled());
    psp_boot_config_disable_automation(&config);
    CHECK(!psp_boot_config_validation_slice_parser_progress_disabled());
    CHECK(write_text(path, "validation_slice_parser_progress=0\n"
                           "validation_game_audio_reference=2\n") == 0);
    CHECK(!psp_boot_config_load(&config, path, capture_warning, &warning));
    CHECK(!psp_boot_config_validation_slice_parser_progress_disabled());
    warning = (WarningCapture) {0};
    psp_boot_config_defaults(&config);

    static char long_line[2048];
    memset(long_line, 'a', sizeof(long_line) - 1u);
    memcpy(long_line, "url=", 4u);
    long_line[sizeof(long_line) - 1u] = '\0';
    CHECK(write_text(path, long_line) == 0);
    PspBootConfig before = config;
    warning = (WarningCapture) {0};
    CHECK(!psp_boot_config_load(&config, path, capture_warning, &warning));
    CHECK(memcmp(&config, &before, sizeof(config)) == 0);
    CHECK(warning.calls == 1 && warning.line == 1);
    CHECK(remove(path) == 0);
    return 0;
}

/* An in-app save changes only the keys it sets. Every other line of the
   file, comments, unknown keys, CRLF endings and order, stays as it was. */
static int test_override_write_keeps_other_lines(void)
{
    char path[] = "/tmp/tilefinch-boot-keep-lines-XXXXXX";
    int descriptor = mkstemp(path);
    CHECK(descriptor >= 0 && close(descriptor) == 0);
    char backup[sizeof(path) + 8u];
    snprintf(backup, sizeof(backup), "%s.bak", path);
    char text[20u * 1024u];
    static const char hand_set[] =
        "# tuned by hand\n"
        "file_kb=1024\n"
        "network_profile=1\n"
        "module_cache_dir=ms0:/cache\r\n"
        "url=https://kept.test/\n";
    CHECK(write_text(path, hand_set) == 0);
    PspBootConfig config;
    psp_boot_config_defaults(&config);
    CHECK(psp_boot_config_load(&config, path, NULL, NULL));
    config.network_profile = 3;
    snprintf(config.url, sizeof(config.url), "https://not-set.test/");
    CHECK(psp_boot_config_write_overrides(
        &config, path, PSP_BOOT_CONFIG_KEY_NETWORK_PROFILE));
    CHECK(read_text(path, text, sizeof(text)) == 0);
    CHECK(strcmp(text,
                 "# tuned by hand\n"
                 "file_kb=1024\n"
                 "network_profile=3\n"
                 "module_cache_dir=ms0:/cache\r\n"
                 "url=https://kept.test/\n") == 0);
    PspBootConfig saved;
    psp_boot_config_defaults(&saved);
    CHECK(psp_boot_config_load(&saved, path, NULL, NULL));
    CHECK(saved.file_kb == 1024 && saved.network_profile == 3);
    CHECK(strcmp(saved.module_cache_dir, "ms0:/cache") == 0);
    CHECK(strcmp(saved.url, "https://kept.test/") == 0);
    /* The previous generation is the .bak, as before. */
    CHECK(read_text(backup, text, sizeof(text)) == 0
          && strcmp(text, hand_set) == 0);

    /* A key the file lacks is appended; a final line without a newline
       gets one first. */
    CHECK(write_text(path, "file_kb=1024") == 0);
    snprintf(config.developer_update_url, sizeof(config.developer_update_url),
             "https://dev.test/update.json");
    CHECK(psp_boot_config_write_overrides(
        &config, path, PSP_BOOT_CONFIG_KEY_DEVELOPER_UPDATE_URL));
    CHECK(read_text(path, text, sizeof(text)) == 0);
    CHECK(strcmp(text, "file_kb=1024\n"
                       "developer_update_url=https://dev.test/update.json\n")
          == 0);

    /* The loader takes the last of repeated lines, so that one changes. */
    CHECK(write_text(path, "network_profile=1\n#x\r\nnetwork_profile=2\r\n")
          == 0);
    CHECK(psp_boot_config_write_overrides(
        &config, path, PSP_BOOT_CONFIG_KEY_NETWORK_PROFILE));
    CHECK(read_text(path, text, sizeof(text)) == 0);
    CHECK(strcmp(text, "network_profile=1\n#x\r\nnetwork_profile=3\r\n") == 0);

    /* A file the loader rejects (and no loadable .bak) was not in effect:
       the save starts a fresh file with the keys it sets. */
    CHECK(remove(backup) == 0);
    CHECK(write_text(path, "validation_game_audio_reference=yes\n") == 0);
    CHECK(psp_boot_config_write_overrides(
        &config, path, PSP_BOOT_CONFIG_KEY_NETWORK_PROFILE));
    CHECK(read_text(path, text, sizeof(text)) == 0);
    CHECK(strcmp(text, "network_profile=3\n") == 0);

    /* A loadable file too large to edit is left alone and the save fails,
       rather than dropping what it could not read. */
    size_t length = 0;
    while (length + 32u < sizeof(text) - 1u) {
        memcpy(text + length, "# padding padding padding pad\n", 30u);
        length += 30u;
    }
    text[length] = '\0';
    CHECK(length > 16u * 1024u);
    CHECK(write_text(path, text) == 0);
    config.network_profile = 4;
    CHECK(!psp_boot_config_write_overrides(
        &config, path, PSP_BOOT_CONFIG_KEY_NETWORK_PROFILE));
    char unchanged[sizeof(text)];
    CHECK(read_text(path, unchanged, sizeof(unchanged)) == 0
          && strcmp(unchanged, text) == 0);
    char temporary[sizeof(path) + 8u];
    snprintf(temporary, sizeof(temporary), "%s.tmp", path);
    FILE *stranded = fopen(temporary, "rb");
    CHECK(stranded == NULL);
    CHECK(remove(path) == 0);
    (void) remove(backup);
    return 0;
}

/* Present, readable or not. */
static bool file_exists(const char *path)
{
    struct stat status;
    return stat(path, &status) == 0;
}

/* Only a file that is not there counts as absent. A boot file that exists
   but cannot be opened or read (on the PSP: a Memory Stick read error, or
   any open failure but "not found") may be the one in effect, so a save
   refuses instead of replacing it with only the saved key. Readable files
   the loader rejects keep starting from the .bak or a fresh file, which
   test_override_write_keeps_other_lines covers. */
static int test_override_write_refuses_unreadable(void)
{
    char path[] = "/tmp/tilefinch-boot-unreadable-XXXXXX";
    int descriptor = mkstemp(path);
    CHECK(descriptor >= 0 && close(descriptor) == 0);
    char backup[sizeof(path) + 8u];
    char temporary[sizeof(path) + 8u];
    snprintf(backup, sizeof(backup), "%s.bak", path);
    snprintf(temporary, sizeof(temporary), "%s.tmp", path);
    static const char hand_set[] =
        "# tuned by hand\n"
        "file_kb=1024\n"
        "app_heap_mb=12\n"
        "network_profile=1\n"
        "url=\n";
    char text[1024];
    PspBootConfig config;
    psp_boot_config_defaults(&config);
    config.network_profile = 3;

    /* Both absent: a first save creates the file. */
    CHECK(remove(path) == 0);
    CHECK(psp_boot_config_write_overrides(
        &config, path, PSP_BOOT_CONFIG_KEY_NETWORK_PROFILE));
    CHECK(read_text(path, text, sizeof(text)) == 0
          && strcmp(text, "network_profile=3\n") == 0);
    CHECK(!file_exists(backup) && !file_exists(temporary));

    /* Primary absent: the save edits the .bak the loader would read. */
    CHECK(rename(path, backup) == 0);
    config.network_profile = 4;
    CHECK(psp_boot_config_write_overrides(
        &config, path, PSP_BOOT_CONFIG_KEY_NETWORK_PROFILE));
    CHECK(read_text(path, text, sizeof(text)) == 0
          && strcmp(text, "network_profile=4\n") == 0);
    CHECK(remove(backup) == 0 || !file_exists(backup));

    /* chmod 0 does not stop root, so the unreadable cases need a user. */
    if (geteuid() != 0) {
        /* Present but unreadable, no .bak: refused, nothing written. */
        CHECK(write_text(path, hand_set) == 0);
        CHECK(chmod(path, 0) == 0);
        CHECK(!psp_boot_config_write_overrides(
            &config, path, PSP_BOOT_CONFIG_KEY_NETWORK_PROFILE));
        CHECK(chmod(path, 0644) == 0);
        CHECK(read_text(path, text, sizeof(text)) == 0
              && strcmp(text, hand_set) == 0);
        CHECK(!file_exists(backup) && !file_exists(temporary));

        /* Primary absent, unreadable .bak: refused, the .bak unchanged. */
        CHECK(rename(path, backup) == 0);
        CHECK(chmod(backup, 0) == 0);
        CHECK(!psp_boot_config_write_overrides(
            &config, path, PSP_BOOT_CONFIG_KEY_NETWORK_PROFILE));
        CHECK(!file_exists(path) && !file_exists(temporary));

        /* A rejected primary still falls back to the .bak, and an
           unreadable .bak refuses rather than starting a fresh file. */
        CHECK(write_text(path, "validation_game_audio_reference=yes\n") == 0);
        CHECK(!psp_boot_config_write_overrides(
            &config, path, PSP_BOOT_CONFIG_KEY_NETWORK_PROFILE));
        CHECK(read_text(path, text, sizeof(text)) == 0
              && strcmp(text, "validation_game_audio_reference=yes\n") == 0);
        CHECK(!file_exists(temporary));
        CHECK(chmod(backup, 0644) == 0);
        CHECK(read_text(backup, text, sizeof(text)) == 0
              && strcmp(text, hand_set) == 0);
    }
    (void) remove(path);
    (void) remove(backup);
    (void) remove(temporary);
    return 0;
}

/* The PSP app's boot.cfg defaults and the engine configuration the lab's
   --psp-profile realistic builds come from one set of constants. */
static int test_defaults_match_shared_app_profile(void)
{
    PspBootConfig boot;
    psp_boot_config_defaults(&boot);
    BrowserDeviceProfile device;
    browser_device_profile_psp3000(&device);
    BrowserConfig config;
    browser_config_init(&config, &device);
    CHECK(browser_config_apply_psp_app_defaults(&config));
    const size_t mib = 1024u * 1024u, kib = 1024u;
    CHECK((size_t) boot.limit_mb * mib == config.memory_limit);
    CHECK((size_t) boot.heap_mb * mib == config.javascript.heap_limit);
    CHECK((size_t) boot.app_heap_mb * mib
          == config.javascript.installed_app_heap_limit);
    CHECK((size_t) boot.count == config.javascript.maximum_scripts);
    CHECK((size_t) boot.total_mb * mib
          == config.javascript.maximum_total_bytes);
    CHECK((size_t) boot.file_kb * kib
          == config.javascript.maximum_file_bytes);
    CHECK((unsigned long) boot.script_timeout_ms
          == (unsigned long) config.javascript.runtime_timeout_ms);
    CHECK(boot.window_kb == (long) BROWSER_PSP_APP_SCRIPT_BOOT_WINDOW_KB);
    CHECK(boot.gc_growth_pct == (long) BROWSER_PSP_APP_GC_GROWTH_PERCENT);
    CHECK(strcmp(boot.profile, "realistic") == 0
          && config.javascript.execution_policy.dom_handle_slot_capacity
                 != 0);
    CHECK(config.resources.maximum_stylesheet_file_bytes == 768u * kib
          && config.maximum_document_bytes == 8u * mib
          && config.history_capacity == 4u);
    return 0;
}

/* Check the applied policy, not the spelling of its assignments. Strict
   mode must reset a previously selected shipping heap as well as a fresh
   embedder configuration. */
static int test_script_heap_profiles(void)
{
    const size_t mib = 1024u * 1024u;
    BrowserDeviceProfile device;
    browser_device_profile_psp3000(&device);
    BrowserConfig config;
    browser_config_init(&config, &device);
    CHECK(config.javascript.heap_limit == 4u * mib);
    CHECK(browser_config_apply_psp_memory_profile(
        &config, BROWSER_PSP_MEMORY_STRICT));
    CHECK(config.javascript.heap_limit == 4u * mib);
    CHECK(browser_config_apply_psp_memory_profile(
        &config, BROWSER_PSP_MEMORY_REALISTIC));
    CHECK(config.javascript.heap_limit
          == (size_t) BROWSER_PSP_APP_SCRIPT_HEAP_MB * mib);
    CHECK(browser_config_apply_psp_memory_profile(
        &config, BROWSER_PSP_MEMORY_STRICT));
    CHECK(config.javascript.heap_limit == 4u * mib);
    return 0;
}

int main(int argc, char **argv)
{
    if (argc == 4 && !strcmp(argv[1], "--restart-profile")) {
        PspBootConfig config; psp_boot_config_defaults(&config);
        CHECK(psp_boot_config_load(&config, argv[2], NULL, NULL));
        if (!strcmp(argv[3], "read")) {
            CHECK(config.network_profile == 7);
        } else {
            config.network_profile = 8;
            CHECK(!psp_boot_config_write_overrides(&config, argv[2], PSP_BOOT_CONFIG_KEY_NETWORK_PROFILE));
        }
        return 0;
    }
    char timing_argument[PSP_BOOT_TIMING_ARGUMENT_BYTES + 1u];
    PspBootHandoffTiming timing = {100u, 200u}, decoded = {0};
    psp_boot_timing_encode(timing_argument, timing);
    CHECK(strlen(timing_argument) + 1u == PSP_BOOT_TIMING_ARGUMENT_BYTES);
    CHECK(psp_boot_timing_decode(timing_argument, 300u, &decoded));
    CHECK(decoded.launcher_us == 100u && decoded.handoff_us == 200u);
    CHECK(!psp_boot_timing_decode(timing_argument, 199u, &decoded));
    CHECK(!psp_boot_timing_decode(timing_argument, UINT64_C(600000101), &decoded));
    for (size_t length = 0; length < PSP_BOOT_TIMING_ARGUMENT_BYTES - 1u; length++) {
        char *short_argument = malloc(length + 1u);
        CHECK(short_argument != NULL);
        memcpy(short_argument, timing_argument, length);
        short_argument[length] = '\0';
        CHECK(!psp_boot_timing_decode(short_argument, 300u, &decoded));
        free(short_argument);
    }
    for (size_t at = 0; at < PSP_BOOT_TIMING_ARGUMENT_BYTES - 1u; at++) {
        char saved = timing_argument[at];
        timing_argument[at] = '!';
        CHECK(!psp_boot_timing_decode(timing_argument, 300u, &decoded));
        timing_argument[at] = saved;
    }
    timing_argument[PSP_BOOT_TIMING_ARGUMENT_BYTES - 1u] = '0';
    timing_argument[PSP_BOOT_TIMING_ARGUMENT_BYTES] = '\0';
    CHECK(!psp_boot_timing_decode(timing_argument, 300u, &decoded));
    psp_boot_timing_encode(timing_argument, (PspBootHandoffTiming) {201u, 200u});
    CHECK(!psp_boot_timing_decode(timing_argument, 300u, &decoded));
    psp_boot_timing_encode(timing_argument,
        (PspBootHandoffTiming) {UINT64_MAX - 2u, UINT64_MAX - 1u});
    CHECK(psp_boot_timing_decode(timing_argument, UINT64_MAX, &decoded));
    psp_boot_timing_encode(timing_argument, (PspBootHandoffTiming) {0, 0});
    CHECK(!psp_boot_timing_decode(timing_argument, 0, &decoded));
    CHECK(!psp_boot_timing_decode(timing_argument, 300u, &decoded));
    CHECK(test_defaults_match_shared_app_profile() == 0);
    CHECK(test_script_heap_profiles() == 0);
    CHECK(test_game_audio_reference_selector() == 0);
    CHECK(test_linked_collections_selector() == 0);
    CHECK(test_first_audio_window_selector() == 0);
    CHECK(test_app_heap_key() == 0);
    CHECK(test_retired_decoder_spellings_boot() == 0);
    CHECK(test_file_kb_migration() == 0);
    CHECK(test_final_line_without_newline() == 0);
    CHECK(test_override_write_keeps_other_lines() == 0);
    CHECK(test_override_write_refuses_unreadable() == 0);
    PspBootConfig config;
    psp_boot_config_defaults(&config);
    CHECK(config.limit_mb == 32);
    CHECK(config.heap_mb == 5);
    CHECK(config.app_heap_mb == 9);
    CHECK(config.window_kb == 4096);
    CHECK(config.lazy_functions == -1);
    CHECK(config.page_task_yield == -1);
    CHECK(config.interface_snapshot == -1);
    CHECK(config.file_kb == 4096);
    CHECK(config.total_mb == 16);
    CHECK(config.css_width == 480);
    CHECK(config.network_profile == 1);
    CHECK(config.validation_media_stability_seconds == 120);
    CHECK(config.validation_js_profile == 1);
    CHECK(config.validation_game_audio_mute == 0);
    CHECK(config.validation_game_audio_reference == 0);
    CHECK(config.validation_js_outlier_us == 0);
    CHECK(config.validation_script_split == 2);
    CHECK(config.validation_execution_census == 0);
    CHECK(config.validation_gc_pacing == 1);
    CHECK(config.trace_ignore_request_body == 0);
    CHECK(config.trace_volatile_uuids == 0);
    CHECK(!psp_boot_config_automation_requires_engine_first(&config));
    snprintf(config.input_script, sizeof(config.input_script),
             "%s", "menu-tour.txt");
    config.interactive_validation_ticks = 720;
    config.validation_power_test_auto = 1;
    config.dump_frame = 2;
    CHECK(!psp_boot_config_automation_requires_engine_first(&config));
    config.validation_cancel_after_ms = 1;
    CHECK(psp_boot_config_automation_requires_engine_first(&config));
    config.validation_cancel_after_ms = 0;
    config.validation_media_play = 1;
    CHECK(psp_boot_config_automation_requires_engine_first(&config));
    config.validation_media_play = 0;
    config.validation_media_fixture_auto = 1;
    CHECK(psp_boot_config_automation_requires_engine_first(&config));
    config.validation_media_fixture_auto = 0;
    config.validation_raster_fixture_auto = 1;
    CHECK(psp_boot_config_automation_requires_engine_first(&config));
    config.validation_raster_fixture_auto = 0;
    config.validation_preview_scroll = 1;
    CHECK(psp_boot_config_automation_requires_engine_first(&config));
    /* The journeys' reader follows only loads under the input script. */
    config.validation_preview_scroll = 2;
    CHECK(!psp_boot_config_automation_requires_engine_first(&config));
    config.validation_preview_scroll = 0;
    config.input_script[0] = '\0';
    config.interactive_validation_ticks = 0;
    config.validation_power_test_auto = 0;
    config.dump_frame = 0;
    const char *invalid = NULL;
    CHECK(psp_boot_config_validate(&config, &invalid));
    /* The installed-app heap is bounded and must leave page memory. */
    config.app_heap_mb = 1;
    CHECK(!psp_boot_config_validate(&config, &invalid)
          && strcmp(invalid, "app_heap_mb") == 0);
    config.app_heap_mb = 17;
    CHECK(!psp_boot_config_validate(&config, &invalid)
          && strcmp(invalid, "app_heap_mb") == 0);
    config.app_heap_mb = 12;
    config.limit_mb = 12;
    CHECK(!psp_boot_config_validate(&config, &invalid)
          && strcmp(invalid, "app_heap_mb") == 0);
    config.limit_mb = 32;
    CHECK(psp_boot_config_validate(&config, &invalid));
    config.app_heap_mb = 9;
    /* Replay by response key is a flag: only 0 and 1 are accepted. */
    config.trace_keyed = 2;
    CHECK(!psp_boot_config_validate(&config, &invalid)
          && strcmp(invalid, "trace_keyed") == 0);
    config.trace_keyed = 1;
    CHECK(psp_boot_config_validate(&config, &invalid));
    config.trace_keyed = 0;
    config.lazy_functions = -2;
    CHECK(!psp_boot_config_validate(&config, &invalid)
          && strcmp(invalid, "lazy_functions") == 0);
    config.lazy_functions = 0;
    CHECK(psp_boot_config_validate(&config, &invalid));
    config.lazy_functions = -1;
    config.page_task_yield = 2;
    CHECK(!psp_boot_config_validate(&config, &invalid)
          && strcmp(invalid, "page_task_yield") == 0);
    config.page_task_yield = 0;
    CHECK(psp_boot_config_validate(&config, &invalid));
    config.page_task_yield = -1;
    config.interface_snapshot = 2;
    CHECK(!psp_boot_config_validate(&config, &invalid)
          && strcmp(invalid, "interface_snapshot") == 0);
    config.interface_snapshot = 0;
    CHECK(psp_boot_config_validate(&config, &invalid));
    config.interface_snapshot = -1;
    config.validation_js_profile = 2;
    CHECK(!psp_boot_config_validate(&config, &invalid)
          && strcmp(invalid, "validation_js_profile") == 0);
    config.validation_js_profile = 1;
    config.validation_game_audio_mute = 2;
    CHECK(!psp_boot_config_validate(&config, &invalid)
          && strcmp(invalid, "validation_game_audio_mute") == 0);
    config.validation_game_audio_mute = 0;
    CHECK(psp_boot_config_validate(&config, &invalid));
    config.validation_js_outlier_us = -1;
    CHECK(!psp_boot_config_validate(&config, &invalid)
          && strcmp(invalid, "validation_js_outlier_us") == 0);
    config.validation_js_outlier_us = 10000001;
    CHECK(!psp_boot_config_validate(&config, &invalid)
          && strcmp(invalid, "validation_js_outlier_us") == 0);
    config.validation_js_outlier_us = 500000;
    CHECK(psp_boot_config_validate(&config, &invalid));
    config.validation_script_split = 3;
    CHECK(!psp_boot_config_validate(&config, &invalid)
          && strcmp(invalid, "validation_script_split") == 0);
    config.validation_script_split = -1;
    CHECK(!psp_boot_config_validate(&config, &invalid)
          && strcmp(invalid, "validation_script_split") == 0);
    config.validation_script_split = 0;
    CHECK(psp_boot_config_validate(&config, &invalid));
    config.validation_script_split = 2;
    config.validation_execution_census = 3;
    CHECK(!psp_boot_config_validate(&config, &invalid)
          && strcmp(invalid, "validation_execution_census") == 0);
    config.validation_execution_census = 1;
    CHECK(psp_boot_config_validate(&config, &invalid));
    config.validation_execution_census = 2;
    CHECK(psp_boot_config_validate(&config, &invalid));
    config.validation_execution_census = 0;
    config.trace_ignore_request_body = 2;
    CHECK(!psp_boot_config_validate(&config, &invalid)
          && strcmp(invalid, "trace_ignore_request_body") == 0);
    config.trace_ignore_request_body = 0;
    CHECK(psp_boot_config_validate(&config, &invalid));
    config.trace_volatile_uuids = 2;
    CHECK(!psp_boot_config_validate(&config, &invalid)
          && strcmp(invalid, "trace_volatile_uuids") == 0);
    config.trace_volatile_uuids = 0;
    CHECK(psp_boot_config_validate(&config, &invalid));
    config.validation_gc_pacing = 2;
    CHECK(!psp_boot_config_validate(&config, &invalid)
          && strcmp(invalid, "validation_gc_pacing") == 0);
    config.validation_gc_pacing = 0;
    CHECK(psp_boot_config_validate(&config, &invalid));
    config.validation_gc_pacing = 1;
    config.trace_replay_pump_us = -1;
    CHECK(!psp_boot_config_validate(&config, &invalid)
          && strcmp(invalid, "trace_replay_pump_us") == 0);
    config.trace_replay_pump_us = 16667;
    CHECK(psp_boot_config_validate(&config, &invalid));
    config.trace_replay_pump_us = 0;

    /* Shipping builds must not inherit a device-test driver from a copied
       boot file. Production choices survive the scrub. */
    PspBootConfig shipping = config;
    snprintf(shipping.url, sizeof(shipping.url), "%s",
             "https://example.test/watch");
    snprintf(shipping.trace, sizeof(shipping.trace), "%s", "scenario.trace");
    shipping.trace_keyed = 1;
    snprintf(shipping.input_script, sizeof(shipping.input_script), "%s",
             "media-run.txt");
    snprintf(shipping.exit_to, sizeof(shipping.exit_to), "%s",
             "ms0:/PSP/GAME/PSPLINK/EBOOT.PBP");
    snprintf(shipping.developer_update_url,
             sizeof(shipping.developer_update_url), "%s",
             "https://updates.example.test/dev/update.tfum");
    shipping.ticks = 100;
    shipping.dump_frame = 1;
    shipping.exit_after_report = 1;
    shipping.interactive_validation_ticks = 100;
    shipping.validation_js_profile = 0;
    shipping.validation_game_audio_mute = 1;
    shipping.validation_game_audio_reference = 1;
    shipping.validation_script_split = 1;
    shipping.validation_execution_census = 1;
    shipping.trace_ignore_request_body = 1;
    shipping.trace_volatile_uuids = 1;
    shipping.validation_gc_pacing = 0;
    shipping.trace_replay_pump_us = 16667;
    shipping.validation_cancel_after_ms = 1;
    shipping.validation_preview_scroll = 1;
    shipping.validation_media_play = 1;
    shipping.validation_media_stability_auto = 1;
    shipping.validation_media_stability_seconds = 900;
    shipping.validation_media_lifecycle_auto = 1;
    shipping.validation_media_seek_permille = 333;
    shipping.validation_media_au_dump = 1;
    shipping.validation_media_fixture_auto = 1;
    shipping.validation_raster_fixture_auto = 1;
    shipping.validation_power_test_auto = 1;
    shipping.validation_ge_present_probe = 1;
    shipping.validation_js_bench = 2;
    snprintf(shipping.js_bench_only, sizeof(shipping.js_bench_only), "%s",
             "own_hot_int,binding_move_ref");
    snprintf(shipping.js_bench_dir, sizeof(shipping.js_bench_dir), "%s",
             "replay-trace");
    shipping.validation_csc_order_probe = 1;
    shipping.validation_latch_probe = 1;
    shipping.validation_swdec_audio_scan = 1;
    shipping.validation_swdec_reference = 1;
    shipping.validation_playback_ab = 3;
    shipping.validation_swdec_present = 1;
    shipping.validation_media_range_probe = 1;
    shipping.validation_update_auto = 1;
    snprintf(shipping.validation_update_url,
             sizeof(shipping.validation_update_url), "%s",
             "https://127.0.0.1/update.tfum");
    shipping.validation_media_refusal_reset = 1;
    shipping.validation_media_reset_mode = PSP_MEDIA_RESET_MODE_NO_TOUCH;
    snprintf(shipping.trace_capture, sizeof(shipping.trace_capture), "%s",
             "capture");
    psp_boot_config_disable_automation(&shipping);
    CHECK(shipping.trace_capture[0] == '\0');
    CHECK(strcmp(shipping.url, TILEFINCH_HOMEPAGE_URL) == 0);
    CHECK(strcmp(shipping.trace, "none") == 0 && shipping.trace_keyed == 0);
    CHECK(shipping.input_script[0] == '\0' && shipping.exit_to[0] == '\0');
    CHECK(shipping.ticks == 0 && shipping.dump_frame == 0);
    CHECK(shipping.exit_after_report == 0);
    CHECK(shipping.interactive_validation_ticks == 0);
    CHECK(shipping.validation_js_profile == 1);
    CHECK(shipping.validation_game_audio_mute == 0);
    CHECK(shipping.validation_game_audio_reference == 0);
    CHECK(shipping.validation_js_outlier_us == 0);
    CHECK(shipping.validation_script_split == 2);
    CHECK(shipping.validation_execution_census == 0);
    CHECK(shipping.trace_ignore_request_body == 0);
    CHECK(shipping.trace_volatile_uuids == 0);
    CHECK(shipping.validation_gc_pacing == 1);
    CHECK(shipping.trace_replay_pump_us == 0);
    CHECK(shipping.validation_cancel_after_ms == 0);
    CHECK(shipping.validation_preview_scroll == 0);
    CHECK(shipping.validation_media_play == 0);
    CHECK(shipping.validation_media_stability_auto == 0);
    CHECK(shipping.validation_media_stability_seconds == 120);
    CHECK(shipping.validation_media_lifecycle_auto == 0);
    CHECK(shipping.validation_media_seek_permille == 667);
    CHECK(shipping.validation_media_au_dump == 0);
    CHECK(shipping.validation_media_fixture_auto == 0);
    CHECK(shipping.validation_raster_fixture_auto == 0);
    CHECK(shipping.validation_power_test_auto == 0);
    CHECK(shipping.validation_ge_present_probe == 0);
    CHECK(shipping.validation_js_bench == 0);
    CHECK(shipping.js_bench_dir[0] == '\0');
    CHECK(shipping.js_bench_only[0] == '\0');
    CHECK(shipping.validation_csc_order_probe == 0);
    CHECK(shipping.validation_latch_probe == 0);
    CHECK(shipping.validation_swdec_audio_scan == 0);
    CHECK(shipping.validation_swdec_reference == 0);
    CHECK(shipping.validation_playback_ab == 0);
    CHECK(shipping.validation_swdec_present == 0);
    CHECK(shipping.validation_media_range_probe == 0);
    CHECK(shipping.validation_update_auto == 0);
    CHECK(shipping.validation_update_url[0] == '\0');
    CHECK(shipping.validation_media_refusal_reset == 1);
    CHECK(shipping.validation_media_reset_mode
          == PSP_MEDIA_RESET_MODE_NO_TOUCH);
    CHECK(strcmp(shipping.developer_update_url,
                 "https://updates.example.test/dev/update.tfum") == 0);

    config.validation_js_outlier_us = 0;
    PspBootConfig custom_home = config;
    snprintf(custom_home.url, sizeof(custom_home.url), "%s",
             "https://example.test/start");
    psp_boot_config_disable_automation(&custom_home);
    CHECK(strcmp(custom_home.url, "https://example.test/start") == 0);
    /* Any validation key the reset clears marks an automated run's file,
       the audio mute alone included. */
    PspBootConfig muted = config;
    snprintf(muted.url, sizeof(muted.url), "%s", "https://example.test/start");
    muted.validation_game_audio_mute = 1;
    psp_boot_config_disable_automation(&muted);
    CHECK(strcmp(muted.url, TILEFINCH_HOMEPAGE_URL) == 0
          && muted.validation_game_audio_mute == 0);

    char path[128];
    snprintf(path, sizeof(path), "/tmp/tilefinch-boot-config-%ld.cfg",
             (long) getpid());
    FILE *file = fopen(path, "wb");
    CHECK(file != NULL);
    CHECK(fputs(
        "limit=40\nnetwork_profile=2\n"
        "trace_keyed=1\n"
        "trace_ignore_request_body=1\n"
        "trace_volatile_uuids=1\n"
        "trace_replay_pump_us=16667\n"
        "trace_capture=youtube-bbb_1\n"
        "validation_media_fixture_auto=1\n"
        "validation_media_stability_seconds=900\n"
        "validation_raster_fixture_auto=1\n"
        "validation_ge_present_probe=1\n"
        "validation_js_bench=3\n"
        "js_bench_dir=replay-trace\n"
        "js_bench_only=own_hot_int,binding_move_ref\n"
        "validation_csc_order_probe=1\n"
        "validation_latch_probe=1\n"
        "validation_swdec_audio_scan=1\n"
        "validation_swdec_reference=1\n"
        "validation_playback_ab=1\n"
        "validation_swdec_present=2\n"
        "validation_media_range_probe=1\n"
        "validation_update_auto=1\n"
        "validation_js_profile=0\n"
        "validation_game_audio_mute=1\n"
        "validation_js_outlier_us=500000\n"
        "validation_script_split=1\n"
        "validation_update_url=https://127.0.0.1:8443/"
            "tilefinch-update-v1.tfum\n"
        "validation_media_lifecycle_auto=1\n"
        "validation_media_refusal_reset=1\n"
        "validation_media_reset_mode=2\n"
        "developer_update_url=https://192.0.2.1/beta/latest.tfum\n"
        "developer_package_url=https://1drv.ms/u/s!package-token\n"
        "mystery=1\n", file) >= 0);
    CHECK(fclose(file) == 0);

    WarningCapture warning = {0};
    CHECK(psp_boot_config_load(
        &config, path, capture_warning, &warning));
    CHECK(config.limit_mb == 40);
    CHECK(config.network_profile == 2);
    CHECK(config.trace_keyed == 1);
    CHECK(strcmp(config.trace_capture, "youtube-bbb_1") == 0);
    CHECK(config.validation_media_fixture_auto == 1);
    CHECK(config.validation_media_stability_seconds == 900);
    CHECK(config.validation_raster_fixture_auto == 1);
    /* The present probe draws its own pictures and needs no document, so
       unlike the other probes it must not force an engine-first boot. */
    CHECK(config.validation_ge_present_probe == 1);
    CHECK(config.validation_js_bench == 3);
    CHECK(strcmp(config.js_bench_dir, "replay-trace") == 0);
    CHECK(strcmp(config.js_bench_only, "own_hot_int,binding_move_ref") == 0);
    /* Same for the colour-order probe: it supplies its own picture from the
       embedded fixture and never navigates. */
    CHECK(config.validation_csc_order_probe == 1);
    CHECK(config.validation_latch_probe == 1);
    CHECK(config.validation_swdec_audio_scan == 1);
    CHECK(config.validation_swdec_reference == 1);
    CHECK(config.validation_playback_ab == 1);
    CHECK(config.validation_swdec_present == 2);
    /* The range probe resolves its own stream from `url` and never commits a
       document either, so it too leaves the shipping boot order alone. */
    CHECK(config.validation_media_range_probe == 1);
    CHECK(config.validation_update_auto == 1);
    CHECK(config.validation_js_profile == 0);
    CHECK(config.validation_game_audio_mute == 1);
    CHECK(config.validation_js_outlier_us == 500000);
    CHECK(config.validation_script_split == 1);
    CHECK(config.trace_ignore_request_body == 1);
    CHECK(config.trace_volatile_uuids == 1);
    CHECK(config.trace_replay_pump_us == 16667);
    CHECK(strcmp(config.validation_update_url,
                 "https://127.0.0.1:8443/tilefinch-update-v1.tfum") == 0);
    CHECK(config.validation_media_lifecycle_auto == 1);
    /* How a refused access unit is recovered. It changes only what happens
       after firmware has already refused something, so it commits no document
       and must not force an engine-first boot either. */
    CHECK(config.validation_media_refusal_reset == 1);
    /* And what a reposition does to the decoder object. Like the recovery
       itself it only changes what happens after a seek or a refusal has
       already occurred, so it commits no document either. */
    CHECK(config.validation_media_reset_mode
          == PSP_MEDIA_RESET_MODE_NO_TOUCH);
    CHECK(!psp_boot_config_automation_requires_engine_first(&config)
          || config.validation_media_fixture_auto != 0);
    CHECK(warning.calls == 1);
    CHECK(warning.line == 33);
    CHECK(strcmp(warning.key, "mystery") == 0);
    CHECK(strcmp(config.developer_update_url,
                 "https://192.0.2.1/beta/latest.tfum") == 0);
    CHECK(strcmp(config.developer_package_url,
                 "https://1drv.ms/u/s!package-token") == 0);
    CHECK(psp_boot_config_validate(&config, &invalid));
    /* A capture is a plain directory beside the EBOOT, never a path, and
       never recorded while a trace replays. */
    snprintf(config.trace_capture, sizeof(config.trace_capture), "%s",
             "../escape");
    CHECK(!psp_boot_config_validate(&config, &invalid));
    snprintf(config.trace_capture, sizeof(config.trace_capture), "%s",
             "capture");
    snprintf(config.trace, sizeof(config.trace), "%s", "replay-trace");
    CHECK(!psp_boot_config_validate(&config, &invalid));
    snprintf(config.trace, sizeof(config.trace), "%s", "none");
    CHECK(psp_boot_config_validate(&config, &invalid));

    config.validation_update_url[0] = '\0';
    CHECK(!psp_boot_config_validate(&config, &invalid));
    CHECK(strcmp(invalid, "validation_update_url") == 0);
    config.validation_update_auto = 0;
    CHECK(psp_boot_config_validate(&config, &invalid));
    snprintf(config.validation_update_url,
             sizeof(config.validation_update_url),
             "http://127.0.0.1:8443/tilefinch-update-v1.tfum");
    CHECK(!psp_boot_config_validate(&config, &invalid));
    CHECK(strcmp(invalid, "validation_update_url") == 0);
    snprintf(config.validation_update_url,
             sizeof(config.validation_update_url),
             "https://127.0.0.1:8443/tilefinch-update-v1.tfum");
    config.validation_update_auto = 1;
    CHECK(psp_boot_config_validate(&config, &invalid));

    config.limit_mb = 53;
    CHECK(!psp_boot_config_validate(&config, &invalid));
    CHECK(strcmp(invalid, "limit_mb") == 0);
    config.limit_mb = 40;

    /* A typo in the refusal-recovery knob must halt at the config gate rather
       than read as "off": the whole point of setting it is that the run knows
       which recovery it is measuring. */
    config.validation_media_refusal_reset = 2;
    CHECK(!psp_boot_config_validate(&config, &invalid));
    CHECK(strcmp(invalid, "validation_media_refusal_reset") == 0);
    config.validation_media_refusal_reset = 1;
    CHECK(psp_boot_config_validate(&config, &invalid));

    config.validation_media_lifecycle_auto = 2;
    CHECK(!psp_boot_config_validate(&config, &invalid));
    CHECK(strcmp(invalid, "validation_media_lifecycle_auto") == 0);
    config.validation_media_lifecycle_auto = 1;
    CHECK(psp_boot_config_validate(&config, &invalid));

    config.validation_media_stability_seconds = 9;
    CHECK(!psp_boot_config_validate(&config, &invalid));
    CHECK(strcmp(invalid, "validation_media_stability_seconds") == 0);
    config.validation_media_stability_seconds = 901;
    CHECK(!psp_boot_config_validate(&config, &invalid));
    CHECK(strcmp(invalid, "validation_media_stability_seconds") == 0);
    config.validation_media_stability_seconds = 120;
    CHECK(psp_boot_config_validate(&config, &invalid));

    /* Zero means an uninterrupted soak; 1..999 retain the two-seek harness. */
    config.validation_media_seek_permille = 0;
    CHECK(psp_boot_config_validate(&config, &invalid));
    config.validation_media_seek_permille = 1000;
    CHECK(!psp_boot_config_validate(&config, &invalid));
    CHECK(strcmp(invalid, "validation_media_seek_permille") == 0);
    config.validation_media_seek_permille = 50;
    CHECK(psp_boot_config_validate(&config, &invalid));

    /* Three shapes, and nothing outside them: a run has to know which
       reposition it is measuring. */
    config.validation_media_reset_mode = 3;
    CHECK(!psp_boot_config_validate(&config, &invalid));
    CHECK(strcmp(invalid, "validation_media_reset_mode") == 0);
    config.validation_media_reset_mode = -1;
    CHECK(!psp_boot_config_validate(&config, &invalid));
    CHECK(strcmp(invalid, "validation_media_reset_mode") == 0);
    config.validation_media_reset_mode = PSP_MEDIA_RESET_MODE_RECREATE;
    CHECK(psp_boot_config_validate(&config, &invalid));

    snprintf(config.developer_update_url,
             sizeof(config.developer_update_url),
             "https://user@example.test/update.tfum");
    CHECK(!psp_boot_config_validate(&config, &invalid));
    CHECK(strcmp(invalid, "developer_update_url") == 0);
    /* The developer channel is the unsigned one, so its endpoints must be
       https: over cleartext anything on the path can substitute the
       package and nothing downstream would verify it. */
    snprintf(config.developer_update_url,
             sizeof(config.developer_update_url),
             "http://updates.example.test/dev/update.tfum");
    CHECK(!psp_boot_config_validate(&config, &invalid));
    CHECK(strcmp(invalid, "developer_update_url") == 0);
    snprintf(config.developer_update_url,
             sizeof(config.developer_update_url),
             "https://updates.example.test/dev/update.tfum");
    snprintf(config.developer_package_url,
             sizeof(config.developer_package_url),
             "https://user@example.test/package.tfup");
    CHECK(!psp_boot_config_validate(&config, &invalid));
    CHECK(strcmp(invalid, "developer_package_url") == 0);
    snprintf(config.developer_package_url,
             sizeof(config.developer_package_url),
             "http://updates.example.test/dev/package.tfup");
    CHECK(!psp_boot_config_validate(&config, &invalid));
    CHECK(strcmp(invalid, "developer_package_url") == 0);
    snprintf(config.developer_package_url,
             sizeof(config.developer_package_url),
             "https://1drv.ms/u/s!package-token");

    /*
     * A boot configuration whose only fault is one of these two keys must
     * still boot. They are hand-edited on a Memory Stick and optional, and
     * a typo costs the user nothing but the Developer channel -- the same
     * thing an absent key costs -- so the drop pass clears them and leaves
     * the configuration valid. Every other key keeps halting.
     */
    PspBootConfig recoverable = config;
    snprintf(recoverable.developer_update_url,
             sizeof(recoverable.developer_update_url),
             "http://updates.example.test/dev/update.tfum");
    CHECK(!psp_boot_config_validate(&recoverable, &invalid));
    CHECK(psp_boot_config_drop_invalid_developer_urls(&recoverable)
          == PSP_BOOT_CONFIG_DROPPED_DEVELOPER_UPDATE_URL);
    CHECK(recoverable.developer_update_url[0] == '\0');
    /* A good package URL beside a bad metadata URL is left alone; it is
       simply unreachable while the channel is hidden. */
    CHECK(strcmp(recoverable.developer_package_url,
                 "https://1drv.ms/u/s!package-token") == 0);
    CHECK(psp_boot_config_validate(&recoverable, &invalid));

    /* Both keys at once, and the reverse pairing: a usable metadata URL
       with an unusable package URL keeps the channel and falls back to
       same-directory package lookup. */
    snprintf(recoverable.developer_update_url,
             sizeof(recoverable.developer_update_url),
             "https://updates.example.test/dev/update.tfum");
    snprintf(recoverable.developer_package_url,
             sizeof(recoverable.developer_package_url),
             "https://user@example.test/package.tfup");
    CHECK(psp_boot_config_drop_invalid_developer_urls(&recoverable)
          == PSP_BOOT_CONFIG_DROPPED_DEVELOPER_PACKAGE_URL);
    CHECK(recoverable.developer_package_url[0] == '\0');
    CHECK(strcmp(recoverable.developer_update_url,
                 "https://updates.example.test/dev/update.tfum") == 0);
    CHECK(psp_boot_config_validate(&recoverable, &invalid));

    /* Valid values survive the pass untouched, and nothing is reported. */
    CHECK(psp_boot_config_drop_invalid_developer_urls(&recoverable) == 0u);
    CHECK(strcmp(recoverable.developer_update_url,
                 "https://updates.example.test/dev/update.tfum") == 0);

    /* The pre-existing halting keys are deliberately not covered by it. */
    recoverable.limit_mb = 53;
    CHECK(psp_boot_config_drop_invalid_developer_urls(&recoverable) == 0u);
    CHECK(!psp_boot_config_validate(&recoverable, &invalid));
    CHECK(strcmp(invalid, "limit_mb") == 0);

    /* The decoder knob defaults to absent, accepts the documented spellings
       (and the retired A/B ones, read as the default; see
       test_retired_decoder_spellings_boot), and halts the boot on anything
       else. */
    CHECK(config.experimental_wide_video[0] == '\0');
    CHECK(psp_boot_config_validate(&config, &invalid));
    snprintf(config.experimental_wide_video,
             sizeof(config.experimental_wide_video), "off");
    CHECK(psp_boot_config_validate(&config, &invalid));
    snprintf(config.experimental_wide_video,
             sizeof(config.experimental_wide_video), "wide");
    CHECK(psp_boot_config_validate(&config, &invalid));
    static const char *const halting[] = {
        "annexb", "boot3", "Boot4", "edram", "noboot", "no-boot4"
    };
    for (size_t i = 0; i < sizeof(halting) / sizeof(halting[0]); i++) {
        snprintf(config.experimental_wide_video,
                 sizeof(config.experimental_wide_video), "%s", halting[i]);
        CHECK(!psp_boot_config_validate(&config, &invalid));
        CHECK(strcmp(invalid, "experimental_wide_video") == 0);
    }
    /* Every spelling the picker offers survives the gate and round-trips
       through the override writer below. */
    for (unsigned choice = 0;
         choice < PSP_MEDIA_WIDE_PROGRAM_CHOICE_COUNT; choice++) {
        snprintf(config.experimental_wide_video,
                 sizeof(config.experimental_wide_video), "%s",
                 psp_media_wide_program_choice(choice));
        CHECK(psp_boot_config_validate(&config, &invalid));
    }
    snprintf(config.experimental_wide_video,
             sizeof(config.experimental_wide_video), "wide");

    CHECK(psp_boot_config_write_overrides(
        &config, path, PSP_BOOT_CONFIG_KEYS_OVERRIDES));
    PspBootConfig saved;
    psp_boot_config_defaults(&saved);
    CHECK(psp_boot_config_load(&saved, path, NULL, NULL));
    CHECK(saved.network_profile == 2);
    CHECK(strcmp(saved.experimental_wide_video, "wide") == 0);
    CHECK(strcmp(saved.url, config.url) == 0);
    CHECK(strcmp(saved.developer_update_url,
                 config.developer_update_url) == 0);
    CHECK(strcmp(saved.developer_package_url,
                 config.developer_package_url) == 0);

    /* The overrides file must be replaceable without a remove/rename loss
       window on FAT. A rewrite rotates the previous generation to .bak, and
       load falls back to it if power is lost before the new primary lands. */
    char temporary[192], backup[192];
    snprintf(temporary, sizeof(temporary), "%s.tmp", path);
    snprintf(backup, sizeof(backup), "%s.bak", path);
    config.network_profile = 1;
    snprintf(config.url, sizeof(config.url), "https://replaced.test/");
    CHECK(psp_boot_config_write_overrides(
        &config, path,
        PSP_BOOT_CONFIG_KEY_NETWORK_PROFILE | PSP_BOOT_CONFIG_KEY_URL));
    psp_boot_config_defaults(&saved);
    CHECK(psp_boot_config_load(&saved, path, NULL, NULL));
    CHECK(saved.network_profile == 1);
    CHECK(strcmp(saved.url, "https://replaced.test/") == 0);
    CHECK(remove(path) == 0);
    psp_boot_config_defaults(&saved);
    CHECK(psp_boot_config_load(&saved, path, NULL, NULL));
    CHECK(saved.network_profile == 2);
    FILE *stranded = fopen(temporary, "rb");
    CHECK(stranded == NULL);
    CHECK(remove(backup) == 0);

    /* exit_to names the EBOOT this one hands the console back to, so the
       remote loop survives the browser exiting. It is a whole Memory Stick
       path rather than a leaf name, and it is read from a boot file like any
       other key. */
    char exit_path[192];
    snprintf(exit_path, sizeof(exit_path),
             "/tmp/tilefinch-boot-exit-%ld.cfg", (long) getpid());
    file = fopen(exit_path, "wb");
    CHECK(file != NULL);
    CHECK(fputs("exit_to=ms0:/PSP/GAME/PSPLINK/EBOOT.PBP\n", file) >= 0);
    CHECK(fclose(file) == 0);
    PspBootConfig handoff;
    psp_boot_config_defaults(&handoff);
    CHECK(handoff.exit_to[0] == '\0');
    CHECK(!psp_boot_config_drop_unusable_exit_to(&handoff));
    CHECK(psp_boot_config_load(&handoff, exit_path, NULL, NULL));
    CHECK(strcmp(handoff.exit_to, "ms0:/PSP/GAME/PSPLINK/EBOOT.PBP") == 0);
    CHECK(!psp_boot_config_drop_unusable_exit_to(&handoff));
    CHECK(psp_boot_config_validate(&handoff, &invalid));
    /* An in-app settings change rewrites the overrides file. A hand-added
       handoff has to survive that or the remote loop breaks the first time
       a developer touches a setting: the save keeps the line it does not
       set. */
    handoff.network_profile = 2;
    CHECK(psp_boot_config_write_overrides(
        &handoff, exit_path, PSP_BOOT_CONFIG_KEY_NETWORK_PROFILE));
    psp_boot_config_defaults(&saved);
    CHECK(psp_boot_config_load(&saved, exit_path, NULL, NULL));
    CHECK(strcmp(saved.exit_to, "ms0:/PSP/GAME/PSPLINK/EBOOT.PBP") == 0);
    snprintf(backup, sizeof(backup), "%s.bak", exit_path);
    CHECK(remove(backup) == 0);

    /*
     * A typo here costs a developer the handoff and nothing else, so an
     * unusable value is cleared and the boot continues. Halting on it would
     * cost a trip to the console for a key that only exists to save one.
     */
    static const char *const unusable[] = {
        "PSPLINK/EBOOT.PBP",
        "ms0:/PSP/GAME/../../EBOOT.PBP",
        "ms0:/PSP/GAME/PSPLINK/",
        "ms0:/PSP/GAME/PSPLINK/EBOOT.ELF",
        "http://example.test/EBOOT.PBP",
        "/EBOOT.PBP"
    };
    for (size_t i = 0; i < sizeof(unusable) / sizeof(unusable[0]); i++) {
        snprintf(handoff.exit_to, sizeof(handoff.exit_to), "%s",
                 unusable[i]);
        CHECK(psp_boot_config_drop_unusable_exit_to(&handoff));
        CHECK(handoff.exit_to[0] == '\0');
        CHECK(psp_boot_config_validate(&handoff, &invalid));
    }
    CHECK(remove(exit_path) == 0);

    puts("psp-boot-config-tests: all checks passed");
    return 0;
}

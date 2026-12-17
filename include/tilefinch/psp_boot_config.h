#ifndef TILEFINCH_PSP_BOOT_CONFIG_H
#define TILEFINCH_PSP_BOOT_CONFIG_H

#include <stdbool.h>
#include <stddef.h>

typedef struct {
    char url[512];
    char trace[256];
    /* Replay the trace by method and URL (the lab's response-keyed mode)
       instead of strictly in capture order, so a capture whose image and
       stylesheet requests race can be replayed deterministically. */
    long trace_keyed;
    /* Validation only: record every HTTP exchange into this directory
       beside the EBOOT (a --capture-http trace), so a live PSP session can
       become a journey trace with exactly the requests the PSP makes. */
    char trace_capture[64];
    /* Optional persistent module bytecode directory (empty: off) and
       whether it may be written, e.g. host0:/modcache for device tests
       that must not write the Memory Stick. */
    char module_cache_dir[128];
    long module_cache_write;
    long ticks;
    long tick_ms;
    long limit_mb;
    long heap_mb;
    /* QuickJS heap for installed apps opened from the offline library. */
    long app_heap_mb;
    long total_mb;
    long file_kb;
    long count;
    long window_kb;
    long gc_growth_pct;
    /* Page functions of at least this many source bytes compile on first
       call; 0 compiles eagerly, -1 keeps the engine default. */
    long lazy_functions;
    /* 1 lets a frame with page work already runnable yield 2 ms instead of
       waiting for vblank. Off by default (-1 or 0): on the device it
       starved lower-priority I/O threads (replay file reads 4.2 -> 13.7 s,
       first usable input +8 s in two of three runs) for ~0.5 s after the
       send. */
    long page_task_yield;
    /* 0 builds every page realm without the interface snapshot, so the
       browser's own script reads the built-ins as the page left them; 1
       or -1 (unset) keeps it. For comparing the two on one binary. */
    long interface_snapshot;
    long script_timeout_ms;
    long css_width;
    long css_height;
    long network_profile;
    long dump_frame;
    long exit_after_report;
    long interactive_validation_ticks;
    /* Validation only: keep the existing JS sampler enabled by default.
       Set to 0 for a same-binary profiler-off device comparison. */
    long validation_js_profile;
    /* Validation only: silence game PCM after mixing, not its CPU work. */
    long validation_game_audio_mute;
    /* Trusted validation boot only: 1 selects the JS Web Audio reference
       instead of the native audio slots (as shipped) before realm creation.
       Exactly 0 or 1; default 0, scrubbed and never persisted. */
    long validation_game_audio_reference;
    /* Validation only: report promise jobs at or above this duration in
       microseconds. Zero leaves the extra per-job accounting disabled. */
    long validation_js_outlier_us;
    /* Validation only: the script split (script_split.h). 2 (default)
       times the bridge kinds and samples JS at VM polls; 1 times the kinds
       without the poll sample; 0 turns it off. For a same-binary check of
       what the split's own instrumentation costs. */
    long validation_script_split;
    /* Validation only: 0 restores the JS collection pacing from before
       amortized near-limit pacing (TILEFINCH_JS_GC_PACING=0), for a
       same-binary A/B; 1 (default) is the shipping pacing. */
    long validation_gc_pacing;
    /* Validation only: restore linked storage for strong (bit 0) or
       weak (bit 1) collections. Zero uses both shipping defaults. */
    long validation_linked_collections;
    long validation_execution_census;
    /* Validation only: replay recorded POSTs without matching their bodies
       (pages mint fresh tokens into them), as the host lab's
       TILEFINCH_REPLAY_IGNORE_REQUEST_BODY does. */
    long trace_ignore_request_body;
    /* Validation only: treat client-minted UUIDs as volatile in replay --
       a UUID-shaped query value matches any UUID and the served response
       echoes the live request's UUIDs -- as the host lab's
       TILEFINCH_REPLAY_VOLATILE_UUIDS does. */
    long trace_volatile_uuids;
    /* Validation only: hold each replayed response for its recorded pumps
       times this many microseconds of wall time rather than for that many
       pumps (0: pumps), as the host lab's TILEFINCH_REPLAY_PUMP_US does. A
       loop change that pumps more often then cannot make the recorded
       network answer sooner. */
    long trace_replay_pump_us;
    long validation_cancel_after_ms;
    long validation_preview_scroll;
    long validation_media_play;
    long validation_media_stability_auto;
    /* Explicit soak duration. The ordinary validation default remains two
       minutes; long device gates opt in up to fifteen minutes. */
    long validation_media_stability_seconds;
    /* Validation-only logical lifecycle cycle during the media soak. This
       drives the production quiesce/recover state machine without requesting
       physical firmware sleep, which cannot be auto-woken from user mode. */
    long validation_media_lifecycle_auto;
    /*
     * Where the stability soak's forward seek lands, in permille of the
     * stream's duration. 667 is the two-thirds the fraction was hardcoded to.
     *
     * It is configurable because it is the one variable that separates the two
     * stories about the hang at ~167s: a seek to 667 lands just before it and
     * dies there, while a seek to 333 reaches the same content by playing
     * continuously into it. Same content, different decoder state.
     */
    long validation_media_seek_permille;
    /*
     * Record every video access unit submitted from the seek's decoder reset
     * onward to ms0:/PSP/GAME/tilefinch/au-dump.bin, so a hang collects the
     * byte sequence that produced it without needing another instrumented
     * cycle. Bounded and truncated per run; see psp_media_au_dump_record.
     */
    long validation_media_au_dump;
    /*
     * How a refused access unit is recovered: 0 skips it and keeps decoding,
     * which is what shipping does; 1 resets the decoder, reprimes it, and
     * resumes from the next keyframe.
     *
     * It is a knob because it is the discriminating experiment for the hang
     * that follows the soak's forward seek. Three consecutive device runs put
     * an event=au-refused within ten to seventeen log lines of a Media Engine
     * call that never returned, and the victim call differed across them --
     * twice video, once audio -- so the damage is in shared engine state
     * rather than in one codec. Skipping keeps decoding against whatever the
     * refusal left behind; resetting throws that state away. If the soak
     * survives its two minutes with this set, the skip was the damage.
     *
     * Default 0: shipping behaviour is unchanged until the device says
     * otherwise.
     */
    long validation_media_refusal_reset;
    /*
     * What a reposition -- a seek, or a refusal recovery -- does to the sceMpeg
     * decoder. One key rather than a flag per shape, because the three are
     * alternatives and a run picks exactly one:
     *
     *   0  flush and reprime in place (sceMpegAvcDecodeFlush + sceMpegInitAu).
     *      Today's shipping behaviour and the default.
     *   1  delete the decoder object and build a new one out of the same
     *      buffers, which is the sequence an open performs.
     *   2  do not touch the decoder at all -- no flush, no re-init, no
     *      rebuild. The demuxer lands on a keyframe and decoding continues
     *      with the parameter sets firmware already holds.
     *
     * Mode 2 is the reference's shape, and it is the reason this is a knob at
     * all. PMPlayer Advance -- the hardware-proven raw-NAL player this bridge
     * follows -- issues zero sceMpeg calls on a seek, calls sceMpegInitAu
     * exactly once per file, and has no sceMpegAvcDecodeFlush anywhere in its
     * source. Meanwhile four device soaks have put every Media Engine wedge
     * four to six seconds after one of our resets, while the first prime of a
     * session has never produced one. So the two calls mode 0 makes are
     * precisely the two the reference never makes, and mode 2 removes them.
     */
    long validation_media_reset_mode;
    long validation_media_fixture_auto;
    long validation_raster_fixture_auto;
    long validation_power_test_auto;
    /*
     * Draw synthetic frames through the graphics-engine presenter and check
     * the pixels, then exit. It exists because nothing else can reach that
     * draw off-device: the emulator has no raw-NAL decoder, so no decoded
     * picture is ever produced and the presenter is never called.
     */
    long validation_ge_present_probe;
    /* Run the JavaScript engine micro-benchmark (src/js_bench.c) before
       the first frame, at this iteration scale (0 = one iteration per
       kernel), then continue booting normally. `js_bench_dir` names an
       HTTP trace directory beside the EBOOT whose JavaScript records are
       compiled; empty means the replay trace when one is configured. */
    long validation_js_bench;
    char js_bench_dir[128];
    /* Validation-only comma-separated kernel filter; empty runs all. */
    char js_bench_only[256];
    /*
     * Decode one picture from the embedded fixture, then re-run the firmware
     * colour conversion over that same picture with a short list of candidate
     * mode words and print what each one wrote. It answers the one question
     * the present probe left open -- whether the surface's byte order can be
     * made the one the graphics engine reads -- and it is device-only, because
     * no emulator has the raw-NAL decoder that produces the picture.
     */
    long validation_csc_order_probe;
    /* Invasive full-surface hashes around every scanout latch. Off unless a
       flicker investigation explicitly opts in. */
    long validation_latch_probe;
    /* Software-decoded audio: scan every played block for its peak level
       (silent blocks, loudness per second). Exactly 0 or 1, default 0 so
       timing runs leave the audio thread's work as shipped. */
    long validation_swdec_audio_scan;
    /* Software decoder, validation components only: a mask of reference
       paths the add-on keeps beside its current ones, for same-binary
       device A/B runs (TILEFINCH_SWDEC_VALIDATION_*: 1 = motion
       compensation before the shared-pass versions, 2 = every macroblock
       on the generic reconstruction path, 4 = fixed edge-emulation
       regions, 8 = whole-cache jobs, 16 = one chroma plane per call,
       32 = no-op prefetch calls, 64 = chroma prediction in reconstruction
       instead of the Media Engine, 128 = the chroma qualification replay).
       Browser-only bits: 256 = legacy block audio clock, 512 = legacy
       presentation scheduling, 1024 = at most nine picture slots for
       capacity-matched comparisons. 0..2047, default 0 (shipping). */
    long validation_swdec_reference;
    /* Playback A/B, validation builds only (a bit mask): 1 decodes
       software video at fixed full quality (no adaptive reduced decoding),
       so runs compare identical work; 2 keeps refreshing the page chrome
       state every frame while a player covers the page (the behaviour
       before it was deferred); 4 lets the software picture ring take slots
       above 0x0A000000 once the low blocks run out (main-CPU conversion
       and scaling for those, as before); 8 makes the reduced quality
       rungs drop non-reference pictures as before, instead of only
       skipping their deblocking; 16 retains the old software-video pacing
       and one-frame-ahead non-reference discard rule. 0..31, default 0. */
    long validation_playback_ab;
    /* How the browser presents software-decoded 16-bit pictures, for
       same-binary device A/B runs: 0 the graphics engine, sliced and
       collected just before the latch (shipping); 1 the software scaler;
       2 the engine with one sprite per quad; 3 the engine synced straight
       after the submit (the reverted placement). 0..3, default 0. */
    long validation_swdec_present;
    /*
     * Resolve `url`, open both bounded range sources, and read samples far
     * enough to cross fragment boundaries -- with no decoder behind them.
     * The transport half of a playback session, on its own, so a range or
     * fragment-window regression can be seen without the firmware decoder
     * that only real hardware has. It needs the network, so it is a manual or
     * nightly run rather than a gate.
     */
    long validation_media_range_probe;
    /* Validation only: 1 (default) uses 256 KiB; 0 opts into 64 KiB for split audio. */
    long validation_media_full_audio_window;
    /*
     * Validation-only signed-update transaction. Ordinary PSP builds parse
     * these fields so one staged tree can boot after the trial handoff, but
     * the driver which consumes them is compiled only with
     * TILEFINCH_PSP_VALIDATION_LOG. The endpoint therefore cannot override
     * Stable in a shipping EBOOT.
     */
    long validation_update_auto;
    char validation_update_url[768];
    char profile[16];
    /*
     * Optional public/no-credentials developer metadata endpoint. Merely
     * configuring it does not select it; the user must also choose Developer
     * in Experimental options. Developer payloads are unsigned but retain
     * bounded package and per-file digest verification plus A/B rollback.
     */
    char developer_update_url[768];
    /* Optional direct TFUP/package endpoint. This is useful for hosts such
       as OneDrive where two public share links are unrelated. Empty keeps
       the historical same-directory package resolution. */
    char developer_package_url[768];
    /*
     * Historically named decoder override. Empty is the shipping wide
     * program after its PSP-3000 promotion gate; explicit "off" selects the
     * 240p compatibility program. The retired A/B spellings (wide-annexb,
     * boot4, edram-real, no-boot) read as the default; any other value
     * fails validation.
     */
    char experimental_wide_video[16];
    /* Names a scripted-input file beside the EBOOT. The input source is
       automation only: it must not change the splash, boot order, or initial
       surface that the same configuration would use on a real PSP. */
    char input_script[64];
    /*
     * Names an EBOOT.PBP to hand control to when this one exits, so a
     * hands-free device run can return to whatever launched it -- PSPLink
     * -- instead of dropping to the XMB and stranding the remote loop.
     * Empty is the shipping state and exits as it always did. Unlike
     * input_script this is a whole Memory Stick path, because the target
     * lives wherever its own installer put it.
     */
    char exit_to[128];
} PspBootConfig;

typedef void (*PspBootConfigWarning)(
    void *context, const char *path, size_t line_number, const char *key);

void psp_boot_config_defaults(PspBootConfig *config);

/*
 * Remove every driver that exists only to automate emulator/device runs.
 * Shipping builds call this after reading boot files, so a validation
 * boot.cfg copied beside an ordinary EBOOT cannot silently take ownership of
 * navigation or controller input. A start URL remains a normal user choice
 * when it appears alone; when an automation driver is present, its coupled
 * target URL is reset to native HOME as part of the same scrub. Production
 * decoder policy remains untouched.
 *
 * Validation builds also use it when a person presses a physical button
 * during a scripted run: that press is an intentional handoff from the
 * harness to the controller, not another input source to merge with it.
 */
void psp_boot_config_disable_automation(PspBootConfig *config);
/* True when any key psp_boot_config_disable_automation resets is away from
   its reset value: a trace replay or capture, an input script, ticks, a
   validation probe. Always false in a shipping EBOOT once boot has
   disabled automation. */
bool psp_boot_config_automated(const PspBootConfig *config);

bool psp_boot_config_load(
    PspBootConfig *config, const char *path,
    PspBootConfigWarning warning, void *warning_context);

/* The keys an in-app settings save may write. */
#define PSP_BOOT_CONFIG_KEY_URL 0x01u
#define PSP_BOOT_CONFIG_KEY_NETWORK_PROFILE 0x02u
#define PSP_BOOT_CONFIG_KEY_DEVELOPER_UPDATE_URL 0x04u
#define PSP_BOOT_CONFIG_KEY_DEVELOPER_PACKAGE_URL 0x08u
#define PSP_BOOT_CONFIG_KEY_EXPERIMENTAL_WIDE_VIDEO 0x10u
#define PSP_BOOT_CONFIG_KEY_EXIT_TO 0x20u
#define PSP_BOOT_CONFIG_KEYS_OVERRIDES 0x3fu
/*
 * Write the KEYS (PSP_BOOT_CONFIG_KEY_*) of CONFIG into the boot file PATH,
 * editing it: the last line of each key is replaced, a key the file lacks
 * is appended, and every other line (comments, unknown and hand-set keys,
 * CRLF endings, order) is kept byte for byte. The edit starts from the file
 * the loader reads: PATH, else PATH.bak, else nothing when neither loads
 * (each not found, or read but rejected by the loader). The result is
 * written to PATH.tmp and replaces PATH, the previous file kept as PATH.bak.
 * False, with nothing written, when PATH or the PATH.bak it falls back to
 * exists but cannot be read (any open failure other than not found, or a
 * read error), when a loadable file is too large to edit (16 KiB), or when
 * any write fails.
 */
bool psp_boot_config_write_overrides(
    const PspBootConfig *config, const char *path, unsigned keys);

bool psp_boot_config_validate(
    const PspBootConfig *config, const char **invalid_field);

/*
 * One-time migration of the per-script source ceiling. Before memory-based
 * script admission the shipped boot.cfg said file_kb=512; that value now
 * refuses the app bundles of many sites. When the file's effective file_kb
 * line is exactly the old default (`file_kb=512`), it becomes the current
 * default and the file records the migration with the comment line
 * PSP_BOOT_CONFIG_FILE_KB_MIGRATED_MARK (a comment, so every build, older
 * slots included, reads the file as before). A file that carries the mark,
 * any other file_kb value, a file managed by scripts/stage-psp-game.sh (a
 * `PATH.tilefinch-game-stage` sibling), or a file whose total_mb would not
 * admit the new default is left untouched. Rewrites are atomic like
 * psp_boot_config_write_overrides (PATH.tmp, PATH.bak).
 */
#define PSP_BOOT_CONFIG_OLD_DEFAULT_FILE_KB 512L
#define PSP_BOOT_CONFIG_FILE_KB_MIGRATED_MARK "#file_kb-migrated-from=512"
typedef enum {
    PSP_BOOT_CONFIG_MIGRATION_NOT_NEEDED = 0,
    PSP_BOOT_CONFIG_MIGRATION_DONE,
    /* The mark is present: migrated before; nothing changes again. */
    PSP_BOOT_CONFIG_MIGRATION_ALREADY,
    /* Eligible, but the file could not be read or rewritten. */
    PSP_BOOT_CONFIG_MIGRATION_FAILED
} PspBootConfigMigration;
PspBootConfigMigration psp_boot_config_migrate_file_kb(const char *path);
/* Single-pass load for user-owned boot config files: reads PATH once and only
   runs psp_boot_config_migrate_file_kb when the file actually carries the
   legacy unmigrated file_kb=512 default. */
bool psp_boot_config_load_migrated(
    PspBootConfig *config, const char *path,
    PspBootConfigWarning warning, void *warning_context,
    PspBootConfigMigration *migration_out);
/* The value a migrated file now carries (the app default). */
long psp_boot_config_default_file_kb(void);

#define PSP_BOOT_CONFIG_DROPPED_DEVELOPER_UPDATE_URL 0x1u
#define PSP_BOOT_CONFIG_DROPPED_DEVELOPER_PACKAGE_URL 0x2u
/*
 * Clear developer update endpoints that do not meet the update client's
 * policy, returning a mask of which were cleared.
 *
 * A malformed value in these two keys is an ordinary mistake, not a reason
 * to refuse to boot. They are hand-edited on a Memory Stick, they are
 * optional, and a typo in them costs the user only the Developer channel --
 * which is exactly what happens when the keys are absent. Clearing them
 * before validation is what keeps them out of the halting arm; the
 * validator's own rule stays intact for any other caller.
 *
 * This deliberately does not extend to `url=` or any other key: their
 * halt-on-invalid posture predates the developer channel and is unchanged.
 */
unsigned psp_boot_config_drop_invalid_developer_urls(PspBootConfig *config);

/*
 * Clear an exit_to that does not name an EBOOT this build could hand off to,
 * returning true when one was cleared.
 *
 * Same posture as the developer endpoints above, for the same reason: it is
 * hand-edited on a Memory Stick, it is optional, and a typo in it costs a
 * developer only the handoff -- which is exactly what an absent key costs.
 * It is a convenience for the remote loop, never a trust surface: the target
 * is loaded by the firmware under the user's own CFW, so refusing to boot
 * over a bad value would buy nothing and cost a device trip.
 */
bool psp_boot_config_drop_unusable_exit_to(PspBootConfig *config);

/* True only for automation that requires a document to exist before the
   interactive loop. Passive drivers (input scripts, bounded interactive
   ticks, and the power test) deliberately preserve the shipping boot path. */
bool psp_boot_config_automation_requires_engine_first(
    const PspBootConfig *config);

#if !defined(__PSP__) || defined(TILEFINCH_PSP_VALIDATION_LOG)
/* Validation only: boot.cfg `validation_js_heap_detail=1` adds the compact
   QuickJS heap census (jsmem-census/jsmem-row) to the memory report at
   controlled-exit and at input-script marks. It lives outside PspBootConfig
   so the shipping struct layout and parser are unchanged; the last
   successful load sets it and psp_boot_config_disable_automation clears it.
   Default 0. */
bool psp_boot_config_validation_js_heap_detail(void);
/* Validation only: boot.cfg `validation_preconnect=0` turns the speculative
   HOME preconnect off (docs/engineering/PSP_TRANSPORT.md), so a harness run
   on native HOME without a trace never reaches the provider tile's host.
   Same storage and lifetime as validation_js_heap_detail. Default 1 (on, the
   shipping behaviour). */
bool psp_boot_config_validation_preconnect_disabled(void);
/* Validation only: keep the keyboard's old wait-until-submit behavior. */
bool psp_boot_config_validation_keyboard_warmup_disabled(void);
/* Validation only: boot.cfg `validation_rule_tree_groups=0` files every
   shadow-tree <style> rule with the document's rules in the style rule
   index, as before the tree groups (TILEFINCH_RULE_INDEX_TREE_GROUPS=0),
   for a same-binary device A/B. Same storage and lifetime as
   validation_js_heap_detail. Default 1 (grouped, the shipping behaviour). */
bool psp_boot_config_validation_rule_tree_groups_disabled(void);
/* Validation only: boot.cfg `validation_slice_parser_progress=0` leaves the
   parser's progress out of the frame's navigation slice counter, as before
   aaa1e62bb (frame_navigation_slice_run), for a same-binary device A/B of
   the parser-only pumps' share of the frame. Same storage and lifetime as
   validation_js_heap_detail. Default 1 (counted, the shipping behaviour). */
bool psp_boot_config_validation_slice_parser_progress_disabled(void);
#endif

#endif

/* Device glue for the scripted-input harness.
 *
 * The parser and stepper live in src/psp_input_script.c, which knows nothing
 * about the PSP. This TU owns the one script the EBOOT can run, resolves its
 * path the way every other boot asset is resolved, and turns each frame into
 * the `tilefinch-input-script:` lines the golden is made of.
 *
 * Compiled into psp-browser-script only when TILEFINCH_PSP_VALIDATION_LOG is
 * on (see cmake/TilefinchTargets.cmake). Shipping EBOOTs omit this TU.
 */
#include "psp_app_internal.h"
#include "../../embed/view_internal.h"
#include "tilefinch/app_provider.h"

#include "tilefinch/pixel_math.h"
#include "tilefinch/psp_input_page_media.h"
#include "tilefinch/psp_input_script.h"
#include "tilefinch/script_loader.h"
#include "tilefinch/script_split.h"
#include "tilefinch/work_vector.h"

/*
 * One interactive loop means one script. File-static storage keeps
 * validation-only state out of the shipping owner records.
 */
static PspInputScript psp_input_script;

bool psp_input_script_focus_hashes(void)
{
    return !psp_input_script.no_focus_hashes;
}
static bool psp_input_script_ever_ready;
static bool psp_input_script_saw_exit;
static uint32_t psp_input_script_previous_buttons;
static uint16_t psp_input_script_last_press_step;
/* Only the two fields a response compares: copying the whole PspUiState
   on every present would perturb the timings being measured. */
typedef struct {
    PspUiScreen screen;
    bool chrome_visible;
} PspInputScriptPresented;
static PspInputScriptPresented psp_input_script_last_presented_ui;
static bool psp_input_script_last_presented_valid;
static struct {
    uint64_t requested_us, sampled_us;
    uint16_t buttons, step;
    PspInputScriptPresented before;
} psp_input_script_response;

uint64_t psp_input_script_request_time(uint64_t sampled_us)
{
    return psp_input_script.pressed_us != 0
        ? psp_input_script.pressed_us : sampled_us;
}

static void psp_input_script_measure_edge(const PspUiInput *input,
                                         uint16_t step, uint64_t sampled_us)
{
    if (input == NULL || input->pressed == 0
        || psp_input_script.pressed_us == 0) return;
    printf("tilefinch-input-request: step=%u buttons=0x%04x "
           "requested-us=%llu sampled-us=%llu wait-us=%llu\n",
           (unsigned) step, (unsigned) input->pressed,
           (unsigned long long) psp_input_script.pressed_us,
           (unsigned long long) sampled_us,
           (unsigned long long) (sampled_us - psp_input_script.pressed_us));
    if ((input->pressed & (PSP_UI_BUTTON_MENU | PSP_UI_BUTTON_TOOLBAR)) == 0)
        return; /* Page focus and scroll use their accepted-frame receipts. */
    if (!psp_input_script_last_presented_valid) return;
    if (psp_input_script_response.requested_us != 0)
        printf("tilefinch-input-response: step=%u shown=0 reason=superseded\n",
               (unsigned) psp_input_script_response.step);
    psp_input_script_response.requested_us = psp_input_script.pressed_us;
    psp_input_script_response.sampled_us = sampled_us;
    psp_input_script_response.buttons = (uint16_t) input->pressed;
    psp_input_script_response.step = step;
    psp_input_script_response.before = psp_input_script_last_presented_ui;
}

void psp_input_script_measure_presented(const PspUiState *ui)
{
    if (ui == NULL) return;
    bool changed = psp_input_script_response.requested_us != 0
        && (((psp_input_script_response.buttons & PSP_UI_BUTTON_MENU) != 0
             && ui->screen != psp_input_script_response.before.screen)
            || ((psp_input_script_response.buttons & PSP_UI_BUTTON_TOOLBAR) != 0
                && ui->chrome_visible
                       != psp_input_script_response.before.chrome_visible));
    if (changed) {
        uint64_t presented_us = sceKernelGetSystemTimeWide();
        printf("tilefinch-input-response: step=%u shown=1 elapsed-us=%llu "
               "wait-us=%llu screen=%u chrome=%u\n",
               (unsigned) psp_input_script_response.step,
               (unsigned long long) (presented_us
                    - psp_input_script_response.requested_us),
               (unsigned long long) (psp_input_script_response.sampled_us
                    - psp_input_script_response.requested_us),
               (unsigned) ui->screen, (unsigned) ui->chrome_visible);
        psp_input_script_response.requested_us = 0;
    }
    psp_input_script_last_presented_ui = (PspInputScriptPresented) {
        .screen = ui->screen, .chrome_visible = ui->chrome_visible
    };
    psp_input_script_last_presented_valid = true;
}

/* End-to-end Page-controls evidence. Script step counts prove only that the
   validation source emitted input; these counters sit at the Gamepad API
   publication boundary and prove that a connected page received it. */
static uint32_t psp_input_gamepad_connected_frames;
static uint32_t psp_input_gamepad_button_frames;
static uint32_t psp_input_gamepad_analog_frames;
static uint32_t psp_input_gamepad_publications;
static uint32_t psp_input_gamepad_connections;
static uint32_t psp_input_gamepad_buttons_seen;
static int16_t psp_input_gamepad_axis_x_min;
static int16_t psp_input_gamepad_axis_x_max;
static int16_t psp_input_gamepad_axis_y_min;
static int16_t psp_input_gamepad_axis_y_max;
static bool psp_input_gamepad_was_connected;

/* Coverage tally. Indexed by enum value; both spaces are small and closed,
   and the summary prints only the entries a run actually reached. */
#define PSP_INPUT_SCRIPT_ACTION_SLOTS ((unsigned) PSP_UI_ACTION_EXIT + 1u)
/* Every setting the .def lists, including ones appended after the gamepad
   mapping (which this bound used to stop at, so later rows went uncounted). */
enum {
#define PSP_UI_SETTING(id, script_name) PSP_INPUT_SCRIPT_SETTING_SLOT_##id,
#include "tilefinch/psp_ui_settings.def"
#undef PSP_UI_SETTING
    PSP_INPUT_SCRIPT_SETTING_SLOT_COUNT
};
#define PSP_INPUT_SCRIPT_SETTING_SLOTS \
    ((unsigned) PSP_INPUT_SCRIPT_SETTING_SLOT_COUNT)
static uint16_t psp_input_script_action_hits[PSP_INPUT_SCRIPT_ACTION_SLOTS];
static uint16_t psp_input_script_setting_hits[PSP_INPUT_SCRIPT_SETTING_SLOTS];

/* Temporal snapshots are copied to a small RAM ring at marked frames and
   written only after the scenario. Memory Stick I/O therefore cannot alter
   the input-to-feedback latency being measured. */
#define PSP_INPUT_SCRIPT_CAPTURE_LIMIT 3u
#define PSP_INPUT_SCRIPT_CAPTURE_WIDTH 240u
#define PSP_INPUT_SCRIPT_CAPTURE_HEIGHT 136u
typedef struct {
    char mark[PSP_INPUT_SCRIPT_MARK_CAPACITY];
    uint8_t pixels[
        PSP_INPUT_SCRIPT_CAPTURE_WIDTH * PSP_INPUT_SCRIPT_CAPTURE_HEIGHT];
} PspInputScriptCapture;
static PspInputScriptCapture
    psp_input_script_captures[PSP_INPUT_SCRIPT_CAPTURE_LIMIT];
static size_t psp_input_script_capture_count;
/* A live mark lasts for one scripted advance, but cooperative work can run a
   second advance before the browser thread reaches its end-of-frame capture.
   Retain that checkpoint until one presentation owner consumes it. */
static char psp_input_script_pending_capture_mark[
    PSP_INPUT_SCRIPT_MARK_CAPACITY];
static bool psp_input_script_pending_capture_valid;
static TilefinchInstallPaths psp_input_script_install_paths;
static const char *psp_input_script_argv0;
/* Optional page probe evaluated at every mark: <script>.mark.js beside the
   input script, the body of a function whose return value is logged, with
   globalThis.__tfMark naming the mark. The device-side counterpart of the
   lab's `js` command, for state a screenshot cannot show. */
#define PSP_INPUT_SCRIPT_MARK_JS_LIMIT 8192u
static char psp_input_script_mark_js[PSP_INPUT_SCRIPT_MARK_JS_LIMIT];
static char psp_input_script_mark_js_program[
    PSP_INPUT_SCRIPT_MARK_JS_LIMIT + 256u];
static ScriptResult psp_input_script_mark_js_result;
/* Optional readiness probe for `until` steps: <script>.until.js, the body of
   a function; a truthy result ends the step. Tested from the main loop only,
   about twice a second, so it never runs inside page script. */
#define PSP_INPUT_SCRIPT_UNTIL_JS_LIMIT 1024u
#define PSP_INPUT_SCRIPT_UNTIL_INTERVAL_US 500000ull
static char psp_input_script_until_js[PSP_INPUT_SCRIPT_UNTIL_JS_LIMIT];
static char psp_input_script_until_js_program[
    PSP_INPUT_SCRIPT_UNTIL_JS_LIMIT + 128u];
static unsigned long long psp_input_script_until_last_us;
static unsigned psp_input_script_until_checks;

/*
 * A cue transition can expose one bad scanout for only 16--33 ms. PSPLink's
 * scrshot command proves what the panel currently scans, but writing a full
 * bitmap over USB is much too slow to catch alternating buffers. Retain one
 * preceding publish and nineteen following publishes from the exact caption
 * footprint at native PSP pixel resolution, packed as RGB332. Trigger on any
 * caption-text transition: a direct cue-to-cue handoff is just as capable of
 * exposing a one-frame ground error as a cue-to-empty handoff. This is about
 * 444 KiB of validation-only BSS, including the preceding-frame and scratch
 * copies, and zero Memory Stick traffic while playback is live.
 */
#define PSP_SUBTITLE_BURST_LIMIT 20u
#define PSP_SUBTITLE_BURST_LEFT 38u
#define PSP_SUBTITLE_BURST_WIDTH 404u
#define PSP_SUBTITLE_BURST_HEIGHT 50u
#define PSP_SUBTITLE_BURST_CONTROLS_TOP 136u
#define PSP_SUBTITLE_BURST_PLAIN_TOP 204u

typedef struct {
    uint8_t pixels[PSP_SUBTITLE_BURST_WIDTH * PSP_SUBTITLE_BURST_HEIGHT];
    uint64_t captured_us;
    uint64_t frame_identity;
    uint64_t frame_epoch;
    uint32_t frame_generation;
    uint32_t subtitle_hash;
    uint32_t pixel_hash;
    uint64_t record_identity[PSP_DISPLAY_PAGE_BUFFER_COUNT];
    uint8_t record_valid_mask;
    uint8_t record_buffer[PSP_DISPLAY_PAGE_BUFFER_COUNT];
    uint8_t buffer_index;
    uint8_t ui_flags;
    uint8_t capture_top;
    bool video_surface;
    bool skipped;
    bool supervisor;
    char subtitle[64];
} PspSubtitleBurstFrame;

static PspSubtitleBurstFrame psp_subtitle_burst[PSP_SUBTITLE_BURST_LIMIT];
/* The preceding publish and the one being sampled; they trade places after
   each sample instead of copying 20 KiB. */
static PspSubtitleBurstFrame psp_subtitle_frames[2];
static PspSubtitleBurstFrame *psp_subtitle_previous = &psp_subtitle_frames[0];
static PspSubtitleBurstFrame *psp_subtitle_current = &psp_subtitle_frames[1];
static size_t psp_subtitle_burst_count;
static unsigned psp_subtitle_burst_remaining;
static bool psp_subtitle_previous_valid;
static bool psp_subtitle_seen_nonempty;

static void psp_input_script_warning(
    void *context, const char *path, size_t line_number, const char *reason)
{
    (void) context;
    printf("tilefinch-input-script: rejected path=\"%s\" line=%zu "
           "reason=%s\n",
           path == NULL ? "(null)" : path, line_number,
           reason == NULL ? "unknown" : reason);
}

/* Reads the probe `<script stem><suffix>` beside the input script into
   `buffer`, leaving it empty when absent or too large. */
static void psp_input_script_load_probe(
    const char *name, const char *suffix,
    const TilefinchInstallPaths *install_paths, const char *argv0,
    char *buffer, size_t capacity)
{
    buffer[0] = '\0';
    char probe_name[96];
    const char *dot = strrchr(name, '.');
    size_t stem = dot == NULL ? strlen(name) : (size_t) (dot - name);
    size_t suffix_size = strlen(suffix) + 1u;
    if (stem >= sizeof(probe_name) - suffix_size) return;
    memcpy(probe_name, name, stem);
    memcpy(probe_name + stem, suffix, suffix_size);
    char probe_path[TILEFINCH_INSTALL_PATH_LIMIT];
    bool resolved = install_paths != NULL
        ? tilefinch_install_program_path(
              install_paths, probe_name, probe_path, sizeof(probe_path))
        : psp_sibling_path(probe_path, sizeof(probe_path), argv0, probe_name);
    FILE *probe = resolved ? fopen(probe_path, "rb") : NULL;
    if (probe == NULL) return;
    size_t read = fread(buffer, 1, capacity - 1u, probe);
    buffer[read] = '\0';
    /* A truncated probe fails as a confusing SyntaxError at every use;
       refuse it by name instead. */
    bool truncated = read == capacity - 1u && fgetc(probe) != EOF;
    fclose(probe);
    if (truncated) buffer[0] = '\0';
    printf("tilefinch-input-script: probe=%s bytes=%zu%s\n",
           probe_name, read, truncated ? " refused=too-large" : "");
}

bool psp_input_script_begin(
    const TilefinchInstallPaths *install_paths, const char *argv0,
    const char *name)
{
    psp_input_script_reset(&psp_input_script);
    psp_input_script_ever_ready = false;
    psp_input_script_saw_exit = false;
    psp_input_script_previous_buttons = 0;
    psp_input_script_last_press_step = 0;
    psp_input_script_last_presented_valid = false;
    memset(&psp_input_script_response, 0, sizeof(psp_input_script_response));
    psp_input_gamepad_connected_frames = 0;
    psp_input_gamepad_button_frames = 0;
    psp_input_gamepad_analog_frames = 0;
    psp_input_gamepad_publications = 0;
    psp_input_gamepad_connections = 0;
    psp_input_gamepad_buttons_seen = 0;
    psp_input_gamepad_axis_x_min = 0;
    psp_input_gamepad_axis_x_max = 0;
    psp_input_gamepad_axis_y_min = 0;
    psp_input_gamepad_axis_y_max = 0;
    psp_input_gamepad_was_connected = false;
    psp_input_script_capture_count = 0;
    psp_input_script_pending_capture_mark[0] = '\0';
    psp_input_script_pending_capture_valid = false;
    psp_subtitle_burst_count = 0;
    psp_subtitle_burst_remaining = 0;
    psp_subtitle_previous_valid = false;
    psp_subtitle_seen_nonempty = false;
    psp_input_script_argv0 = argv0;
    if (install_paths != NULL)
        psp_input_script_install_paths = *install_paths;
    else
        memset(&psp_input_script_install_paths, 0,
               sizeof(psp_input_script_install_paths));
    memset(psp_input_script_action_hits, 0,
           sizeof(psp_input_script_action_hits));
    memset(psp_input_script_setting_hits, 0,
           sizeof(psp_input_script_setting_hits));
    if (name == NULL || name[0] == '\0') return false;
    char path[TILEFINCH_INSTALL_PATH_LIMIT];
    /* argv[0] belongs to the PSP loader's startup frame and is not a durable
       path source once the interactive loop begins. install_paths is the
       owned copy derived during boot and works for slot, Memory Stick, and
       host0: runs alike. */
    if (install_paths != NULL) {
        if (!tilefinch_install_program_path(
                install_paths, name, path, sizeof(path))) {
            printf("tilefinch-input-script: rejected path=\"%s\" line=0 "
                   "reason=unresolvable\n", name);
            return false;
        }
    } else if (!psp_sibling_path(path, sizeof(path), argv0, name)) {
        printf("tilefinch-input-script: rejected path=\"%s\" line=0 "
               "reason=unresolvable\n", name);
        return false;
    }
    if (!psp_input_script_load(
            &psp_input_script, path, psp_input_script_warning, NULL))
        return false;
    if (psp_input_script.no_focus_hashes)
        printf("tilefinch-input-timing: focus-hashes=0\n"
               "tilefinch-input-policy: reference=%u\n", (unsigned) tilefinch_input_reference);
    printf("tilefinch-input-script: armed script=%s steps=%u "
           "stall-limit=%u\n",
           name, (unsigned) psp_input_script.step_count,
           (unsigned) psp_input_script.stall_limit);
    psp_input_script_load_probe(name, ".mark.js", install_paths, argv0,
                                psp_input_script_mark_js,
                                sizeof(psp_input_script_mark_js));
    psp_input_script_load_probe(name, ".until.js", install_paths, argv0,
                                psp_input_script_until_js,
                                sizeof(psp_input_script_until_js));
    psp_input_script_until_checks = 0;
    return true;
}

static void psp_input_script_latch_live_capture_mark(void)
{
    const char *mark = psp_input_script_mark(&psp_input_script);
    if (mark == NULL || psp_input_script_pending_capture_valid
        || psp_input_script.step >= psp_input_script.step_count
        || (!psp_input_script.steps[psp_input_script.step].advance_while_busy
            && !psp_input_script.steps[psp_input_script.step].advance_when_painted))
        return;
    /* Measurement delimiters and the Page-controls state transition are
       control records, not visual checkpoints. */
    if (strcmp(mark, "webgl-measure-start") == 0
        || strcmp(mark, "webgl-measure-end") == 0
        || strcmp(mark, "video-measure-start") == 0
        || strcmp(mark, "video-measure-end") == 0
        || strcmp(mark, "media-stage-cpu") == 0
        || strcmp(mark, "media-stage-ge") == 0
        || strcmp(mark, "auto-controls") == 0
        || strcmp(mark, "controls-exited") == 0) return;
    snprintf(psp_input_script_pending_capture_mark,
             sizeof(psp_input_script_pending_capture_mark), "%s", mark);
    psp_input_script_pending_capture_valid = true;
}

bool psp_input_script_running(void)
{
    return psp_input_script_armed(&psp_input_script)
        && !psp_input_script.finished;
}

/* The current step for the frame loop's tilefinch-loop-work record: its
   index and kind. Fixed-length steps pace the frames by count whatever the
   page does; an `until` step waits on the page. */
unsigned psp_input_script_step_now(const char **kind)
{
    static const char *const names[] = {
        "wait", "hold", "press", "mark", "stick", "end", "until", "timed-press",
        "page-action", "answer-question"
    };
    const PspInputScript *script = &psp_input_script;
    unsigned index = script->step;
    if (kind != NULL) {
        *kind = "done";
        if (index < script->step_count) {
            unsigned code = script->steps[index].kind;
            *kind = code < sizeof(names) / sizeof(names[0])
                ? names[code] : "other";
        }
    }
    return index;
}

bool psp_input_script_report_pending(void)
{
    return psp_input_script_exit_pending(&psp_input_script);
}

void psp_input_script_interrupt_by_user(void)
{
    if (!psp_input_script_running()) return;
    psp_input_script_interrupt(&psp_input_script);
    psp_input_script_previous_buttons = 0;
    printf("tilefinch-input-script: event=physical-input-handoff\n");
}

/* answer-question's decision, once, on the frame it is made. */
static void psp_input_script_log_question(uint16_t step)
{
    PspInputScriptQuestionOutcome outcome =
        psp_input_script_question_outcome(&psp_input_script);
    if (outcome == PSP_INPUT_SCRIPT_QUESTION_NONE) return;
    /* The question's own picture, taken as it is answered: a fixed earlier
       mark can fire before the upgrade attempt has failed. */
    if (outcome == PSP_INPUT_SCRIPT_QUESTION_ANSWERED
        && !psp_input_script_pending_capture_valid) {
        snprintf(psp_input_script_pending_capture_mark,
                 sizeof(psp_input_script_pending_capture_mark), "%s",
                 "question");
        psp_input_script_pending_capture_valid = true;
    }
    printf("tilefinch-input-script: step=%u action=answer-question "
           "outcome=%s at-us=%llu\n", (unsigned) step,
           outcome == PSP_INPUT_SCRIPT_QUESTION_ANSWERED ? "answered"
           : outcome == PSP_INPUT_SCRIPT_QUESTION_NOT_ASKED ? "not-asked"
           : "timed-out",
           (unsigned long long) sceKernelGetSystemTimeWide());
}

bool psp_input_script_frame(
    PspUiInput *input, bool ready, bool page_ready)
{
    if (ready) psp_input_script_ever_ready = true;
    uint16_t frame_step = psp_input_script.step;
    psp_input_script.now_us = sceKernelGetSystemTimeWide();
    bool driving = psp_input_script_advance_with_page(
        &psp_input_script, input, psp_input_script_previous_buttons,
        ready, page_ready);
    psp_input_script_log_question(frame_step);
    if (input != NULL) {
        psp_input_script_measure_edge(input, frame_step, psp_input_script.now_us);
        psp_input_script_previous_buttons = input->held;
        if (input->pressed != 0) {
            psp_input_script_last_press_step = frame_step;
            printf("tilefinch-input-script-edge: step=%u buttons=0x%04x "
                   "receiver=main ready=%d at-us=%llu\n",
                   (unsigned) frame_step, (unsigned) input->pressed,
                   ready ? 1 : 0,
                   (unsigned long long) sceKernelGetSystemTimeWide());
        }
    }
    psp_webgl_measurement_main_frame();
    psp_webgl_measurement_mark(
        psp_input_script_mark(&psp_input_script), true);
    psp_input_script_latch_live_capture_mark();
    return driving;
}

bool psp_input_script_busy_frame(PspUiInput *input)
{
    /* Do not request shutdown with authored presses still in the owner
       FIFO. The main stepper is called only after those receivers drain. */
    if (psp_input_script_eof_pending(&psp_input_script)) return false;
    /* The callback-thread supervisor may advance explicit live commands while
       the main thread is inside the receiver for its original press. Preserve
       that main-thread step attribution until the receiver returns. */
    uint16_t frame_step = psp_input_script.step;
    psp_input_script.now_us = sceKernelGetSystemTimeWide();
    bool driving = psp_input_script_advance(
        &psp_input_script, input, psp_input_script_previous_buttons, false);
    psp_input_script_log_question(frame_step);
    if (input != NULL) {
        psp_input_script_measure_edge(input, frame_step, psp_input_script.now_us);
        psp_input_script_previous_buttons = input->held;
        if (input->pressed != 0) {
            psp_input_script_last_press_step = frame_step;
            printf("tilefinch-input-script-edge: step=%u buttons=0x%04x "
                   "receiver=supervisor ready=0 at-us=%llu\n",
                   (unsigned) frame_step, (unsigned) input->pressed,
                   (unsigned long long) sceKernelGetSystemTimeWide());
        }
    }
    psp_webgl_measurement_mark(
        psp_input_script_mark(&psp_input_script), false);
    psp_input_script_latch_live_capture_mark();
    return driving;
}

bool psp_input_script_text_frame(PspUiInput *input)
{
    if (!psp_input_script_running()) return false;
    SceCtrlData pad = {0};
    if (sceCtrlPeekBufferPositive(&pad, 1) > 0 && pad.Buttons != 0) {
        psp_input_script_interrupt_by_user();
        return false;
    }
    psp_input_script.text_entry_open = true;
    bool driving = psp_input_script_frame(input, true, true);
    psp_input_script.text_entry_open = false;
    if (driving) return true;
    if (!psp_input_script_cancel_exhausted_modal(&psp_input_script, input))
        return false;
    printf("tilefinch-input-script: event=keyboard-input-exhausted step=%u\n",
           (unsigned) psp_input_script.step);
    return true;
}

/*
 * The coverage record. One line per frame that produced something, which is
 * what makes the golden diffable: idle frames say nothing, and every action
 * or setting that reached a receiver says so exactly once.
 */
void psp_input_script_observe(const PspUiIntent *intent, const PspUiState *ui)
{
    if (!psp_input_script_armed(&psp_input_script)) return;
    const char *screen = ui == NULL
        ? "unknown" : psp_input_script_screen_name(ui->screen);
    const char *mark = psp_input_script_mark(&psp_input_script);
    if (mark != NULL) {
        printf("tilefinch-input-script: mark=%s step=%u screen=%s\n",
               mark, (unsigned) psp_input_script.step, screen);
        if (ui != NULL)
            printf("tilefinch-input-chrome: mark=%s visible=%u loading=%u "
                   "reader=%u basic=%u status=\"%s\"\n",
                   mark, ui->chrome_visible ? 1u : 0u,
                   ui->loading ? 1u : 0u, ui->reader_mode ? 1u : 0u,
                   ui->basic_mode ? 1u : 0u, ui->status);
        if (ui != NULL)
            printf("tilefinch-input-cursor: mark=%s x=%d y=%d idle-ms=%u\n",
                   mark, ui->cursor_x_milli / 1000, ui->cursor_y_milli / 1000,
                   (unsigned) ui->cursor_idle_ms);
        printf("tilefinch-focus-probe: mark=%s visible=%d rect=%d,%d,%d,%d at-us=%llu\n",
               mark, ui != NULL && ui->has_focus ? 1 : 0,
               ui == NULL ? 0 : ui->focus_x,
               ui == NULL ? 0 : ui->focus_y,
               ui == NULL ? 0 : ui->focus_width,
               ui == NULL ? 0 : ui->focus_height,
               (unsigned long long) sceKernelGetSystemTimeWide());
        /* Every mark, live ones included, splits script time. */
        script_split_log(mark);
    }
    if (intent == NULL) return;
    PspUiAction action = intent->action;
    PspUiSettingId setting = intent->setting.id;
    if (action == PSP_UI_ACTION_NONE && setting == PSP_UI_SETTING_NONE)
        return;
    if (action == PSP_UI_ACTION_EXIT) psp_input_script_saw_exit = true;
    if ((unsigned) action < PSP_INPUT_SCRIPT_ACTION_SLOTS
        && psp_input_script_action_hits[(unsigned) action] < 0xFFFFu)
        psp_input_script_action_hits[(unsigned) action]++;
    if ((unsigned) setting < PSP_INPUT_SCRIPT_SETTING_SLOTS
        && psp_input_script_setting_hits[(unsigned) setting] < 0xFFFFu)
        psp_input_script_setting_hits[(unsigned) setting]++;
    printf("tilefinch-input-script: step=%u action=%s setting=%s "
           "screen=%s list=%u tab=%u\n",
           (unsigned) psp_input_script_last_press_step,
           psp_input_script_action_name(action),
           psp_input_script_setting_name(setting),
           screen, (unsigned) intent->list_index,
           (unsigned) intent->tab_index);
}

static bool psp_input_script_until_directive(const char *directive)
{
    size_t length = strlen(directive);
    if (strncmp(psp_input_script_until_js, directive, length) != 0) return false;
    const char *tail = psp_input_script_until_js + length;
    while (*tail == ' ' || *tail == '\t' || *tail == '\r' || *tail == '\n')
        tail++;
    return *tail == '\0';
}

static void psp_input_script_test_until(const NavigationSession *navigation)
{
    if (!psp_input_script_awaiting_condition(&psp_input_script)
        || psp_input_script_until_js[0] == '\0'
        || psp_input_script_until_directive("@media-playing")
        || psp_input_script_until_directive("@watch-play-ready")
        || psp_input_script_until_directive("@page-committed")
        || navigation->page.runtime == NULL) return;
    unsigned long long now = sceKernelGetSystemTimeWide();
    if (psp_input_script_until_checks != 0
        && now - psp_input_script_until_last_us
               < PSP_INPUT_SCRIPT_UNTIL_INTERVAL_US) return;
    psp_input_script_until_last_us = now;
    psp_input_script_until_checks++;
    memset(&psp_input_script_mark_js_result, 0,
           sizeof(psp_input_script_mark_js_result));
    bool ok = false, matched = false;
    if (strncmp(psp_input_script_until_js, "@global", 7) == 0) {
        if (psp_input_script_until_js[7] != ' ') goto probe_finished;
        const char *source = psp_input_script_until_js + 8;
        size_t length = 0;
        while (length < 96u && ((source[length] >= 'a' && source[length] <= 'z')
               || (source[length] >= 'A' && source[length] <= 'Z')
               || source[length] == '_' || source[length] == '$'
               || (length != 0 && source[length] >= '0' && source[length] <= '9')))
            length++;
        const char *tail = source + length;
        while (*tail == ' ' || *tail == '\t' || *tail == '\r' || *tail == '\n')
            tail++;
        if (length != 0 && *tail == '\0') {
            memcpy(psp_input_script_until_js_program, source, length);
            psp_input_script_until_js_program[length] = '\0';
            ok = script_runtime_call_boolean_probe(
                navigation->page.runtime, psp_input_script_until_js_program,
                &matched);
        }
    } else {
        int written = snprintf(
            psp_input_script_until_js_program,
            sizeof(psp_input_script_until_js_program),
            "__tilefinchClipboardWrite((function(){%s\n})()?'1':'');",
            psp_input_script_until_js);
        ok = written > 0
            && (size_t) written < sizeof(psp_input_script_until_js_program)
            && script_runtime_evaluate_probe(
                   navigation->page.runtime, psp_input_script_until_js_program,
                   "<until-js>", &psp_input_script_mark_js_result);
        matched = ok
            && psp_input_script_mark_js_result.last_clipboard_text[0] == '1';
    }
probe_finished: ;
    unsigned long long finished = sceKernelGetSystemTimeWide();
    printf("tilefinch-input-probe: step=%u begin-us=%llu end-us=%llu matched=%d success=%d\n",
           (unsigned) psp_input_script.step, now, finished,
           matched, ok);
    if (!ok || !matched) return;
    printf("tilefinch-input-script: until-met step=%u checks=%u at-us=%llu\n",
           (unsigned) psp_input_script.step, psp_input_script_until_checks,
           finished);
    psp_input_script_until_checks = 0;
    psp_input_script_satisfy_condition(&psp_input_script);
}

void psp_input_script_observe_page(
    const PspEngineViews *views, TilefinchView *page_view)
{
    BrowserEngine *engine = tilefinch_view_engine(page_view);
    BrowserFrontendSnapshot snapshot = {0};
    if (views) (void)browser_engine_frontend_snapshot(engine, &snapshot);
    const NavigationSession *navigation = snapshot.navigation;
    if (navigation && engine && snapshot.controller
        && psp_input_script_awaiting_condition(&psp_input_script)
        && psp_input_script_until_directive("@watch-play-ready")
        && !browser_engine_navigation_pending(engine)) {
        lxb_dom_node_t *focused = controller_focused_node(snapshot.controller);
        size_t length = 0;
        const char *role = focused ? document_attribute(focused, "class", &length) : NULL;
        if (role && length == sizeof("watch-target") - 1u
            && !memcmp(role, "watch-target", length)) {
            printf("tilefinch-input-script: until-met step=%u native=watch-play-ready at-us=%llu\n",
                   (unsigned) psp_input_script.step,
                   (unsigned long long) sceKernelGetSystemTimeWide());
            psp_input_script_satisfy_condition(&psp_input_script);
        }
    }
    /* The first main-loop frame after a load commits: an anchor that does
       not depend on how long the load took (the perf journeys' reload). */
    if (engine && psp_input_script_awaiting_condition(&psp_input_script)
        && psp_input_script_until_directive("@page-committed")
        && !browser_engine_navigation_pending(engine)) {
        printf("tilefinch-input-script: until-met step=%u "
               "native=page-committed at-us=%llu\n",
               (unsigned) psp_input_script.step,
               (unsigned long long) sceKernelGetSystemTimeWide());
        psp_input_script_satisfy_condition(&psp_input_script);
    }
    if (navigation != NULL) psp_input_script_test_until(navigation);
    const char *mark = psp_input_script_mark(&psp_input_script);
    /* A mark closes the last focus move's settled-frame record. */
    if (mark != NULL) psp_focus_frame_settle(page_view);
    if (mark == NULL || navigation == NULL) return;
    const NavigationPage *page = &navigation->page;
    const BrowserController *controller = snapshot.controller;
    printf("tilefinch-input-provider: mark=%s feed=%d account=%d like=%d\n",
        mark, (int) browser_engine_youtube_feed_state(engine),
        (int) browser_engine_youtube_account_state(engine),
        (int) browser_engine_youtube_like_state(engine));
    /* boot.cfg validation_js_heap_detail=1: the compact QuickJS heap census
       of every live realm, tagged with this mark. */
    if (psp_boot_config_validation_js_heap_detail())
        browser_engine_memory_census(engine, mark);
    /* Explicit diagnostic marks only. Expose bounded hit-test geometry, not
       field values, link destinations or page text, so input journeys can
       target the actual control rather than guessing from screenshots. */
    if (strncmp(mark, "targets-", 8) == 0) {
        for (size_t i = 0; i < page->layout.link_count && i < 64u; i++) {
            const LinkRegion *link = &page->layout.links[i];
            size_t length = 0;
            const char *id = document_attribute(link->node, "id", &length);
            printf("tilefinch-input-link-box: mark=%s index=%zu id=%.*s rect=%d,%d,%d,%d\n",
                mark, i, (int) (length < 96u ? length : 96u), id == NULL ? "" : id,
                link->x, link->y, link->width, link->height);
        }
        for (size_t i = 0; i < page->layout.control_count && i < 64u; i++) {
            const ControlRegion *control = &page->layout.controls[i];
            size_t length = 0;
            const char *id = document_attribute(control->node, "id", &length);
            printf("tilefinch-input-control-box: mark=%s index=%zu type=%d id=%.*s rect=%d,%d,%d,%d\n",
                mark, i, (int) control->type,
                (int) (length < 96u ? length : 96u), id == NULL ? "" : id,
                control->x, control->y, control->width, control->height);
        }
    }
    lxb_dom_node_t *focus = NULL;
    if (controller != NULL && controller->focus_kind == CONTROLLER_FOCUS_LINK
        && controller->focus_index < page->layout.link_count)
        focus = page->layout.links[controller->focus_index].node;
    else if (controller != NULL && controller->focus_kind == CONTROLLER_FOCUS_CONTROL
             && controller->focus_index < page->layout.control_count)
        focus = page->layout.controls[controller->focus_index].node;
    else if (controller != NULL && controller->focus_kind == CONTROLLER_FOCUS_POINTER)
        focus = controller_pointer_target(controller);
    if (focus != NULL) {
        int focus_width = 0, focus_height = 0;
        bool has_area = controller_focused_rect(
            controller, NULL, NULL, &focus_width, &focus_height)
            && focus_width > 0 && focus_height > 0;
        size_t id_length = 0, class_length = 0;
        const char *id = document_attribute(focus, "id", &id_length);
        const char *class_name = document_attribute(focus, "class", &class_length);
        printf("tilefinch-input-focus-target: mark=%s kind=%d index=%zu indicator=%s id=%.*s class=%.*s url=%.256s\n",
               mark, (int) controller->focus_kind, controller->focus_index,
               !has_area ? "none" : controller->has_authored_focus_outline
                    ? "authored" : "browser",
               (int) (id_length < 96 ? id_length : 96), id == NULL ? "" : id,
               (int) (class_length < 128 ? class_length : 128),
               class_name == NULL ? "" : class_name, controller->focus_link_url);
    }
    /* Where the nub cursor is, so a live script can be steered onto a
       target from its own log without a screenshot. */
    if (controller != NULL) {
        size_t tag_length = 0;
        lxb_dom_node_t *pointer = controller_pointer_target(controller);
        const char *tag = pointer ? document_element_name(pointer, &tag_length) : NULL;
        printf("tilefinch-input-pointer: mark=%s x=%d y=%d focus-kind=%d "
               "node=%.*s\n", mark, controller->pointer_x,
               controller->pointer_y, (int) controller->focus_kind,
               (int) (tag == NULL ? 0 : tag_length), tag == NULL ? "" : tag);
    }
    const ExternalImageStats *images = &page->images.stats;
    const char *page_url = navigation_active_document_url(navigation);
    printf("tilefinch-input-page: mark=%s generation=%llu loaded=%u "
           "resources-pending=%u scroll=%d url=%.512s\n", mark,
           (unsigned long long) navigation->generation, page->loaded ? 1u : 0u,
           navigation_background_resources_pending(navigation) ? 1u : 0u,
           navigation_current(navigation) == NULL ? 0
               : navigation_current(navigation)->scroll_y,
           page_url == NULL ? "" : page_url);
    /* Where the page's stylesheet came from, and the layout-reuse resets
       focus moves caused: the device evidence for SC-1 (f3b7438c). A sheet
       restored from the compiled-stylesheet cache is bounded out with no
       style sources (stylesheet_prepare_for_document_reuse); past
       STYLE_SOURCE_NODE_LIMIT sources it is bounded out with 48. The
       compiled-cache, layout-reuse and relayout counters are cumulative for
       the session; ir= and fragments= are the page's external-sheet stats,
       which a restored sheet carries over from the visit that stored it.
       head-cache= counts cached sheets cut back to their <head> sources
       for a page with other body <style> blocks (taken/refused). */
    {
        const NavigationPerformance *perf = &navigation->performance;
        const Stylesheet *sheet = &page->stylesheet;
        const ExternalStylesheetStats *css = &page->external_stylesheets;
        printf("tilefinch-input-stylesheets: mark=%s generation=%llu "
               "compiled-cache=%zu/%zu/%zu evictions=%zu "
               "skips=%zu/%zu/%zu/%zu ir=%zu/%zu/%zu fragments=%zu/%zu "
               "sheet-restored=%u bounded-out=%u style-sources=%u "
               "adopted-sources=%u adopted-failed=%u rules=%zu "
               "reuse-full-resets=%zu reuse-scoped=%zu "
               "reuse-styles=%zu/%zu relayouts=%zu/%zu "
               "focus-skips=%zu/%zu head-cache=%zu/%zu\n",
               mark, (unsigned long long) navigation->generation,
               perf->compiled_stylesheet_cache_hits,
               perf->compiled_stylesheet_cache_misses,
               perf->compiled_stylesheet_cache_stores,
               perf->compiled_stylesheet_cache_evictions,
               perf->compiled_stylesheet_cache_unmarked_skips,
               perf->compiled_stylesheet_cache_generation_skips,
               perf->compiled_stylesheet_cache_size_skips,
               perf->compiled_stylesheet_cache_pressure_skips,
               css->parsed_ir_hits, css->parsed_ir_misses,
               css->parsed_ir_stores, css->compiled_fragment_hits,
               css->compiled_fragment_misses,
               sheet->style_sources_bounded_out
                   && sheet->style_source_count == 0 ? 1u : 0u,
               sheet->style_sources_bounded_out ? 1u : 0u,
               (unsigned) sheet->style_source_count,
               (unsigned) sheet->scopes.adopted_source_count,
               sheet->scopes.adopted_scopes_failed ? 1u : 0u, sheet->count,
               perf->layout_reuse_full_resets,
               perf->layout_reuse_scoped_invalidations,
               perf->layout_reuse_style_hits, perf->layout_reuse_style_misses,
               perf->fast_relayouts, perf->full_relayouts,
               perf->focus_outline_relayout_skips,
               perf->focus_paint_relayout_skips,
               perf->compiled_stylesheet_cache_head_hits,
               perf->compiled_stylesheet_cache_head_refusals);
    }
    printf("tilefinch-input-script-js: mark=%s discovered=%zu attempted=%zu "
           "loaded=%zu failed=%zu bytecode=%zu/%zu/%zu "
           "dynamic=%zu/%zu/%zu/%zu/%zu/%zu/%zu pending=%zu "
           "compile-us=%llu/%llu/%llu/%llu execute-us=%llu/%llu/%llu/%llu "
           "summary=\"%.96s\" error=\"%.160s\"\n",
           mark, navigation->script_discovered,
           navigation->script_attempted, navigation->script_loaded,
           navigation->script_failed,
           page->script_result.external_script_bytecode_cache_hits,
           page->script_result.external_script_bytecode_cache_misses,
           page->script_result.external_script_bytecode_cache_restore_failures,
           page->script_result.dynamic_scripts_queued,
           page->script_result.dynamic_scripts_started,
           page->script_result.dynamic_scripts_completed,
           page->script_result.dynamic_scripts_failed,
           page->script_result.dynamic_scripts_cache_hits,
           page->script_result.dynamic_scripts_quota_rejected,
           page->script_result.dynamic_script_bytes,
           page->script_result.pending_tasks,
           (unsigned long long) page->script_result.compile_us[1],
           (unsigned long long) page->script_result.compile_us[2],
           (unsigned long long) page->script_result.compile_us[3],
           (unsigned long long) page->script_result.compile_us[0],
           (unsigned long long) page->script_result.execute_us[1],
           (unsigned long long) page->script_result.execute_us[2],
           (unsigned long long) page->script_result.execute_us[3],
           (unsigned long long) page->script_result.execute_us[0],
           page->script_result.summary, page->script_result.error);
    printf("tilefinch-input-offline-app: mark=%s deferred-pending=%zu "
           "deferred-failures=%zu\n", mark,
           browser_session_offline_deferred_pending(
               navigation->browser_session),
           navigation->browser_session == NULL ? 0u
               : navigation->browser_session->offline_deferred_failures);
    if (page->runtime != NULL) {
        ScriptHeapGrowth growth;
        script_runtime_heap_growth(page->runtime, &growth);
        printf("tilefinch-input-script-heap: mark=%s floor=%zu limit=%zu "
               "peak-limit=%zu raises=%zu pregrows=%zu refusals=%zu "
               "returns=%zu source=%zu/%zu source-raises=%zu "
               "lazy-failures=%zu reentrant-checkpoints=%zu\n",
               mark, growth.floor, growth.limit, growth.peak_limit,
               growth.raises, growth.pregrows, growth.refusals,
               growth.returns,
               growth.source_committed, growth.source_limit,
               growth.source_raises, growth.lazy_compile_failures,
               growth.reentrant_checkpoints);
        ScriptDomHandleCounters handles;
        script_runtime_dom_handle_counters(page->runtime, &handles);
        printf("tilefinch-input-dom-handles: mark=%s live=%zu peak=%zu "
               "capacity=%zu growths=%zu growth-refusals=%zu "
               "exhaustions=%zu connected-releases=%zu "
               "connected-preserves=%zu\n",
               mark, handles.live, handles.peak, handles.capacity,
               handles.growths, handles.growth_refusals,
               handles.exhaustions, handles.connected_releases,
               handles.connected_preserves);
        printf("tilefinch-input-script-gc: mark=%s collections=%zu "
               "threshold=%zu max-advance=%zu max-checkpoint=%zu "
               "starved=%zu backoffs=%zu gc-us=%llu live=%zu\n",
               mark, growth.collections, growth.threshold_collections,
               growth.max_advance_collections,
               growth.max_checkpoint_collections, growth.pacing_starved,
               growth.pacing_backoffs,
               (unsigned long long) growth.collection_us,
               script_runtime_heap_used(page->runtime));
    }
    /* The script time since the previous mark, by function: the page
       realm, then each child frame's realm (they have their own). */
    script_runtime_profile_report(page->runtime, mark);
    for (size_t i = 0; i < page->frame_count; i++) {
        const NavigationFrame *frame = page->frames[i];
        if (!frame->loaded || frame->runtime == NULL) continue;
        char frame_label[96];
        snprintf(frame_label, sizeof(frame_label), "%.64s.frame%zu", mark, i);
        script_runtime_profile_report(frame->runtime, frame_label);
    }
    /* Unhandled rejections carry the page's startup failures (chatgpt.com's
       client swallows none of them into window errors). */
    printf("tilefinch-input-script-rejections: mark=%s unhandled=%zu "
           "created=%zu handled=%zu last=\"%.600s\"\n",
           mark, page->script_result.promise_rejections,
           page->script_result.promise_rejections_created,
           page->script_result.promise_rejections_handled,
           page->script_result.last_promise_rejection);
    {
        size_t prefetches = 0, prefetch_hits = 0;
        script_loader_module_prefetch_totals(&prefetches, &prefetch_hits);
        printf("tilefinch-input-script-prefetch: mark=%s started=%zu "
               "consumed=%zu\n", mark, prefetches, prefetch_hits);
    }
    if (fetch_trace_active()) {
        uint64_t opens = 0, reads = 0, bytes = 0, io_us = 0;
        fetch_trace_replay_io(&opens, &reads, &bytes, &io_us);
        printf("tilefinch-trace-replay-io: mark=%s opens=%llu reads=%llu "
               "bytes=%llu us=%llu\n", mark, (unsigned long long) opens,
               (unsigned long long) reads, (unsigned long long) bytes,
               (unsigned long long) io_us);
    }
    printf("tilefinch-input-script-modules: mark=%s compiled=%zu "
           "compile-us=%llu restored=%zu restore-us=%llu misses=%zu "
           "stores=%zu skips=%zu restore-failures=%zu restored-bytes=%zu "
           "disk-hits=%zu disk-load-us=%llu classic-hits=%zu "
           "classic-misses=%zu "
           "key-us=%llu parse-us=%llu store-us=%llu source-bytes=%llu "
           "fetch-us=%llu disk-queued=%zu disk-queued-bytes=%zu\n",
           mark,
           page->script_result.module_compile_count,
           page->script_result.module_compile_us,
           page->script_result.module_bytecode_cache_hits,
           page->script_result.module_bytecode_restore_us,
           page->script_result.module_bytecode_cache_misses,
           page->script_result.module_bytecode_cache_stores,
           page->script_result.module_bytecode_cache_admission_skips,
           page->script_result.module_bytecode_cache_restore_failures,
           page->script_result.module_bytecode_cache_bytes,
           page->script_result.script_bytecode_disk_hits,
           page->script_result.script_bytecode_disk_load_us,
           page->script_result.external_script_bytecode_cache_hits,
           page->script_result.external_script_bytecode_cache_misses,
           page->script_result.module_key_us,
           page->script_result.module_parse_us,
           page->script_result.module_store_us,
           page->script_result.module_source_bytes,
           page->script_result.module_fetch_us,
           page->script_result.module_bytecode_cache_disk_queued,
           page->script_result.module_bytecode_cache_disk_queued_bytes);
    /* Compiled-script caches: the classic table (with its idle-time
       stores) and the persistent tier, so a device run shows compile,
       restore, store and Memory Stick (or host0) activity. Compile totals
       cover every compile of the page realm (inline and lazy factories
       too); classic-* and disk-* are the external-script caches. */
    {
        const ScriptResult *js = &page->script_result;
        BrowserScriptDiskStats disk;
        browser_session_script_disk_stats(navigation->browser_session,
                                          &disk);
        printf("tilefinch-script-cache: mark=%s compiles=%zu "
               "compile-bytes=%zu compile-us=%llu classic-hits=%zu "
               "classic-misses=%zu classic-pending-hits=%zu "
               "classic-deferred=%zu classic-stores=%zu "
               "classic-stored-bytes=%zu classic-dropped=%zu "
               "classic-skips=%zu classic-restore-failures=%zu "
               "classic-restore-us=%llu classic-store-us=%llu "
               "classic-idle-store-us=%llu module-hits=%zu "
               "module-misses=%zu tier=%s disk-hits=%zu disk-load-us=%llu "
               "disk-reads=%zu disk-read-bytes=%llu disk-promoted=%zu "
               "disk-index-reads=%zu disk-index-misses=%zu "
               "disk-read-us=%llu disk-verify-us=%llu disk-writes=%zu "
               "disk-written-bytes=%llu disk-write-us=%llu "
               "disk-index-writes=%zu disk-rejects=%zu disk-removed=%zu "
               "disk-evictions=%zu disk-skipped=%zu disk-write-failures=%zu "
               "disk-files=%zu disk-bytes=%llu disk-queued=%zu "
               "disk-queued-bytes=%llu disk-queue-drops=%zu "
               "disk-direct-reads=%zu\n",
               mark, js->host_compile_attempts, js->host_compile_source_bytes,
               (unsigned long long) js->host_compile_total_us,
               js->external_script_bytecode_cache_hits,
               js->external_script_bytecode_cache_misses,
               js->external_script_bytecode_pending_hits,
               js->external_script_bytecode_deferred,
               js->external_script_bytecode_cache_stores,
               js->external_script_bytecode_cache_stored_bytes,
               js->external_script_bytecode_deferred_dropped,
               js->external_script_bytecode_cache_admission_skips,
               js->external_script_bytecode_cache_restore_failures,
               js->external_script_bytecode_restore_us,
               js->external_script_bytecode_store_us,
               js->external_script_bytecode_idle_store_us,
               js->module_bytecode_cache_hits,
               js->module_bytecode_cache_misses,
               !browser_session_script_disk_enabled(
                       navigation->browser_session) ? "off"
                   : browser_session_script_disk_writable(
                         navigation->browser_session) ? "write" : "read",
               js->script_bytecode_disk_hits,
               js->script_bytecode_disk_load_us, disk.reads,
               (unsigned long long) disk.read_bytes, disk.promoted,
               disk.index_reads, disk.index_misses,
               (unsigned long long) (disk.read_ns / 1000u),
               (unsigned long long) (disk.verify_ns / 1000u), disk.writes,
               (unsigned long long) disk.written_bytes,
               (unsigned long long) (disk.write_ns / 1000u),
               disk.index_writes, disk.rejects, disk.removed,
               disk.evictions, disk.skipped, disk.write_failures,
               disk.files, (unsigned long long) disk.bytes, disk.queued,
               (unsigned long long) disk.queued_bytes, disk.queue_drops,
               disk.direct_reads);
    }
    /* Deterministic work counts for the document (LAB_USAGE.md, "Work
       vector"): the same record the host lab prints. */
    tilefinch_work_print(mark, navigation);
    printf("tilefinch-input-script-network: mark=%s requests=%zu "
           "failures=%zu status=%ld async=%zu/%zu/%zu/%zu/%zu "
           "form-submit=%d last-url=\"%.160s\"\n",
           mark, page->script_result.network_requests,
           page->script_result.network_failures,
           page->script_result.last_network_status,
           page->script_result.async_network_queued,
           page->script_result.async_network_completed,
           page->script_result.async_network_quota_rejected,
           page->script_result.async_network_cancelled,
           page->script_result.async_network_timed_out,
           page->script_result.form_submission_requested ? 1 : 0,
           page->script_result.last_network_url);
    if (psp_input_script_mark_js[0] != '\0' && page->runtime != NULL) {
        int written = snprintf(
            psp_input_script_mark_js_program,
            sizeof(psp_input_script_mark_js_program),
            "globalThis.__tfMark=%s%.64s%s;"
            "__tilefinchClipboardWrite(String((function(){%s\n})()));",
            "\"", mark, "\"", psp_input_script_mark_js);
        memset(&psp_input_script_mark_js_result, 0,
               sizeof(psp_input_script_mark_js_result));
        bool ok = written > 0
            && (size_t) written < sizeof(psp_input_script_mark_js_program)
            && script_runtime_evaluate_diagnostic(
                   page->runtime, psp_input_script_mark_js_program,
                   "<mark-js>", &psp_input_script_mark_js_result);
        printf("tilefinch-input-script-mark-js: mark=%s ok=%d "
               "value=\"%.1500s\" error=\"%.300s\"\n", mark, ok ? 1 : 0,
               psp_input_script_mark_js_result.last_clipboard_text,
               psp_input_script_mark_js_result.error);
    }
    printf("tilefinch-input-script-images: mark=%s cursor=%zu/%zu "
           "job=%d batch=%u attempts=%zu loaded=%zu failed=%zu "
           "bytes=%zu/%zu progress=%zu/%zu/%zu "
           "fetch-failures=%zu/%zu/%zu/%zu/%zu/%zu "
           "idle=%zu/%zu/%zu/%zu\n",
           mark, page->deferred_image_cursor, page->deferred_image_count,
           page->deferred_image_job != NULL ? 1 : 0,
           (unsigned) page->deferred_image_batch_count,
           images->attempted, images->loaded, images->failed,
           images->encoded_bytes, images->decoded_bytes,
           images->progress_samples, images->progress_events,
           images->progress_bytes,
           images->fetch_failures_http_4xx,
           images->fetch_failures_http_5xx,
           images->fetch_failures_timeout,
           images->fetch_failures_cancelled,
           images->fetch_failures_quota,
           images->fetch_failures_transport,
           navigation->performance.background_image_batches,
           navigation->performance.background_images_loaded,
           navigation->performance.background_image_relayouts,
           navigation->performance.background_image_failures);
}

/*
 * Media controls bypass PspUiIntent and are dispatched through their own
 * receiver.  Record that seam explicitly: a controller trace which only says
 * "Right was pressed" cannot prove autoplay was active, that the highlighted
 * seek target advanced while a preview job was in flight, or that the final
 * seek returned to playback.  Marks and actions are deliberately sparse, so
 * this adds no per-frame log traffic to a device run.
 */
void psp_input_script_observe_media(
    const PspUiMediaIntent *intent, const PspUiMediaState *media)
{
    if (!psp_input_script_armed(&psp_input_script) || media == NULL) return;
    psp_input_script_set_media_question(
        &psp_input_script,
        media->visible && media->failed && media->insecure_audio_offer,
        media->visible && media->playing && !media->resolving
            && !media->failed && media->current_time_us != 0);
    /* A fixed live wait can expire during decoder startup and send Select
       to the loading screen instead of the player. Native media readiness is
       deliberately independent of author JavaScript and loading duration. */
    if (psp_input_script_awaiting_condition(&psp_input_script)
        && psp_input_script_until_directive("@media-playing")
        && media->visible && media->playing && !media->resolving
        && !media->failed && !media->buffering && !media->seek_in_progress
        && media->current_time_us != 0) {
        printf("tilefinch-input-script: until-met step=%u native=media-playing at-us=%llu\n",
               (unsigned) psp_input_script.step,
               (unsigned long long) sceKernelGetSystemTimeWide());
        psp_input_script_satisfy_condition(&psp_input_script);
    }
    const char *mark = psp_input_script_mark(&psp_input_script);
    if (mark != NULL) {
        printf("tilefinch-input-script-media: mark=%s step=%u "
               "visible=%d playing=%d resolving=%d failed=%d buffering=%d "
               "preview=%d current=%lluus target=%lluus duration=%lluus "
               "clockwise=%d crop=%d seeking=%d\n",
               mark, (unsigned) psp_input_script.step,
               media->visible ? 1 : 0, media->playing ? 1 : 0,
               media->resolving ? 1 : 0, media->failed ? 1 : 0,
               media->buffering ? 1 : 0,
               media->seek_preview_active ? 1 : 0,
               (unsigned long long) media->current_time_us,
               (unsigned long long) media->seek_preview_time_us,
               (unsigned long long) media->duration_us,
               media->presentation != NULL && media->presentation->clockwise,
               media->presentation != NULL && media->presentation->portrait_crop,
               media->seek_in_progress ? 1 : 0);
    }
    if (intent == NULL || intent->action == PSP_UI_MEDIA_ACTION_NONE) return;
    printf("tilefinch-input-script-media: step=%u action=%s "
           "requested=%lluus visible=%d playing=%d resolving=%d preview=%d "
           "current=%lluus target=%lluus\n",
           (unsigned) psp_input_script_last_press_step,
           psp_media_action_name(intent->action),
           (unsigned long long) intent->seek_time_us,
           media->visible ? 1 : 0, media->playing ? 1 : 0,
           media->resolving ? 1 : 0,
           media->seek_preview_active ? 1 : 0,
           (unsigned long long) media->current_time_us,
           (unsigned long long) media->seek_preview_time_us);
}

void psp_input_script_observe_gamepad(
    bool connected, uint32_t buttons, int16_t axis_x, int16_t axis_y,
    bool published)
{
    if (!psp_input_script_armed(&psp_input_script)) return;
    if (connected && !psp_input_gamepad_was_connected)
        psp_input_gamepad_connections++;
    psp_input_gamepad_was_connected = connected;
    if (!connected) return;
    psp_input_gamepad_connected_frames++;
    if (published) psp_input_gamepad_publications++;
    if (buttons != 0u) {
        psp_input_gamepad_button_frames++;
        psp_input_gamepad_buttons_seen |= buttons;
    }
    if (axis_x != 0 || axis_y != 0) psp_input_gamepad_analog_frames++;
    if (axis_x < psp_input_gamepad_axis_x_min)
        psp_input_gamepad_axis_x_min = axis_x;
    if (axis_x > psp_input_gamepad_axis_x_max)
        psp_input_gamepad_axis_x_max = axis_x;
    if (axis_y < psp_input_gamepad_axis_y_min)
        psp_input_gamepad_axis_y_min = axis_y;
    if (axis_y > psp_input_gamepad_axis_y_max)
        psp_input_gamepad_axis_y_max = axis_y;
}

uint16_t psp_input_script_diagnostic_step(void)
{
    return psp_input_script.step;
}

uint32_t psp_input_script_diagnostic_buttons(void)
{
    return psp_input_script_previous_buttons;
}

void psp_input_script_capture_named(
    const char *mark, const uint16_t *frame, size_t pixels,
    size_t stride_pixels)
{
    if (mark == NULL || frame == NULL
        || psp_input_script_capture_count >= PSP_INPUT_SCRIPT_CAPTURE_LIMIT
        || stride_pixels < PSP_SCREEN_WIDTH
        || pixels < stride_pixels * (size_t) PSP_SCREEN_HEIGHT) return;
    /* The callback supervisor can observe one live MARK for several 16 ms
       ticks while the browser thread is busy. A mark names a checkpoint, not
       a frame sequence: retain its first image once so repeated observations
       cannot consume all three slots before the named cancel acknowledgement
       is presented. */
    for (size_t at = 0; at < psp_input_script_capture_count; at++) {
        if (strcmp(psp_input_script_captures[at].mark, mark) == 0) return;
    }
    PspInputScriptCapture *capture =
        &psp_input_script_captures[psp_input_script_capture_count++];
    snprintf(capture->mark, sizeof(capture->mark), "%s", mark);
    printf("tilefinch-input-capture: mark=%s at-us=%llu\n", mark,
           (unsigned long long) sceKernelGetSystemTimeWide());
    for (size_t y = 0; y < PSP_INPUT_SCRIPT_CAPTURE_HEIGHT; y++) {
        const uint16_t *source = frame + (y * 2u) * stride_pixels;
        uint8_t *destination = capture->pixels
            + y * PSP_INPUT_SCRIPT_CAPTURE_WIDTH;
        for (size_t x = 0; x < PSP_INPUT_SCRIPT_CAPTURE_WIDTH; x++) {
            uint16_t pixel = source[x * 2u];
            destination[x] = (uint8_t) (
                (tilefinch_rgb565_red_code(pixel) >> 2u) << 5u
                | (tilefinch_rgb565_green_code(pixel) >> 3u) << 2u
                | (tilefinch_rgb565_blue_code(pixel) >> 3u));
        }
    }
}

void psp_input_script_capture_live_mark(
    const uint16_t *frame, size_t pixels, size_t stride_pixels)
{
    if (!psp_input_script_pending_capture_valid) return;
    psp_input_script_capture_named(
        psp_input_script_pending_capture_mark, frame, pixels, stride_pixels);
    psp_input_script_pending_capture_mark[0] = '\0';
    psp_input_script_pending_capture_valid = false;
}

static uint32_t psp_subtitle_burst_hash_string(const char *text)
{
    uint32_t hash = UINT32_C(2166136261);
    if (text == NULL) return hash;
    for (size_t at = 0; at < PSP_UI_MEDIA_SUBTITLE_TEXT_CAPACITY
         && text[at] != '\0'; at++) {
        hash = (hash ^ (unsigned char) text[at]) * UINT32_C(16777619);
    }
    return hash;
}

static void psp_subtitle_burst_sample(
    PspSubtitleBurstFrame *capture, const PspUiMediaState *media,
    const uint16_t *pixels_565, const uint32_t *pixels_8888,
    size_t stride_pixels, bool video_surface, unsigned buffer_index,
    bool skipped, bool supervisor, const MediaVideoFrame *frame,
    const PspMediaPresentRecord *records, size_t record_count)
{
    memset(capture, 0, sizeof(*capture));
    capture->captured_us = sceKernelGetSystemTimeWide();
    capture->buffer_index = (uint8_t) buffer_index;
    capture->video_surface = video_surface;
    capture->skipped = skipped;
    capture->supervisor = supervisor;
    if (frame != NULL) {
        capture->frame_identity = frame->identity;
        capture->frame_epoch = frame->epoch;
        capture->frame_generation = frame->generation;
    }
    const char *subtitle = media != NULL && media->presentation != NULL
        ? media->presentation->subtitle_text : "";
    capture->subtitle_hash = psp_subtitle_burst_hash_string(subtitle);
    snprintf(capture->subtitle, sizeof(capture->subtitle), "%.*s",
             (int) sizeof(capture->subtitle) - 1, subtitle);
    for (size_t at = 0; capture->subtitle[at] != '\0'; at++) {
        unsigned char ch = (unsigned char) capture->subtitle[at];
        if (ch < 0x20u || ch == 0x7fu) capture->subtitle[at] = ' ';
    }
    if (media != NULL) {
        if (media->controls_visible) capture->ui_flags |= 1u << 0;
        if (media->buffering) capture->ui_flags |= 1u << 1;
        if (media->playing) capture->ui_flags |= 1u << 2;
        if (media->resolving) capture->ui_flags |= 1u << 3;
        if (media->seek_in_progress) capture->ui_flags |= 1u << 4;
    }
    if (records != NULL) {
        if (record_count > PSP_DISPLAY_PAGE_BUFFER_COUNT)
            record_count = PSP_DISPLAY_PAGE_BUFFER_COUNT;
        for (size_t at = 0; at < record_count; at++) {
            capture->record_identity[at] = records[at].identity;
            capture->record_buffer[at] = records[at].buffer_index;
            if (records[at].valid)
                capture->record_valid_mask |= (uint8_t) (1u << at);
        }
    }

    capture->capture_top = (uint8_t) (
        media != NULL && media->controls_visible
            ? PSP_SUBTITLE_BURST_CONTROLS_TOP
            : PSP_SUBTITLE_BURST_PLAIN_TOP);
    uint32_t pixel_hash = UINT32_C(2166136261);
    for (size_t y = 0; y < PSP_SUBTITLE_BURST_HEIGHT; y++) {
        size_t source_y = capture->capture_top + y;
        uint8_t *destination = capture->pixels
            + y * PSP_SUBTITLE_BURST_WIDTH;
        for (size_t x = 0; x < PSP_SUBTITLE_BURST_WIDTH; x++) {
            size_t source_x = PSP_SUBTITLE_BURST_LEFT + x;
            uint8_t packed;
            if (video_surface) {
                const unsigned char *rgba = (const unsigned char *)
                    &pixels_8888[source_y * stride_pixels + source_x];
                packed = (uint8_t) ((rgba[0] & 0xe0u)
                    | ((rgba[1] >> 3u) & 0x1cu)
                    | (rgba[2] >> 6u));
            } else {
                uint16_t pixel =
                    pixels_565[source_y * stride_pixels + source_x];
                packed = (uint8_t) (
                    (tilefinch_rgb565_red_code(pixel) >> 2u) << 5u
                    | (tilefinch_rgb565_green_code(pixel) >> 3u) << 2u
                    | (tilefinch_rgb565_blue_code(pixel) >> 3u));
            }
            destination[x] = packed;
            pixel_hash = (pixel_hash ^ packed) * UINT32_C(16777619);
        }
    }
    capture->pixel_hash = pixel_hash;
}

void psp_input_script_capture_media_present(
    const PspUiMediaState *media, const uint16_t *pixels_565,
    const uint32_t *pixels_8888, size_t stride_pixels,
    bool video_surface, unsigned buffer_index, bool skipped,
    bool supervisor, const MediaVideoFrame *frame,
    const PspMediaPresentRecord *records, size_t record_count)
{
    if (!psp_input_script_armed(&psp_input_script)
        || media == NULL || stride_pixels < PSP_SCREEN_WIDTH
        || (video_surface ? pixels_8888 == NULL : pixels_565 == NULL)
        || psp_subtitle_burst_count == PSP_SUBTITLE_BURST_LIMIT)
        return;

    /* Counted to the end of this function (s-subtitle, inside s-probe). */
    MEDIA_SWDEC_CPU_BEGIN(MEDIA_SWDEC_CPU_SUBTITLE);
    /* A publish's pixels are kept only if it can enter a burst: inside one,
       as its first frame (a captioned publish), or as its second (any
       publish after a captioned one). An uncaptioned publish outside all
       three leaves only "no caption" as the preceding publish, so the strip
       is not read. Before the first caption this is every publish. */
    const char *subtitle = media->presentation != NULL
        ? media->presentation->subtitle_text : "";
    if (subtitle[0] == '\0' && psp_subtitle_burst_remaining == 0
        && !(psp_subtitle_previous_valid
             && psp_subtitle_previous->subtitle[0] != '\0')) {
        psp_subtitle_previous->subtitle[0] = '\0';
        psp_subtitle_previous_valid = true;
        MEDIA_SWDEC_CPU_END(MEDIA_SWDEC_CPU_SUBTITLE);
        return;
    }
    PspSubtitleBurstFrame *current = psp_subtitle_current;
    psp_subtitle_burst_sample(
        current, media, pixels_565, pixels_8888, stride_pixels,
        video_surface, buffer_index, skipped, supervisor, frame,
        records, record_count);
    bool nonempty = current->subtitle[0] != '\0';
    if (!psp_subtitle_seen_nonempty) {
        if (nonempty) psp_subtitle_seen_nonempty = true;
    } else if (psp_subtitle_burst_remaining == 0
               && psp_subtitle_previous_valid
               && psp_subtitle_previous->subtitle[0] != '\0'
               && current->subtitle_hash
                      != psp_subtitle_previous->subtitle_hash) {
        psp_subtitle_burst[0] = *psp_subtitle_previous;
        psp_subtitle_burst[1] = *current;
        psp_subtitle_burst_count = 2u;
        psp_subtitle_burst_remaining = PSP_SUBTITLE_BURST_LIMIT - 2u;
    } else if (psp_subtitle_burst_remaining != 0) {
        psp_subtitle_burst[psp_subtitle_burst_count++] = *current;
        psp_subtitle_burst_remaining--;
    }
    if (psp_subtitle_burst_remaining != 0 || psp_subtitle_burst_count == 0) {
        psp_subtitle_current = psp_subtitle_previous;
        psp_subtitle_previous = current;
        psp_subtitle_previous_valid = true;
    }
    MEDIA_SWDEC_CPU_END(MEDIA_SWDEC_CPU_SUBTITLE);
}

static bool psp_subtitle_burst_path(
    const char *name, char *path, size_t path_size)
{
    if (name == NULL || path == NULL || path_size == 0) return false;
    if (psp_input_script_install_paths.slotted) {
        return tilefinch_install_data_path(
            &psp_input_script_install_paths, name, path, path_size);
    }
    return psp_sibling_path(path, path_size, psp_input_script_argv0, name);
}

static bool psp_subtitle_burst_write_frame(
    const PspSubtitleBurstFrame *capture, size_t index)
{
    char name[64];
    snprintf(name, sizeof(name), "frame-subtitle-burst-%02u.ppm",
             (unsigned) index);
    char path[TILEFINCH_INSTALL_PATH_LIMIT];
    if (!psp_subtitle_burst_path(name, path, sizeof(path))) return false;
    FILE *file = fopen(path, "wb");
    if (file == NULL) return false;
    bool okay = fprintf(
        file, "P6\n%u %u\n255\n",
        PSP_SUBTITLE_BURST_WIDTH, PSP_SUBTITLE_BURST_HEIGHT) > 0;
    uint8_t row[PSP_SUBTITLE_BURST_WIDTH * 3u];
    for (size_t y = 0; okay && y < PSP_SUBTITLE_BURST_HEIGHT; y++) {
        const uint8_t *source = capture->pixels
            + y * PSP_SUBTITLE_BURST_WIDTH;
        for (size_t x = 0; x < PSP_SUBTITLE_BURST_WIDTH; x++) {
            uint8_t pixel = source[x];
            row[x * 3u] = (uint8_t) (((pixel >> 5) & 7u) * 255u / 7u);
            row[x * 3u + 1u] =
                (uint8_t) (((pixel >> 2) & 7u) * 255u / 7u);
            row[x * 3u + 2u] = (uint8_t) ((pixel & 3u) * 255u / 3u);
        }
        okay = fwrite(row, 1u, sizeof(row), file) == sizeof(row);
    }
    return fclose(file) == 0 && okay;
}

static bool psp_subtitle_burst_write_metadata(void)
{
    char path[TILEFINCH_INSTALL_PATH_LIMIT];
    if (!psp_subtitle_burst_path(
            "frame-subtitle-burst.txt", path, sizeof(path))) return false;
    FILE *file = fopen(path, "wb");
    if (file == NULL) return false;
    bool okay = fprintf(
        file, "tilefinch-subtitle-burst-v2\n"
              "frames=%u left=%u width=%u height=%u step=1\n",
        (unsigned) psp_subtitle_burst_count,
        (unsigned) PSP_SUBTITLE_BURST_LEFT,
        (unsigned) PSP_SUBTITLE_BURST_WIDTH,
        (unsigned) PSP_SUBTITLE_BURST_HEIGHT) > 0;
    for (size_t at = 0; okay && at < psp_subtitle_burst_count; at++) {
        const PspSubtitleBurstFrame *capture = &psp_subtitle_burst[at];
        okay = fprintf(
            file,
            "frame=%u us=%llu top=%u source=%s surface=%s buffer=%u "
            "skipped=%u "
            "ui=0x%02x frame-id=%llu epoch=%llu generation=%lu "
            "subtitle-hash=0x%08lx pixel-hash=0x%08lx records=0x%02x "
            "record-buffers=%u/%u/%u record-identities=%llu/%llu/%llu "
            "subtitle=%s\n",
            (unsigned) at, (unsigned long long) capture->captured_us,
            (unsigned) capture->capture_top,
            capture->supervisor ? "supervisor" : "ordinary",
            capture->video_surface ? "8888" : "565",
            (unsigned) capture->buffer_index,
            capture->skipped ? 1u : 0u,
            (unsigned) capture->ui_flags,
            (unsigned long long) capture->frame_identity,
            (unsigned long long) capture->frame_epoch,
            (unsigned long) capture->frame_generation,
            (unsigned long) capture->subtitle_hash,
            (unsigned long) capture->pixel_hash,
            (unsigned) capture->record_valid_mask,
            (unsigned) capture->record_buffer[0],
            (unsigned) capture->record_buffer[1],
            (unsigned) capture->record_buffer[2],
            (unsigned long long) capture->record_identity[0],
            (unsigned long long) capture->record_identity[1],
            (unsigned long long) capture->record_identity[2],
            capture->subtitle) > 0;
    }
    return fclose(file) == 0 && okay;
}

static bool psp_input_script_write_capture(
    const PspInputScriptCapture *capture)
{
    char safe_mark[PSP_INPUT_SCRIPT_MARK_CAPACITY];
    size_t length = strlen(capture->mark);
    if (length == 0 || length >= sizeof(safe_mark)) return false;
    for (size_t at = 0; at < length; at++) {
        char ch = capture->mark[at];
        safe_mark[at] = (ch >= 'a' && ch <= 'z')
                || (ch >= 'A' && ch <= 'Z')
                || (ch >= '0' && ch <= '9') || ch == '-' || ch == '_'
            ? ch : '_';
    }
    safe_mark[length] = '\0';
    char name[64];
    snprintf(name, sizeof(name), "frame-mark-%s.ppm", safe_mark);
    char path[TILEFINCH_INSTALL_PATH_LIMIT];
    bool resolved;
    if (psp_input_script_install_paths.slotted) {
        resolved = tilefinch_install_data_path(
            &psp_input_script_install_paths, name, path, sizeof(path));
    } else {
        resolved = psp_sibling_path(
            path, sizeof(path), psp_input_script_argv0, name);
    }
    if (!resolved) return false;
    FILE *file = fopen(path, "wb");
    if (file == NULL) return false;
    bool okay = fprintf(
        file, "P6\n%u %u\n255\n",
        PSP_INPUT_SCRIPT_CAPTURE_WIDTH,
        PSP_INPUT_SCRIPT_CAPTURE_HEIGHT) > 0;
    uint8_t row[PSP_INPUT_SCRIPT_CAPTURE_WIDTH * 3u];
    for (size_t y = 0; okay && y < PSP_INPUT_SCRIPT_CAPTURE_HEIGHT; y++) {
        const uint8_t *source = capture->pixels
            + y * PSP_INPUT_SCRIPT_CAPTURE_WIDTH;
        for (size_t x = 0; x < PSP_INPUT_SCRIPT_CAPTURE_WIDTH; x++) {
            uint8_t pixel = source[x];
            row[x * 3u] = (uint8_t) (((pixel >> 5) & 7u) * 255u / 7u);
            row[x * 3u + 1u] =
                (uint8_t) (((pixel >> 2) & 7u) * 255u / 7u);
            row[x * 3u + 2u] = (uint8_t) ((pixel & 3u) * 255u / 3u);
        }
        okay = fwrite(row, 1u, sizeof(row), file) == sizeof(row);
    }
    return fclose(file) == 0 && okay;
}

void psp_input_script_summary(void)
{
    if (!psp_input_script_armed(&psp_input_script)) return;
    unsigned actions = 0;
    unsigned settings = 0;
    for (unsigned at = 1; at < PSP_INPUT_SCRIPT_ACTION_SLOTS; at++) {
        if (psp_input_script_action_hits[at] == 0) continue;
        actions++;
        printf("tilefinch-input-script: covered action=%s count=%u\n",
               psp_input_script_action_name((PspUiAction) at),
               (unsigned) psp_input_script_action_hits[at]);
    }
    for (unsigned at = 1; at < PSP_INPUT_SCRIPT_SETTING_SLOTS; at++) {
        if (psp_input_script_setting_hits[at] == 0) continue;
        settings++;
        printf("tilefinch-input-script: covered setting=%s count=%u\n",
               psp_input_script_setting_name((PspUiSettingId) at),
               (unsigned) psp_input_script_setting_hits[at]);
    }
    /*
     * `outcome` is the only claim this harness makes about itself, so it
     * reports what the stepper observed rather than that the steps were
     * attempted: a script that ran out of readiness says `stalled`, and a
     * script whose steps never began says `idle`. A script that drove the
     * menu's own EXIT row says so, because the app leaving first is the
     * intended ending there rather than a truncated run.
     */
    const char *outcome = psp_input_script.stalled
        ? "stalled"
        : (psp_input_script_saw_exit
               ? "exit-action"
               : (psp_input_script.reached_end
                      ? "complete"
                      : (psp_input_script_ever_ready
                             ? "interrupted" : "idle")));
    printf("tilefinch-input-script: outcome=%s steps=%u/%u frames=%u "
           "held-frames=%u actions=%u settings=%u\n",
           outcome, (unsigned) psp_input_script.step,
           (unsigned) psp_input_script.step_count,
           (unsigned) psp_input_script.ticks,
           (unsigned) psp_input_script.held_ticks,
           actions, settings);
    /*
     * The busy counters are telemetry about the machine, not about the
     * script: they count frames the browser was not ready to take a press
     * on, which is a function of how fast the host executed the work. The
     * same script crosses a different number of them on 333 MHz Allegrex
     * silicon than under PPSSPP, so a golden blessed on one would fail on
     * the other purely on timing. They keep their own prefix, which the
     * runner's trace extraction does not match, so they stay visible in the
     * validation log -- and the live-scenario gates still read them there --
     * without entering the compared trace.
     */
    printf("tilefinch-input-telemetry: busy-frames=%u busy-presses=%u\n",
           (unsigned) psp_input_script.busy_ticks,
           (unsigned) psp_input_script.busy_press_edges);
    printf("tilefinch-input-gamepad: connected-frames=%u button-frames=%u "
           "analog-frames=%u publications=%u connections=%u "
           "buttons=0x%08X axis-x=%d/%d axis-y=%d/%d\n",
           (unsigned) psp_input_gamepad_connected_frames,
           (unsigned) psp_input_gamepad_button_frames,
           (unsigned) psp_input_gamepad_analog_frames,
           (unsigned) psp_input_gamepad_publications,
           (unsigned) psp_input_gamepad_connections,
           (unsigned) psp_input_gamepad_buttons_seen,
           (int) psp_input_gamepad_axis_x_min,
           (int) psp_input_gamepad_axis_x_max,
           (int) psp_input_gamepad_axis_y_min,
           (int) psp_input_gamepad_axis_y_max);
    for (size_t at = 0; at < psp_input_script_capture_count; at++) {
        bool written = psp_input_script_write_capture(
            &psp_input_script_captures[at]);
        printf(
            "tilefinch-input-script: capture=%s written=%d size=%ux%u\n",
            psp_input_script_captures[at].mark, written ? 1 : 0,
            PSP_INPUT_SCRIPT_CAPTURE_WIDTH,
            PSP_INPUT_SCRIPT_CAPTURE_HEIGHT);
    }
    if (psp_subtitle_burst_count != 0) {
        bool metadata_written = psp_subtitle_burst_write_metadata();
        size_t frames_written = 0;
        for (size_t at = 0; at < psp_subtitle_burst_count; at++) {
            if (psp_subtitle_burst_write_frame(
                    &psp_subtitle_burst[at], at)) frames_written++;
        }
        printf("tilefinch-subtitle-burst: frames=%u/%u metadata=%d\n",
               (unsigned) frames_written,
               (unsigned) psp_subtitle_burst_count,
               metadata_written ? 1 : 0);
    }
}

void psp_input_script_page_actions(TilefinchView *page_view)
{
    if (psp_input_script_page_action(&psp_input_script)
        != PSP_INPUT_SCRIPT_PAGE_ACTION_FOCUS_MEDIA) return;
    TilefinchMediaFocusTarget target = tilefinch_media_focus(tilefinch_view_media_access(page_view));
    printf("tilefinch-input-script: step=%u action=focus-page-media "
           "target=%s\n", (unsigned) psp_input_script.step,
           psp_input_page_media_target_name(target));
}

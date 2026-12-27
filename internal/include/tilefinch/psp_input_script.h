#ifndef TILEFINCH_PSP_INPUT_SCRIPT_H
#define TILEFINCH_PSP_INPUT_SCRIPT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "tilefinch/psp_ui.h"

/*
 * A scripted controller source for the interactive loop.
 *
 * The browser's action dispatch and settings receivers can only be entered by
 * a button press, so the PPSSPP smoke exercises the dispatch seam without ever
 * reaching a case body. This replaces the sampled pad with a reviewable text
 * script so the same run happens the same way on PPSSPP and on a PSP-3000.
 *
 * Two properties make it an oracle rather than a demo:
 *
 *   - It produces PspUiInput directly, in PSP_UI_BUTTON_* space, so the same
 *     object drives psp_ui_update() on the host. A host test replays a script
 *     and diffs the intent trace with no emulator in the loop.
 *   - It advances on browser readiness rather than on wall-clock ticks. A
 *     `wait 8` means eight idle frames, not eight frames of whatever the
 *     emulator managed while a navigation was still in flight. Emulator and
 *     device therefore walk the identical step sequence.
 *
 * Nothing here knows about the PSP SDK; it is compiled for the host tests and
 * for the validation-logging EBOOT only.
 */

#define PSP_INPUT_SCRIPT_STEP_LIMIT 256u
#define PSP_INPUT_SCRIPT_MARK_CAPACITY 20u

/* Frames the browser may stay busy before a stalled script gives up. At the
   nominal 16 ms cadence this is about 30 s, far longer than any hermetic
   navigation and far shorter than a hung emulator session. A host that sets
   `now_us` has the limit measured as that much time (busy supervisors poll
   faster than frames); four times as many ticks still end a run whose clock
   stops. */
#define PSP_INPUT_SCRIPT_STALL_LIMIT 1800u
#define PSP_INPUT_SCRIPT_NOMINAL_FRAME_US 16000u

typedef enum {
    /* Idle frames: no buttons held. */
    PSP_INPUT_SCRIPT_STEP_WAIT = 0,
    /* Frames with `buttons` held; the first of them is the press edge. */
    PSP_INPUT_SCRIPT_STEP_HOLD,
    /* Alternating held/released frames: one press edge per pair. Menu
       navigation is mostly runs of the same press, and spelling each one as
       its own step would spend the step budget on `down`. */
    PSP_INPUT_SCRIPT_STEP_PRESS,
    /* One idle frame that also names a point in the log. */
    PSP_INPUT_SCRIPT_STEP_MARK,
    /* Frames with the analog stick held in a named cardinal direction. */
    PSP_INPUT_SCRIPT_STEP_ANALOG,
    /* Stop driving and leave through the ordinary report path. */
    PSP_INPUT_SCRIPT_STEP_END,
    /* Idle frames that end early once the host reports the script's page
       condition met: a bounded wait for readiness instead of a fixed one. */
    PSP_INPUT_SCRIPT_STEP_UNTIL,
    /* A press due after delay_ms of wall time; late sampling retains its
       original due time so response measurements include the polling gap. */
    PSP_INPUT_SCRIPT_STEP_TIMED_PRESS,
    /* One idle frame on which the host performs a named page action (see
       PspInputScriptPageAction). */
    PSP_INPUT_SCRIPT_STEP_PAGE_ACTION,
    /* answer-question: up to `ticks` idle frames waiting on the player.
       While a media question is pending (the unencrypted-audio "Play
       anyway?") it presses `buttons` as a tap; once the media is already
       playing, or the bound runs out, it ends without pressing. */
    PSP_INPUT_SCRIPT_STEP_ANSWER_QUESTION
} PspInputScriptStepKind;

typedef enum {
    PSP_INPUT_SCRIPT_QUESTION_NONE = 0,
    PSP_INPUT_SCRIPT_QUESTION_ANSWERED,
    PSP_INPUT_SCRIPT_QUESTION_NOT_ASKED,
    PSP_INPUT_SCRIPT_QUESTION_TIMED_OUT
} PspInputScriptQuestionOutcome;

typedef enum {
    PSP_INPUT_SCRIPT_PAGE_ACTION_NONE = 0,
    /* focus-page-media: focus what Play would act on (declared media card,
       playable author media, other author media). */
    PSP_INPUT_SCRIPT_PAGE_ACTION_FOCUS_MEDIA
} PspInputScriptPageAction;

typedef struct {
    uint8_t kind;
    bool advance_while_busy;
    bool advance_when_painted;
    bool advance_in_text_entry;
    uint16_t buttons;
    uint16_t ticks;
    uint16_t delay_ms;
    uint8_t analog_x;
    uint8_t analog_y;
    uint8_t page_action;
    char mark[PSP_INPUT_SCRIPT_MARK_CAPACITY];
} PspInputScriptStep;

typedef struct {
    PspInputScriptStep steps[PSP_INPUT_SCRIPT_STEP_LIMIT];
    uint16_t step_count;
    uint16_t step;
    uint16_t step_remaining;
    uint32_t ticks;
    uint32_t held_ticks;
    uint32_t busy_ticks;
    uint32_t busy_press_edges;
    uint32_t stall_limit;
    uint32_t stalled_ticks;
    uint64_t stall_started_us;
    bool armed;
    /* Timing runs must not block the next press on validation VRAM reads. */
    bool no_focus_hashes;
    bool finished;
    bool stalled;
    bool reached_end;
    /* Set by the host while the on-screen keyboard samples scripted input;
       -text steps advance only then. */
    bool text_entry_open;
    /* Set by the host when the current `until` step's condition holds; the
       step then ends on its next frame. */
    bool condition_met;
    /* Optional host clock for tap-after-live. Existing frame-based scripts
       never consult it. pressed_us is nonzero only on the emitted edge. */
    uint64_t now_us;
    uint64_t step_due_us;
    uint64_t next_step_due_us;
    uint64_t pressed_us;
    /* Borrowed from the current step for exactly the frame it fires on. */
    const char *mark;
    /* Likewise the current page-action step's action. */
    uint8_t page_action;
    /* Set by the host each frame from the visible player, for
       answer-question. */
    bool media_question_pending;
    bool media_playing;
    /* answer-question: its tap is under way. */
    bool question_pressing;
    /* The answer-question decision made on this frame, for the host's log
       (PspInputScriptQuestionOutcome; NONE on other frames). */
    uint8_t question_outcome;
} PspInputScript;

typedef void (*PspInputScriptWarning)(
    void *context, const char *path, size_t line_number, const char *reason);

void psp_input_script_reset(PspInputScript *script);

/*
 * Parses `text` (the whole script file) into `script`. Returns false and
 * leaves the script disarmed if any line is unusable, so a typo fails the run
 * instead of quietly skipping a step.
 */
bool psp_input_script_parse(
    PspInputScript *script, const char *text, const char *path,
    PspInputScriptWarning warning, void *warning_context);

bool psp_input_script_load(
    PspInputScript *script, const char *path,
    PspInputScriptWarning warning, void *warning_context);

bool psp_input_script_armed(const PspInputScript *script);

/* Completion can occur in a cooperative or modal receiver, not just the
   main loop. A physical-input handoff is deliberately not an exit request. */
bool psp_input_script_exit_pending(const PspInputScript *script);
/* End-of-script while a keyboard is open is a failed run. Emit its Select
   cancellation once so the modal receiver can unwind and report the failure. */
bool psp_input_script_cancel_exhausted_modal(
    PspInputScript *script, PspUiInput *input);

/* The player's state for answer-question; the host sets it every frame. */
void psp_input_script_set_media_question(
    PspInputScript *script, bool question_pending, bool playing);
PspInputScriptQuestionOutcome psp_input_script_question_outcome(
    const PspInputScript *script);

/* True while the current step is an `until` wait the host should test. */
bool psp_input_script_awaiting_condition(const PspInputScript *script);
void psp_input_script_satisfy_condition(PspInputScript *script);

/* End a run without marking its scripted `end` step as reached. */
void psp_input_script_interrupt(PspInputScript *script);

/*
 * Overwrites `input` with this frame's scripted state and returns true while
 * the script is still driving. `ready` false holds the cursor where it is and
 * emits neutral input, which is how the script waits out a navigation without
 * spending ordinary steps on it. Explicit `-live` commands instead spend
 * their frames in that state so cancellation and feedback latency can be
 * tested. The neutral release half of the tap that entered busy work may
 * drain first; no ordinary held edge or later ordinary step can. Returns
 * false once the script ends, reaches `end`, or stalls; the caller then
 * leaves through the ordinary report path.
 */
bool psp_input_script_advance(
    PspInputScript *script, PspUiInput *input, uint32_t previous_buttons,
    bool ready);

/* -page commands wait for a committed, painted page, but not completion of
   background resources. Cooperative callbacks must pass page_ready=false. */
bool psp_input_script_advance_with_page(
    PspInputScript *script, PspUiInput *input, uint32_t previous_buttons,
    bool ready, bool page_ready);

/* Finishing EOF belongs to the owner, after queued receiver actions drain.
   A cooperation callback may drive live steps but must defer this boundary. */
bool psp_input_script_eof_pending(const PspInputScript *script);

/* Non-NULL only on the frame a `mark` step fires. */
const char *psp_input_script_mark(const PspInputScript *script);
/* Non-NONE only on the frame a page-action step fires. */
PspInputScriptPageAction psp_input_script_page_action(
    const PspInputScript *script);

/* Stable short names for the log and the host trace. Kept here rather than in
   psp_ui.c so the shipping EBOOT never links the string tables. */
const char *psp_input_script_action_name(PspUiAction action);
const char *psp_input_script_setting_name(PspUiSettingId setting);
const char *psp_input_script_screen_name(PspUiScreen screen);
const char *psp_input_script_button_name(PspUiButton button);

#endif

/*
 * Host gate for the scripted-input harness.
 *
 * Two jobs, and it is worth being precise about the second one's limits:
 *
 *   1. The parser and stepper. Malformed scripts must be rejected rather than
 *      silently skipped, `press` must expand to one press edge per pair, and
 *      the readiness gate must hold the cursor rather than spend steps.
 *
 *   2. A replay of the checked-in scenario through psp_ui_update(), diffed
 *      against a golden trace. This proves the button sequence still reaches
 *      the menu rows and option rows it names -- a renumbered menu breaks it
 *      here, in a second, instead of in an emulator run.
 *
 * What it deliberately does NOT prove: that the action and settings receivers
 * did anything. Those live in the PSP-only TUs and need an engine. The device
 * golden under scripts/run-ppsspp-input-script.sh is the oracle for that, and
 * this trace is only the frontend half of the same run. The one piece of the
 * frontend the loop owns rather than psp_ui_update -- opening COLLECTIONS on
 * the three SHOW_* actions -- is mirrored below so the second half of the
 * scenario replays against a plausible surface instead of a stale page.
 */
#include "tilefinch/psp_input_script.h"
#include "tilefinch/psp_ui.h"
#include "../src/psp_log_capture.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(condition) do { \
    if (!(condition)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition); \
        return false; \
    } \
} while (0)

static size_t warning_count;
static char last_warning[128];

static bool test_timing_log_capture(void)
{
    PspLogCapture capture = {0};
    CHECK(psp_log_capture_append(&capture, "first\n", 6));
    CHECK(capture.used == 6 && memcmp(capture.bytes, "first\n", 6) == 0);
    capture.used = sizeof(capture.bytes) - 2;
    CHECK(!psp_log_capture_append(&capture, "line\n", 5));
    CHECK(capture.used == sizeof(capture.bytes) - 2 && capture.dropped == 1);
    CHECK(psp_log_capture_append(&capture, "ok", 2));
    CHECK(capture.used == sizeof(capture.bytes));
    CHECK(!psp_log_capture_append(&capture, "x", 1));
    CHECK(capture.dropped == 2);
    capture.dropped = SIZE_MAX;
    CHECK(!psp_log_capture_append(&capture, "x", 1));
    CHECK(capture.dropped == SIZE_MAX);
    capture.used = capture.dropped = 0;
    CHECK(psp_log_capture_append(&capture, "next", 4));
    CHECK(memcmp(capture.bytes, "next", 4) == 0);
    return true;
}

static void record_warning(
    void *context, const char *path, size_t line_number, const char *reason)
{
    (void) context;
    (void) path;
    warning_count++;
    snprintf(last_warning, sizeof(last_warning), "%zu:%s", line_number,
             reason == NULL ? "(null)" : reason);
}

static bool parse_rejects(const char *text)
{
    PspInputScript script;
    warning_count = 0;
    bool parsed = psp_input_script_parse(
        &script, text, "inline", record_warning, NULL);
    return !parsed && warning_count > 0 && !psp_input_script_armed(&script);
}

static bool test_modal_exhaustion(void)
{
    PspInputScript script;
    PspUiInput input = {0};
    CHECK(psp_input_script_parse(&script, "end\n", "modal", NULL, NULL));
    CHECK(!psp_input_script_exit_pending(&script));
    CHECK(!psp_input_script_advance(&script, &input, 0, true));
    CHECK(psp_input_script_exit_pending(&script));
    CHECK(psp_input_script_cancel_exhausted_modal(&script, &input));
    CHECK(script.stalled && input.pressed == PSP_UI_BUTTON_MENU
        && input.held == PSP_UI_BUTTON_MENU);
    /* A person taking control is not an automation failure or forced exit. */
    CHECK(psp_input_script_parse(&script, "wait 10\n", "modal", NULL, NULL));
    psp_input_script_interrupt(&script);
    CHECK(!psp_input_script_exit_pending(&script));
    CHECK(!psp_input_script_cancel_exhausted_modal(&script, &input));
    return true;
}

static bool test_scheduled_press_includes_polling_delay(void)
{
    PspInputScript script;
    CHECK(psp_input_script_parse(&script,
        "no-focus-hashes\ntap-after-live 50 select\nend\n", "inline", record_warning, NULL));
    CHECK(script.step_count == 2 && script.no_focus_hashes);
    CHECK(parse_rejects("wait 1\nno-focus-hashes\nend\n")
        && parse_rejects("no-focus-hashes\nno-focus-hashes\nend\n"));
    PspUiInput input = {0};
    script.now_us = UINT64_C(1000000);
    CHECK(psp_input_script_advance(&script, &input, 0, false)
        && input.pressed == 0 && script.pressed_us == 0
        && script.step_due_us == UINT64_C(1050000));
    script.now_us = UINT64_C(1049000);
    CHECK(psp_input_script_advance(&script, &input, 0, false)
        && input.pressed == 0 && script.step_remaining == 2u);
    /* The owner was busy for 250 ms past the scheduled press. The event
       must retain that wait rather than starting its clock at sampling. */
    script.now_us = UINT64_C(1300000);
    CHECK(psp_input_script_advance(&script, &input, 0, false)
        && input.pressed == PSP_UI_BUTTON_MENU
        && script.pressed_us == UINT64_C(1050000));
    CHECK(psp_input_script_advance(&script, &input, PSP_UI_BUTTON_MENU, false)
        && input.held == 0 && script.pressed_us == 0);
    CHECK(!psp_input_script_advance(&script, &input, 0, true)
        && script.reached_end);
    CHECK(psp_input_script_parse(&script,
        "wait-live 1\ntap-after-live 1 select\nend\n",
        "inline", record_warning, NULL));
    CHECK(!script.no_focus_hashes);
    script.now_us = UINT64_C(2000000);
    CHECK(psp_input_script_advance(&script, &input, 0, false));
    /* The owner may now spend 80 ms in request setup. The press was due
       after 1 ms, not 1 ms after setup finally polls the next step. */
    script.now_us = UINT64_C(2080000);
    CHECK(psp_input_script_advance(&script, &input, 0, false)
        && input.pressed == PSP_UI_BUTTON_MENU
        && script.pressed_us == UINT64_C(2001000));
    CHECK(parse_rejects("tap-after 50 select\n")
        && parse_rejects("tap-after-live 0 select\n")
        && parse_rejects("tap-after-live 65536 select\n"));
    return true;
}

static bool test_eof_waits_for_owner_boundary(void)
{
    PspInputScript script;
    PspUiInput input = {0};
    CHECK(!psp_input_script_eof_pending(NULL));
    CHECK(psp_input_script_parse(&script, "wait-live 1\n", "eof", NULL, NULL));
    CHECK(!psp_input_script_eof_pending(&script));
    CHECK(psp_input_script_advance(&script, &input, 0, false));
    CHECK(psp_input_script_eof_pending(&script) && !script.finished && !script.reached_end);
    /* The busy frontend leaves this state alone while queued owner actions
       are dispatched. EOF needs no fully-idle page once the owner returns. */
    CHECK(!psp_input_script_advance(&script, &input, 0, false));
    CHECK(script.reached_end && !psp_input_script_eof_pending(&script));
    return true;
}

static bool test_parser(void)
{
    PspInputScript script;
    CHECK(psp_input_script_parse(
        &script, "# comment\n\n  wait 3\ntap select\n", "inline",
        record_warning, NULL));
    CHECK(script.step_count == 2);
    CHECK(script.steps[0].kind == PSP_INPUT_SCRIPT_STEP_WAIT
          && script.steps[0].ticks == 3);
    CHECK(script.steps[1].kind == PSP_INPUT_SCRIPT_STEP_PRESS
          && script.steps[1].ticks == 2
          && script.steps[1].buttons == PSP_UI_BUTTON_MENU);
    CHECK(psp_input_script_armed(&script));

    CHECK(psp_input_script_parse(
        &script, "tap cross+square\n", "inline", record_warning, NULL));
    CHECK(script.steps[0].buttons
          == (PSP_UI_BUTTON_CONFIRM | PSP_UI_BUTTON_RELOAD));

    /* A typo must fail the run, not quietly drop a press. */
    CHECK(parse_rejects("tap nosuchbutton\n"));
    CHECK(parse_rejects("wait\n"));
    CHECK(parse_rejects("wait 0\n"));
    CHECK(parse_rejects("wait 3 extra\n"));
    CHECK(parse_rejects("hold 2\n"));
    CHECK(parse_rejects("press cross\n"));
    CHECK(parse_rejects("stick 3\n"));
    CHECK(parse_rejects("stick 3 diagonal\n"));
    CHECK(parse_rejects("end now\n"));
    CHECK(parse_rejects("end-live\n"));
    CHECK(parse_rejects("jump 3\n"));
    CHECK(parse_rejects("# only comments\n"));
    CHECK(parse_rejects(""));
    return true;
}

static bool write_capacity_fixture(const char *path, size_t bytes)
{
    static const char prefix[] = "wait 1\n";
    if (bytes < sizeof(prefix) - 1u) return false;
    FILE *file = fopen(path, "wb");
    if (file == NULL) return false;
    bool ok = fwrite(prefix, 1u, sizeof(prefix) - 1u, file)
        == sizeof(prefix) - 1u;
    for (size_t at = sizeof(prefix) - 1u; ok && at < bytes; at++) {
        unsigned char value = ((at - (sizeof(prefix) - 1u)) & 1u) == 0
            ? '#' : '\n';
        ok = fputc(value, file) != EOF;
    }
    return fclose(file) == 0 && ok;
}

static bool test_file_capacity_boundary(void)
{
    static const char path[] = "tilefinch-input-script-capacity.tmp";
    PspInputScript script;
    CHECK(write_capacity_fixture(path, 8190u));
    warning_count = 0;
    CHECK(psp_input_script_load(
              &script, path, record_warning, NULL)
          && script.step_count == 1u && warning_count == 0u);
    CHECK(write_capacity_fixture(path, 8191u));
    warning_count = 0;
    CHECK(psp_input_script_load(
              &script, path, record_warning, NULL)
          && script.step_count == 1u && warning_count == 0u);
    CHECK(write_capacity_fixture(path, 8192u));
    warning_count = 0;
    CHECK(!psp_input_script_load(
              &script, path, record_warning, NULL)
          && warning_count == 1u
          && strcmp(last_warning, "0:too large") == 0);
    CHECK(remove(path) == 0);
    return true;
}

static bool test_stepper(void)
{
    PspInputScript script;
    CHECK(psp_input_script_parse(
        &script, "press 2 down\nwait 1\nend\n", "inline",
        record_warning, NULL));
    PspUiInput input;
    uint32_t previous = 0;
    /* press 2 down: held, released, held, released. */
    const bool expected_held[4] = { true, false, true, false };
    for (size_t at = 0; at < 4u; at++) {
        CHECK(psp_input_script_advance(&script, &input, previous, true));
        CHECK((input.held == PSP_UI_BUTTON_DOWN) == expected_held[at]);
        /* Exactly one press edge per pair. */
        CHECK((input.pressed == PSP_UI_BUTTON_DOWN) == expected_held[at]);
        CHECK(input.analog_x == 128 && input.analog_y == 128);
        CHECK(input.elapsed_ms == 0);
        previous = input.held;
    }
    CHECK(psp_input_script_advance(&script, &input, previous, true));
    CHECK(input.held == 0);
    /* `end` stops the script and hands the exit back to the caller. */
    CHECK(!psp_input_script_advance(&script, &input, 0, true));
    CHECK(script.reached_end && script.finished && !script.stalled);
    CHECK(script.ticks == 5);

    /* `until` idles up to its bound, and ends on the frame after the host
       reports its condition met. */
    CHECK(psp_input_script_parse(
        &script, "until 100\nend\n", "inline", record_warning, NULL));
    CHECK(script.steps[0].kind == PSP_INPUT_SCRIPT_STEP_UNTIL
          && script.steps[0].ticks == 100u);
    CHECK(psp_input_script_awaiting_condition(&script));
    CHECK(psp_input_script_advance(&script, &input, 0, true));
    CHECK(psp_input_script_advance(&script, &input, 0, true));
    psp_input_script_satisfy_condition(&script);
    CHECK(psp_input_script_advance(&script, &input, 0, true)
          && input.held == 0);
    CHECK(!psp_input_script_awaiting_condition(&script));
    CHECK(!psp_input_script_advance(&script, &input, 0, true));
    CHECK(script.reached_end && script.ticks == 3u);
    CHECK(psp_input_script_parse(
        &script, "until 3\nend\n", "inline", record_warning, NULL));
    for (int at = 0; at < 3; at++)
        CHECK(psp_input_script_advance(&script, &input, 0, true));
    CHECK(!psp_input_script_advance(&script, &input, 0, true)
          && script.reached_end);
    /* A condition reported outside an `until` step is ignored. */
    CHECK(psp_input_script_parse(
        &script, "wait 2\nuntil 5\nend\n", "inline", record_warning, NULL));
    psp_input_script_satisfy_condition(&script);
    CHECK(!script.condition_met);

    /* focus-page-media: one idle frame carrying its page action, which the
       host reads on exactly that frame; -page waits for a painted page. */
    CHECK(psp_input_script_parse(
        &script, "wait 1\nfocus-page-media-page\ntap cross\nend\n", "inline",
        record_warning, NULL));
    CHECK(script.steps[1].kind == PSP_INPUT_SCRIPT_STEP_PAGE_ACTION
          && script.steps[1].ticks == 1u
          && script.steps[1].advance_when_painted);
    CHECK(psp_input_script_advance(&script, &input, 0, true)
          && psp_input_script_page_action(&script)
                 == PSP_INPUT_SCRIPT_PAGE_ACTION_NONE);
    CHECK(psp_input_script_advance(&script, &input, 0, true)
          && input.held == 0
          && psp_input_script_page_action(&script)
                 == PSP_INPUT_SCRIPT_PAGE_ACTION_FOCUS_MEDIA
          && psp_input_script_mark(&script) == NULL);
    CHECK(psp_input_script_advance(&script, &input, 0, true)
          && input.pressed == PSP_UI_BUTTON_CONFIRM
          && psp_input_script_page_action(&script)
                 == PSP_INPUT_SCRIPT_PAGE_ACTION_NONE);
    CHECK(!psp_input_script_parse(
        &script, "focus-page-media now\n", "inline", record_warning, NULL));

    /* answer-question: idle while neither question nor playback shows,
       then one tap when the question is pending. */
    CHECK(psp_input_script_parse(
        &script, "answer-question-live 10 cross\nwait 1\nend\n", "inline",
        record_warning, NULL));
    CHECK(script.steps[0].kind == PSP_INPUT_SCRIPT_STEP_ANSWER_QUESTION
          && script.steps[0].ticks == 10u
          && script.steps[0].advance_while_busy);
    CHECK(psp_input_script_advance(&script, &input, 0, false)
          && input.held == 0
          && psp_input_script_question_outcome(&script)
                 == PSP_INPUT_SCRIPT_QUESTION_NONE);
    psp_input_script_set_media_question(&script, true, false);
    CHECK(psp_input_script_advance(&script, &input, 0, false)
          && input.pressed == PSP_UI_BUTTON_CONFIRM
          && psp_input_script_question_outcome(&script)
                 == PSP_INPUT_SCRIPT_QUESTION_ANSWERED);
    CHECK(psp_input_script_advance(&script, &input, input.held, false)
          && input.held == 0
          && psp_input_script_question_outcome(&script)
                 == PSP_INPUT_SCRIPT_QUESTION_NONE);
    CHECK(script.step_remaining == 0u);
    /* The question is still on screen for a frame after the press: the
       step is over, so it is never pressed twice. */
    CHECK(psp_input_script_advance(&script, &input, 0, true)
          && input.held == 0 && script.step == 1u);

    /* Already playing (the HTTPS upgrade succeeded): no press. */
    CHECK(psp_input_script_parse(
        &script, "answer-question-live 10 cross\ntap circle\nend\n",
        "inline", record_warning, NULL));
    psp_input_script_set_media_question(&script, false, true);
    CHECK(psp_input_script_advance(&script, &input, 0, false)
          && input.held == 0
          && psp_input_script_question_outcome(&script)
                 == PSP_INPUT_SCRIPT_QUESTION_NOT_ASKED);
    CHECK(psp_input_script_advance(&script, &input, 0, true)
          && input.pressed == PSP_UI_BUTTON_CANCEL);

    /* Neither within the bound: the last frame ends it unpressed. */
    CHECK(psp_input_script_parse(
        &script, "answer-question 3 cross\nend\n", "inline",
        record_warning, NULL));
    CHECK(psp_input_script_advance(&script, &input, 0, true)
          && input.held == 0);
    CHECK(psp_input_script_advance(&script, &input, 0, true)
          && input.held == 0);
    CHECK(psp_input_script_advance(&script, &input, 0, true)
          && input.held == 0
          && psp_input_script_question_outcome(&script)
                 == PSP_INPUT_SCRIPT_QUESTION_TIMED_OUT);
    CHECK(!psp_input_script_advance(&script, &input, 0, true)
          && script.reached_end);
    CHECK(!psp_input_script_parse(
        &script, "answer-question cross\n", "inline", record_warning, NULL));
    CHECK(!psp_input_script_parse(
        &script, "answer-question 1 cross\n", "inline", record_warning, NULL));

    CHECK(psp_input_script_parse(
        &script, "wait 10\nend\n", "inline", record_warning, NULL));
    psp_input_script_interrupt(&script);
    CHECK(script.finished && !script.reached_end && !script.stalled);
    CHECK(!psp_input_script_advance(&script, &input, 0, true));

    CHECK(psp_input_script_parse(
        &script, "stick 1 right cross\nwait 1\nstick 1 down-left cross\nend\n",
        "inline", record_warning, NULL));
    CHECK(psp_input_script_advance(&script, &input, 0, true)
          && input.analog_x == 255 && input.analog_y == 128
          && input.pressed == PSP_UI_BUTTON_CONFIRM);
    CHECK(psp_input_script_advance(&script, &input, input.held, true)
          && input.held == 0);
    CHECK(psp_input_script_advance(&script, &input, 0, true)
          && input.analog_x == 0 && input.analog_y == 255
          && input.pressed == PSP_UI_BUTTON_CONFIRM);

    /* Busy supervisor polls must not release a drag chord between samples.
       They neither consume the next stick sample nor repeat its press edge. */
    CHECK(psp_input_script_parse(
        &script, "hold 1 cross\nstick 2 right cross\nwait 1\nend\n",
        "inline", record_warning, NULL));
    CHECK(psp_input_script_advance(&script, &input, 0, true)
          && input.pressed == PSP_UI_BUTTON_CONFIRM);
    for (unsigned sample = 0; sample < 2; sample++) {
        CHECK(psp_input_script_advance(&script, &input, input.held, false)
              && input.held == PSP_UI_BUTTON_CONFIRM && input.pressed == 0
              && input.analog_x == 128 && script.ticks == sample + 1);
        CHECK(psp_input_script_advance(&script, &input, input.held, true)
              && input.held == PSP_UI_BUTTON_CONFIRM && input.pressed == 0
              && input.analog_x == 255 && script.ticks == sample + 2);
    }
    CHECK(psp_input_script_advance(&script, &input, input.held, true)
          && input.held == 0 && input.pressed == 0);

    CHECK(psp_input_script_parse(
        &script, "stick 2 right\nstick 1 up\nend\n", "inline",
        record_warning, NULL));
    CHECK(psp_input_script_advance(&script, &input, 0, true)
          && input.analog_x == 255 && input.analog_y == 128
          && input.pressed == 0 && input.held == 0);
    CHECK(psp_input_script_advance(&script, &input, 0, true)
          && input.analog_x == 255 && input.analog_y == 128);
    CHECK(psp_input_script_advance(&script, &input, 0, true)
          && input.analog_x == 128 && input.analog_y == 0);
    CHECK(!psp_input_script_advance(&script, &input, 0, true));

    /* A not-ready frame emits neutral input and spends no step. */
    CHECK(psp_input_script_parse(
        &script, "tap cross\nend\n", "inline", record_warning, NULL));
    for (size_t at = 0; at < 50u; at++) {
        CHECK(psp_input_script_advance(&script, &input, 0, false));
        CHECK(input.held == 0 && input.pressed == 0);
    }
    CHECK(script.ticks == 0 && script.step == 0);
    CHECK(psp_input_script_advance(&script, &input, 0, true));
    CHECK(input.pressed == PSP_UI_BUTTON_CONFIRM);

    /* A painted-page input does not wait for background resources, but can
       never enter from a VM/supervisor checkpoint or an unpainted page. */
    CHECK(psp_input_script_parse(
        &script, "tap-page down\nmark-page moved\nend\n",
        "inline", record_warning, NULL));
    CHECK(script.steps[0].advance_when_painted);
    CHECK(!script.steps[0].advance_while_busy);
    CHECK(psp_input_script_advance_with_page(&script, &input, 0, false, false));
    CHECK(input.pressed == 0 && script.ticks == 0);
    CHECK(psp_input_script_advance_with_page(&script, &input, 0, false, true));
    CHECK(input.pressed == PSP_UI_BUTTON_DOWN && script.ticks == 1);
    CHECK(psp_input_script_advance(&script, &input, input.held, false));
    CHECK(input.pressed == 0 && script.ticks == 2);
    CHECK(psp_input_script_advance(&script, &input, 0, false));
    CHECK(psp_input_script_mark(&script) == NULL && script.ticks == 2);
    CHECK(psp_input_script_advance_with_page(&script, &input, 0, false, true));
    CHECK(strcmp(psp_input_script_mark(&script), "moved") == 0);
    CHECK(!psp_input_script_parse(
        &script, "end-page\n", "inline", record_warning, NULL));

    /* A -text step belongs to the on-screen keyboard: ordinary ready main
       frames hold it, so a keystroke cannot reach the page as an activation
       while a slow page is still opening the keyboard. */
    CHECK(psp_input_script_parse(
        &script, "wait-text 1\nstick-text 1 up-right cross\nend\n",
        "inline", record_warning, NULL));
    CHECK(script.steps[0].advance_in_text_entry
          && script.steps[1].advance_in_text_entry);
    for (size_t at = 0; at < 5u; at++) {
        CHECK(psp_input_script_advance_with_page(
            &script, &input, 0, true, true));
        CHECK(input.pressed == 0 && script.ticks == 0);
    }
    script.text_entry_open = true;
    CHECK(psp_input_script_advance(&script, &input, 0, true));
    CHECK(input.pressed == 0 && script.ticks == 1);
    CHECK(psp_input_script_advance(&script, &input, 0, true));
    CHECK(input.pressed == PSP_UI_BUTTON_CONFIRM
          && input.analog_x == 255 && input.analog_y == 0);
    script.text_entry_open = false;

    /* When that held edge synchronously starts work, only its neutral release
       may drain before the explicitly-live sequence. */
    CHECK(psp_input_script_parse(
        &script, "tap cross\nwait-live 1\ntap-live circle\nend\n",
        "inline", record_warning, NULL));
    previous = 0;
    CHECK(psp_input_script_advance(&script, &input, previous, true));
    CHECK(input.pressed == PSP_UI_BUTTON_CONFIRM);
    previous = input.held;
    CHECK(psp_input_script_advance(&script, &input, previous, false));
    CHECK(input.held == 0 && input.pressed == 0);
    previous = input.held;
    CHECK(psp_input_script_advance(&script, &input, previous, false));
    CHECK(input.held == 0 && input.pressed == 0);
    CHECK(psp_input_script_advance(&script, &input, previous, false));
    CHECK(input.pressed == PSP_UI_BUTTON_CANCEL);
    CHECK(script.busy_ticks == 3u && script.busy_press_edges == 1u);

    /* Live-suffixed commands are the explicit temporal exception: they spend
       frames and produce edges while the browser is busy, then an ordinary
       step waits at the next boundary. */
    CHECK(psp_input_script_parse(
        &script,
        "wait-live 2\ntap-live circle\nmark-live acknowledged\n"
        "tap cross\nend\n",
        "inline", record_warning, NULL));
    previous = 0;
    CHECK(psp_input_script_advance(&script, &input, previous, false));
    CHECK(input.held == 0 && script.ticks == 1u);
    CHECK(psp_input_script_advance(&script, &input, previous, false));
    CHECK(input.held == 0 && script.ticks == 2u);
    CHECK(psp_input_script_advance(&script, &input, previous, false));
    CHECK(input.pressed == PSP_UI_BUTTON_CANCEL);
    previous = input.held;
    CHECK(psp_input_script_advance(&script, &input, previous, false));
    previous = input.held;
    CHECK(psp_input_script_advance(&script, &input, previous, false));
    CHECK(psp_input_script_mark(&script) != NULL
          && strcmp(psp_input_script_mark(&script), "acknowledged") == 0);
    CHECK(script.busy_ticks == 5u && script.busy_press_edges == 1u);
    unsigned spent = script.ticks;
    CHECK(psp_input_script_advance(&script, &input, previous, false));
    CHECK(script.ticks == spent && input.pressed == 0);
    CHECK(psp_input_script_advance(&script, &input, previous, true));
    CHECK(input.pressed == PSP_UI_BUTTON_CONFIRM);

    /* Each adjacent tap owns a release frame, so identical taps cannot
       collapse into one edge at their shared boundary. */
    CHECK(psp_input_script_parse(
        &script, "tap cross\ntap cross\nend\n", "inline",
        record_warning, NULL));
    previous = 0;
    unsigned edges = 0;
    for (size_t at = 0; at < 4u; at++) {
        CHECK(psp_input_script_advance(&script, &input, previous, true));
        if (input.pressed == PSP_UI_BUTTON_CONFIRM) edges++;
        previous = input.held;
    }
    CHECK(edges == 2u);

    /* A browser that never becomes ready must end the run, not hang it. */
    CHECK(psp_input_script_parse(
        &script, "tap cross\nend\n", "inline", record_warning, NULL));
    script.stall_limit = 4;
    for (size_t at = 0; at < 3u; at++)
        CHECK(psp_input_script_advance(&script, &input, 0, false));
    CHECK(!psp_input_script_advance(&script, &input, 0, false));
    CHECK(script.stalled && !script.reached_end);

    /* With a host clock the limit is busy time, counted in nominal 16 ms
       frames: a supervisor polling every 8 ms must not halve it. */
    CHECK(psp_input_script_parse(
        &script, "tap cross\nend\n", "inline", record_warning, NULL));
    script.stall_limit = 4;
    script.now_us = 1000000u;
    for (size_t at = 0; at < 8u; at++) {
        CHECK(psp_input_script_advance(&script, &input, 0, false));
        script.now_us += 8000u;
    }
    CHECK(!script.stalled);
    CHECK(!psp_input_script_advance(&script, &input, 0, false));
    CHECK(script.stalled && !script.reached_end);

    /* Marks fire once, on the first frame of their step. */
    CHECK(psp_input_script_parse(
        &script, "mark here\nwait 2\n", "inline", record_warning, NULL));
    CHECK(psp_input_script_advance(&script, &input, 0, true));
    CHECK(psp_input_script_mark(&script) != NULL
          && strcmp(psp_input_script_mark(&script), "here") == 0);
    CHECK(psp_input_script_advance(&script, &input, 0, true));
    CHECK(psp_input_script_mark(&script) == NULL);
    return true;
}

static bool test_names(void)
{
    CHECK(strcmp(psp_input_script_action_name(PSP_UI_ACTION_EXIT),
                 "exit") == 0);
    CHECK(strcmp(psp_input_script_action_name(
                     PSP_UI_ACTION_EDIT_DEVELOPER_URL),
                 "edit-developer-url") == 0);
    CHECK(strcmp(psp_input_script_action_name(
                     PSP_UI_ACTION_TOGGLE_BASIC),
                 "toggle-basic") == 0);
    CHECK(strcmp(psp_ui_action_name(PSP_UI_ACTION_NONE), "none") == 0
          && strcmp(psp_ui_action_name((PspUiAction) -1), "unknown") == 0
          && strcmp(psp_input_script_action_name((PspUiAction) -1),
                    "unknown") == 0);
    CHECK(strcmp(psp_input_script_setting_name(
                     PSP_UI_SETTING_PAGE_FONT_PERCENT),
                 "page-font-percent") == 0);
    CHECK(strcmp(psp_input_script_setting_name(
                     PSP_UI_SETTING_NETWORK_PROFILE),
                 "network-profile") == 0);
    CHECK(strcmp(psp_input_script_screen_name(PSP_UI_SCREEN_OPTION_ITEMS),
                 "option-items") == 0);
    CHECK(strcmp(psp_input_script_screen_name(PSP_UI_SCREEN_YOUTUBE_LOGIN),
                 "youtube-login") == 0);
    CHECK(strcmp(psp_input_script_setting_name(PSP_UI_SETTING_YOUTUBE_LOGIN),
                 "youtube-login") == 0);
    /* Every setting has its own name, in enum order: the registry that
       generates the enum also generates the names, so none falls through
       to "unknown" (YouTube sign-in diagnostics once did). */
    static const PspUiSettingId settings[] = {
#define PSP_UI_SETTING(id, script_name) PSP_UI_SETTING_##id,
#include "tilefinch/psp_ui_settings.def"
#undef PSP_UI_SETTING
    };
    for (size_t i = 0; i < sizeof(settings) / sizeof(settings[0]); i++) {
        const char *name = psp_input_script_setting_name(settings[i]);
        CHECK((size_t) settings[i] == i && strcmp(name, "unknown") != 0);
        for (size_t j = 0; j < i; j++)
            CHECK(strcmp(name, psp_input_script_setting_name(settings[j])) != 0);
    }
    CHECK(strcmp(psp_input_script_setting_name(
                     PSP_UI_SETTING_YOUTUBE_SIGNIN_DIAGNOSTICS),
                 "youtube-signin-diagnostics") == 0
          && strcmp(psp_input_script_setting_name((PspUiSettingId) -1),
                    "unknown") == 0);
    CHECK(strcmp(psp_input_script_button_name(PSP_UI_BUTTON_MENU),
                 "select") == 0);
    return true;
}

static bool ends_with(const char *text, const char *suffix)
{
    size_t length = strlen(text), suffix_length = strlen(suffix);
    return length >= suffix_length
        && strcmp(text + length - suffix_length, suffix) == 0;
}

/* Every checked-in scenario must load without a warning, not only the few
   with dedicated tests: a renamed step or an over-long script otherwise
   surfaces only when someone next runs it on a device. Goldens and traces
   are outputs, not scenarios. */
static bool test_every_scenario_loads(const char *directory)
{
    DIR *listing = opendir(directory);
    CHECK(listing != NULL);
    size_t loaded = 0;
    bool ok = true;
    struct dirent *entry;
    while ((entry = readdir(listing)) != NULL) {
        const char *name = entry->d_name;
        if (!ends_with(name, ".txt") || ends_with(name, ".device-golden.txt")
            || ends_with(name, ".host-trace.txt")) continue;
        char path[512];
        snprintf(path, sizeof(path), "%s/%s", directory, name);
        static PspInputScript script;
        warning_count = 0;
        if (!psp_input_script_load(&script, path, record_warning, NULL)
            || warning_count != 0 || script.step_count == 0) {
            fprintf(stderr, "FAIL scenario %s: warnings=%zu last=%s\n",
                    name, warning_count, last_warning);
            ok = false;
        }
        loaded++;
    }
    (void) closedir(listing);
    CHECK(ok && loaded >= 30u);
    return true;
}

static bool test_live_media_scenario(const char *directory)
{
    char path[512];
    snprintf(path, sizeof(path), "%s/youtube-autoplay-seek-live.txt",
             directory);
    PspInputScript script;
    warning_count = 0;
    CHECK(psp_input_script_load(
        &script, path, record_warning, NULL));
    CHECK(script.step_count == 18u);
    CHECK(script.steps[0].kind == PSP_INPUT_SCRIPT_STEP_WAIT
          && script.steps[0].advance_while_busy);
    CHECK(script.steps[1].buttons == PSP_UI_BUTTON_CONFIRM
          && script.steps[4].buttons == PSP_UI_BUTTON_RIGHT
          && script.steps[6].buttons == PSP_UI_BUTTON_RIGHT
          && script.steps[8].buttons == PSP_UI_BUTTON_RIGHT);
    CHECK(strcmp(script.steps[3].mark, "autoplay") == 0
          && strcmp(script.steps[9].mark, "coalesced-seek") == 0
          && strcmp(script.steps[11].mark, "pre-commit") == 0
          && strcmp(script.steps[14].mark, "committed-seek") == 0);
    return true;
}

static bool test_treadline_long_soak_scenario(const char *directory)
{
    char path[512];
    snprintf(path, sizeof(path), "%s/treadline-long-soak.txt", directory);
    PspInputScript script;
    warning_count = 0;
    CHECK(psp_input_script_load(
        &script, path, record_warning, NULL));
    CHECK(script.step_count == 14u && warning_count == 0u);
    /* Real-play entry: wait for the runtime with Deploy focused, then a
       trusted Cross on Deploy claims Page controls (no browser chrome). */
    CHECK(script.steps[0].kind == PSP_INPUT_SCRIPT_STEP_UNTIL
          && script.steps[0].ticks == 900u);
    CHECK(script.steps[1].kind == PSP_INPUT_SCRIPT_STEP_PRESS
          && script.steps[1].advance_while_busy
          && script.steps[1].buttons == PSP_UI_BUTTON_CONFIRM);
    /* Then the same probe waits for play: Onslaught and Daily forge their
       arena first, for as long as the seed takes. */
    CHECK(script.steps[2].kind == PSP_INPUT_SCRIPT_STEP_MARK
          && strcmp(script.steps[2].mark, "deployed") == 0
          && script.steps[3].kind == PSP_INPUT_SCRIPT_STEP_UNTIL
          && script.steps[3].ticks == 900u);
    /* The phase-clock profile and its report precede the window, which
       opens after the Page-controls toast has cleared. */
    CHECK(script.steps[4].kind == PSP_INPUT_SCRIPT_STEP_WAIT
          && script.steps[4].ticks == 60u);
    CHECK(script.steps[5].kind == PSP_INPUT_SCRIPT_STEP_MARK
          && strcmp(script.steps[5].mark, "profile-start") == 0
          && script.steps[6].ticks == 240u
          && script.steps[7].kind == PSP_INPUT_SCRIPT_STEP_MARK
          && strcmp(script.steps[7].mark, "profile-report") == 0
          && script.steps[8].ticks == 60u);
    /* Page marks reset the measurement between frames, never inside one. */
    CHECK(script.steps[9].kind == PSP_INPUT_SCRIPT_STEP_MARK
          && script.steps[9].advance_when_painted
          && strcmp(script.steps[9].mark, "webgl-measure-start") == 0);
    CHECK(script.steps[10].kind == PSP_INPUT_SCRIPT_STEP_WAIT
          && script.steps[10].advance_while_busy
          && script.steps[10].ticks == 1350u);
    CHECK(script.steps[11].kind == PSP_INPUT_SCRIPT_STEP_MARK
          && script.steps[11].advance_when_painted
          && strcmp(script.steps[11].mark, "webgl-measure-end") == 0);
    CHECK(script.steps[12].ticks == 10u
          && script.steps[13].kind == PSP_INPUT_SCRIPT_STEP_END);
    return true;
}

/* The offline library page (offline_library_build_page) lists an
   "Installed homebrew" link above the saved items, so from the unfocused
   page the first Down lands on that link and the second on the item's
   Play. One Down opened the homebrew page instead and the device journey
   lost every media mark (and its later presses hit Delete). */
static bool test_offline_youtube_live_scenario(const char *directory)
{
    char path[512];
    snprintf(path, sizeof(path), "%s/offline-youtube-live.txt", directory);
    static PspInputScript script;
    warning_count = 0;
    CHECK(psp_input_script_load(
        &script, path, record_warning, NULL));
    CHECK(warning_count == 0u);
    size_t at = 0;
    while (at < script.step_count
           && !(script.steps[at].kind == PSP_INPUT_SCRIPT_STEP_MARK
                && strcmp(script.steps[at].mark, "library") == 0)) at++;
    CHECK(at < script.step_count);
    size_t downs = 0;
    for (at++; at < script.step_count
               && script.steps[at].buttons != PSP_UI_BUTTON_CONFIRM; at++) {
        if (script.steps[at].kind == PSP_INPUT_SCRIPT_STEP_MARK) break;
        if (script.steps[at].buttons == 0u) continue;
        CHECK(script.steps[at].buttons == PSP_UI_BUTTON_DOWN);
        downs++;
    }
    CHECK(at < script.step_count
          && script.steps[at].buttons == PSP_UI_BUTTON_CONFIRM);
    CHECK(downs == 2u);
    for (at++; at < script.step_count
               && script.steps[at].kind != PSP_INPUT_SCRIPT_STEP_MARK; at++) {}
    CHECK(at < script.step_count
          && strcmp(script.steps[at].mark, "opened") == 0);
    return true;
}

static bool test_treadline_offline_controls_scenario(const char *directory)
{
    char path[512];
    snprintf(path, sizeof(path), "%s/treadline-offline-controls.txt",
             directory);
    PspInputScript script;
    warning_count = 0;
    CHECK(psp_input_script_load(
        &script, path, record_warning, NULL));
    CHECK(script.step_count == 36u && warning_count == 0u);
    CHECK(script.steps[1].buttons == PSP_UI_BUTTON_MENU
          && script.steps[2].kind == PSP_INPUT_SCRIPT_STEP_PRESS
          && script.steps[2].ticks == 6u
          && script.steps[2].buttons == PSP_UI_BUTTON_DOWN
          && script.steps[3].buttons == PSP_UI_BUTTON_CONFIRM
          && script.steps[5].buttons == PSP_UI_BUTTON_DOWN
          && script.steps[6].buttons == PSP_UI_BUTTON_CONFIRM);
    CHECK(script.steps[8].kind == PSP_INPUT_SCRIPT_STEP_MARK
          && strcmp(script.steps[8].mark, "offline-open") == 0);
    /* Quick Match (below the autofocused Continue), then Deploy. */
    CHECK(script.steps[9].buttons == PSP_UI_BUTTON_DOWN
          && script.steps[11].buttons == PSP_UI_BUTTON_CONFIRM
          && script.steps[13].buttons == PSP_UI_BUTTON_CONFIRM);
    CHECK(script.steps[17].kind == PSP_INPUT_SCRIPT_STEP_MARK
          && strcmp(script.steps[17].mark, "webgl-measure-start") == 0);
    CHECK(script.steps[19].kind == PSP_INPUT_SCRIPT_STEP_ANALOG
          && script.steps[19].analog_x == 255u
          && script.steps[19].analog_y == 128u);
    CHECK(script.steps[20].buttons
          == (PSP_UI_BUTTON_TOOLBAR | PSP_UI_BUTTON_PAGE_DOWN));
    CHECK(script.steps[22].buttons == PSP_UI_BUTTON_UP
          && script.steps[24].kind == PSP_INPUT_SCRIPT_STEP_ANALOG
          && script.steps[24].analog_x == 0u);
    CHECK(script.steps[25].buttons == PSP_UI_BUTTON_PAGE_UP
          && script.steps[26].buttons == PSP_UI_BUTTON_DOWN
          && script.steps[27].buttons
              == (PSP_UI_BUTTON_CONFIRM | PSP_UI_BUTTON_PAGE_DOWN));
    CHECK(script.steps[29].buttons
          == (PSP_UI_BUTTON_CANCEL | PSP_UI_BUTTON_PAGE_DOWN)
          && strcmp(script.steps[30].mark, "game-input-end") == 0);
    CHECK(script.steps[31].buttons
              == (PSP_UI_BUTTON_ADDRESS | PSP_UI_BUTTON_MENU)
          && script.steps[31].ticks == 45u
          && strcmp(script.steps[33].mark, "controls-exited") == 0
          && script.steps[35].kind == PSP_INPUT_SCRIPT_STEP_END);
    return true;
}

/* The loop-owned transitions the scenario depends on.  Mirroring all of them
   matters: after HOME, continuing to drive the stale PAGE surface used to let
   the host golden pass a sequence the device interpreted differently. */
static void apply_surface_transition(
    PspUiState *ui, PspUiTabsView *tabs, uint8_t *document_tabs,
    const PspUiIntent *intent)
{
    switch (intent->action) {
        case PSP_UI_ACTION_HOME:
            psp_ui_show_home(ui);
            break;
        case PSP_UI_ACTION_NEW_TAB:
            if (tabs->count < PSP_UI_TAB_LIMIT) {
                tabs->active_index = tabs->count++;
                tabs->can_create = tabs->count < PSP_UI_TAB_LIMIT;
                psp_ui_set_tabs(ui, tabs);
            }
            psp_ui_show_home(ui);
            break;
        case PSP_UI_ACTION_SWITCH_TAB:
            if (intent->tab_index < tabs->count) {
                tabs->active_index = (uint8_t) intent->tab_index;
                psp_ui_set_tabs(ui, tabs);
            }
            if ((*document_tabs & (uint8_t) (1u << tabs->active_index)) != 0)
                psp_ui_leave_native_surface(ui);
            else
                psp_ui_show_home(ui);
            break;
        case PSP_UI_ACTION_SHOW_SCREENSHOTS:
            if (ui->screen == PSP_UI_SCREEN_COLLECTIONS) {
                static const PspUiCollectionsView screenshot_view = {
                    .section = PSP_UI_COLLECTION_SCREENSHOTS,
                    .count = 1,
                    .empty_message = "empty"
                };
                psp_ui_set_collections(ui, &screenshot_view);
            } else {
                *document_tabs |= (uint8_t) (1u << tabs->active_index);
                psp_ui_leave_native_surface(ui);
            }
            break;
        case PSP_UI_ACTION_COLLECTION_ACTIVATE:
            if (ui->collections_section == PSP_UI_COLLECTION_SCREENSHOTS) {
                *document_tabs |= (uint8_t) (1u << tabs->active_index);
                psp_ui_leave_native_surface(ui);
            }
            break;
        case PSP_UI_ACTION_SHOW_BOOKMARKS:
            psp_ui_show_collections(ui, PSP_UI_COLLECTION_BOOKMARKS);
            break;
        case PSP_UI_ACTION_SHOW_HISTORY:
            psp_ui_show_collections(ui, PSP_UI_COLLECTION_HISTORY);
            break;
        case PSP_UI_ACTION_SHOW_OFFLINE:
            psp_ui_show_collections(ui, PSP_UI_COLLECTION_OFFLINE);
            break;
        case PSP_UI_ACTION_SHOW_DOWNLOADS:
            psp_ui_show_collections(ui, PSP_UI_COLLECTION_DOWNLOADS);
            break;
        default:
            break;
    }
}

static bool replay(const char *script_path, FILE *out)
{
    PspInputScript script;
    warning_count = 0;
    if (!psp_input_script_load(
            &script, script_path, record_warning, NULL)) {
        fprintf(stderr, "FAIL cannot load %s (%s)\n", script_path,
                warning_count == 0 ? "no warning" : last_warning);
        return false;
    }
    PspUiState ui;
    psp_ui_init(&ui);
    PspUiHomeView home = { .tile_count = 2, .continue_count = 0 };
    psp_ui_set_home(&ui, &home);
    /* The device runner leaves url= empty, so the same script starts on the
       ordinary native HOME rather than the retired engine-first test page. */
    psp_ui_show_home(&ui);
    PspUiTabsView tabs = { .count = 1, .active_index = 0, .can_create = true };
    uint8_t document_tabs = 0;
    psp_ui_set_tabs(&ui, &tabs);
    PspUiCollectionsView collections = {
        .section = PSP_UI_COLLECTION_BOOKMARKS,
        .count = 0,
        .empty_message = "empty"
    };
    psp_ui_set_collections(&ui, &collections);

    /* Leaf name only: the golden is checked in and must not carry the
       absolute path of whichever tree produced it. */
    const char *leaf = strrchr(script_path, '/');
    fprintf(out, "script %s steps=%u\n",
            leaf == NULL ? script_path : leaf + 1,
            (unsigned) script.step_count);
    PspUiInput input;
    uint32_t previous = 0;
    while (psp_input_script_advance(&script, &input, previous, true)) {
        previous = input.held;
        const char *mark = psp_input_script_mark(&script);
        if (mark != NULL)
            fprintf(out, "mark %s screen=%s\n", mark,
                    psp_input_script_screen_name(ui.screen));
        PspUiIntent intent = psp_ui_update(&ui, &input);
        apply_surface_transition(&ui, &tabs, &document_tabs, &intent);
        if (intent.action == PSP_UI_ACTION_NONE
            && intent.setting.id == PSP_UI_SETTING_NONE)
            continue;
        fprintf(out,
                "step=%u action=%s setting=%s screen=%s menu=%u option=%u "
                "group=%u tab=%u\n",
                (unsigned) script.step,
                psp_input_script_action_name(intent.action),
                psp_input_script_setting_name(intent.setting.id),
                psp_input_script_screen_name(ui.screen),
                (unsigned) ui.menu_selection, (unsigned) ui.options_selection,
                (unsigned) ui.options_group_selection,
                (unsigned) intent.tab_index);
    }
    fprintf(out, "outcome %s frames=%u steps=%u/%u\n",
            script.stalled ? "stalled"
                           : (script.reached_end ? "complete" : "interrupted"),
            (unsigned) script.ticks, (unsigned) script.step,
            (unsigned) script.step_count);
    return true;
}

static bool compare(const char *produced_path, const char *golden_path)
{
    FILE *produced = fopen(produced_path, "rb");
    FILE *golden = fopen(golden_path, "rb");
    if (produced == NULL || golden == NULL) {
        fprintf(stderr, "FAIL cannot open trace or golden\n");
        if (produced != NULL) (void) fclose(produced);
        if (golden != NULL) (void) fclose(golden);
        return false;
    }
    char left[512];
    char right[512];
    size_t line = 0;
    bool same = true;
    while (same) {
        char *a = fgets(left, sizeof(left), produced);
        char *b = fgets(right, sizeof(right), golden);
        line++;
        if (a == NULL && b == NULL) break;
        if (a == NULL || b == NULL || strcmp(left, right) != 0) {
            fprintf(stderr,
                    "FAIL trace differs at line %zu\n  got:  %s"
                    "  want: %s",
                    line, a == NULL ? "(eof)\n" : left,
                    b == NULL ? "(eof)\n" : right);
            same = false;
        }
    }
    (void) fclose(produced);
    (void) fclose(golden);
    return same;
}

int main(int argc, char **argv)
{
    const char *directory = TILEFINCH_INPUT_SCRIPT_DIR;
    bool update = argc > 1 && strcmp(argv[1], "--update") == 0;
    char script_path[512];
    char golden_path[512];
    char trace_path[512];
    snprintf(script_path, sizeof(script_path), "%s/menu-tour.txt", directory);
    snprintf(golden_path, sizeof(golden_path),
             "%s/menu-tour.host-trace.txt", directory);
    snprintf(trace_path, sizeof(trace_path), "menu-tour.host-trace.produced");

    if (!test_timing_log_capture() || !test_parser()
        || !test_scheduled_press_includes_polling_delay() || !test_file_capacity_boundary()
        || !test_eof_waits_for_owner_boundary()
        || !test_stepper() || !test_names() || !test_modal_exhaustion()
        || !test_every_scenario_loads(directory)
        || !test_live_media_scenario(directory)
        || !test_treadline_long_soak_scenario(directory)
        || !test_treadline_offline_controls_scenario(directory)
        || !test_offline_youtube_live_scenario(directory)) return 1;

    if (update) {
        FILE *out = fopen(golden_path, "wb");
        if (out == NULL || !replay(script_path, out)) {
            if (out != NULL) (void) fclose(out);
            fprintf(stderr, "FAIL cannot write golden\n");
            return 1;
        }
        if (fclose(out) != 0) return 1;
        printf("updated %s\n", golden_path);
        return 0;
    }
    /*
     * Replayed twice, from a fresh script and a fresh UI each time. The
     * stepper keeps no state the caller cannot see, so two passes that differ
     * would mean the determinism the device golden rests on is not there.
     */
    for (int pass = 0; pass < 2; pass++) {
        FILE *out = fopen(trace_path, "wb");
        if (out == NULL) {
            fprintf(stderr, "FAIL cannot write trace\n");
            return 1;
        }
        bool ok = replay(script_path, out);
        if (fclose(out) != 0) ok = false;
        if (!ok || !compare(trace_path, golden_path)) {
            fprintf(stderr, "FAIL replay pass %d\n", pass + 1);
            return 1;
        }
    }
    (void) remove(trace_path);
    printf("tilefinch-input-script-tests: PASS\n");
    return 0;
}

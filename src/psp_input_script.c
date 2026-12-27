/*
 * Scripted controller source: parser, stepper, and the name tables the log
 * and the host trace share. See internal/include/tilefinch/psp_input_script.h for the
 * design contract and docs/engineering/INPUT_SCRIPT_REFERENCE.md for the format.
 *
 * Deliberately free of PSP SDK dependencies: the host replay test and the
 * validation EBOOT run this exact object, so a script that passes on the host
 * walks the same steps on the device.
 */
#include "tilefinch/psp_input_script.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef __PSP__
#include <pspiofilemgr.h>
#endif

/* The screen and button tables below use switches without a default so that
   adding an enum value is a -Wswitch warning rather than an "unknown" in a
   golden nobody reads twice. Setting names come from the registry
   (psp_ui_settings.def) that also generates PspUiSettingId, and action names
   from the shared UI action registry. */

const char *psp_input_script_action_name(PspUiAction action)
{
    return psp_ui_action_name(action);
}

const char *psp_input_script_setting_name(PspUiSettingId setting)
{
    switch (setting) {
#define PSP_UI_SETTING(id, script_name) \
        case PSP_UI_SETTING_##id: return script_name;
#include "tilefinch/psp_ui_settings.def"
#undef PSP_UI_SETTING
    }
    return "unknown";
}

const char *psp_input_script_screen_name(PspUiScreen screen)
{
    switch (screen) {
        case PSP_UI_SCREEN_PAGE: return "page";
        case PSP_UI_SCREEN_MENU: return "menu";
        case PSP_UI_SCREEN_PAGE_TOOLS: return "page-tools";
        case PSP_UI_SCREEN_SHARE: return "share";
        case PSP_UI_SCREEN_SHARE_QR: return "share-qr";
        case PSP_UI_SCREEN_SELECT_TEXT: return "select-text";
        case PSP_UI_SCREEN_CONTEXT: return "context";
        case PSP_UI_SCREEN_SITE_CONTROLS: return "site-controls";
        case PSP_UI_SCREEN_PAGE_INFORMATION: return "page-information";
        case PSP_UI_SCREEN_OFFLINE_APP_PREVIEW:
            return "offline-app-preview";
        case PSP_UI_SCREEN_FILE_DOWNLOAD: return "file-download";
        case PSP_UI_SCREEN_ZIP_INSTALL: return "zip-install";
        case PSP_UI_SCREEN_PAGE_DIALOG: return "page-dialog";
        case PSP_UI_SCREEN_FAILURE_RECOVERY: return "failure-recovery";
        case PSP_UI_SCREEN_HELP: return "help";
        case PSP_UI_SCREEN_HELP_DETAIL: return "help-detail";
        case PSP_UI_SCREEN_OPTIONS: return "options";
        case PSP_UI_SCREEN_OPTION_ITEMS: return "option-items";
        case PSP_UI_SCREEN_EXPERIMENTAL_OPTIONS: return "experimental";
        case PSP_UI_SCREEN_GLYPH_OPTIONS: return "glyph-options";
        case PSP_UI_SCREEN_THEME_OPTIONS: return "theme-options";
        case PSP_UI_SCREEN_VIDEO_LANGUAGE_OPTIONS:
            return "video-language-options";
        case PSP_UI_SCREEN_UPDATE: return "update";
        case PSP_UI_SCREEN_UPDATE_VERSIONS: return "update-versions";
        case PSP_UI_SCREEN_DATA_OPTIONS: return "data-options";
        case PSP_UI_SCREEN_TABS: return "tabs";
        case PSP_UI_SCREEN_TEXT_ENTRY: return "text-entry";
        case PSP_UI_SCREEN_FIND: return "find";
        case PSP_UI_SCREEN_STORAGE_SITE: return "storage-site";
        case PSP_UI_SCREEN_STORAGE_OFFER: return "storage-offer";
        case PSP_UI_SCREEN_YOUTUBE_LOGIN: return "youtube-login";
        case PSP_UI_SCREEN_HEAVY_OFFER: return "heavy-offer";
        case PSP_UI_SCREEN_HOME: return "home";
        case PSP_UI_SCREEN_COLLECTIONS: return "collections";
        case PSP_UI_SCREEN_GLYPH_OFFER: return "glyph-offer";
        case PSP_UI_SCREEN_DIAGNOSTIC_QR: return "diagnostic-qr";
        case PSP_UI_SCREEN_MICROPHONE_PROMPT: return "microphone-prompt";
        case PSP_UI_SCREEN_IMAGE: return "image";
    }
    return "unknown";
}

const char *psp_input_script_button_name(PspUiButton button)
{
    switch (button) {
        case PSP_UI_BUTTON_UP: return "up";
        case PSP_UI_BUTTON_DOWN: return "down";
        case PSP_UI_BUTTON_LEFT: return "left";
        case PSP_UI_BUTTON_RIGHT: return "right";
        case PSP_UI_BUTTON_CONFIRM: return "cross";
        case PSP_UI_BUTTON_CANCEL: return "circle";
        case PSP_UI_BUTTON_TOOLBAR: return "triangle";
        case PSP_UI_BUTTON_RELOAD: return "square";
        case PSP_UI_BUTTON_PAGE_UP: return "ltrigger";
        case PSP_UI_BUTTON_PAGE_DOWN: return "rtrigger";
        case PSP_UI_BUTTON_ADDRESS: return "start";
        case PSP_UI_BUTTON_MENU: return "select";
    }
    return "unknown";
}

/* Scripts name the physical control, not the abstract one, because that is
   what a reviewer holding a PSP can follow. The mapping is the same table
   psp_ui_buttons() applies to the sampled pad. */
static uint32_t script_button_bit(const char *name)
{
    static const PspUiButton buttons[] = {
        PSP_UI_BUTTON_UP, PSP_UI_BUTTON_DOWN, PSP_UI_BUTTON_LEFT,
        PSP_UI_BUTTON_RIGHT, PSP_UI_BUTTON_CONFIRM, PSP_UI_BUTTON_CANCEL,
        PSP_UI_BUTTON_TOOLBAR, PSP_UI_BUTTON_RELOAD, PSP_UI_BUTTON_PAGE_UP,
        PSP_UI_BUTTON_PAGE_DOWN, PSP_UI_BUTTON_ADDRESS, PSP_UI_BUTTON_MENU
    };
    for (size_t at = 0; at < sizeof(buttons) / sizeof(buttons[0]); at++) {
        if (strcmp(psp_input_script_button_name(buttons[at]), name) == 0)
            return (uint32_t) buttons[at];
    }
    return 0;
}

void psp_input_script_reset(PspInputScript *script)
{
    if (script == NULL) return;
    memset(script, 0, sizeof(*script));
    script->stall_limit = PSP_INPUT_SCRIPT_STALL_LIMIT;
}

static bool script_parse_buttons(const char *text, uint32_t *buttons)
{
    char token[24];
    size_t at = 0;
    *buttons = 0;
    while (*text != '\0') {
        if (*text == '+') {
            text++;
            continue;
        }
        at = 0;
        while (*text != '\0' && *text != '+') {
            if (at + 1u >= sizeof(token)) return false;
            token[at++] = *text++;
        }
        token[at] = '\0';
        uint32_t bit = script_button_bit(token);
        if (bit == 0) return false;
        *buttons |= bit;
    }
    return *buttons != 0;
}

static bool script_positive_count(const char *text, unsigned long *count)
{
    if (*text == '\0') return false;
    char *end = NULL;
    unsigned long value = strtoul(text, &end, 10);
    if (end == NULL || *end != '\0') return false;
    if (value == 0 || value > 0xFFFFul) return false;
    *count = value;
    return true;
}

static bool script_analog_direction(
    const char *name, uint8_t *x, uint8_t *y)
{
    if (name == NULL || x == NULL || y == NULL) return false;
    *x = 128u;
    *y = 128u;
    if (strcmp(name, "left") == 0) *x = 0u;
    else if (strcmp(name, "right") == 0) *x = 255u;
    else if (strcmp(name, "up") == 0) *y = 0u;
    else if (strcmp(name, "down") == 0) *y = 255u;
    else if (strcmp(name, "up-left") == 0) { *x = 0u; *y = 0u; }
    else if (strcmp(name, "up-right") == 0) { *x = 255u; *y = 0u; }
    else if (strcmp(name, "down-left") == 0) { *x = 0u; *y = 255u; }
    else if (strcmp(name, "down-right") == 0) { *x = 255u; *y = 255u; }
    else return false;
    return true;
}

static PspInputScriptStep *script_push(PspInputScript *script)
{
    if (script->step_count >= PSP_INPUT_SCRIPT_STEP_LIMIT) return NULL;
    PspInputScriptStep *step = &script->steps[script->step_count++];
    memset(step, 0, sizeof(*step));
    return step;
}

static bool script_parse_line(
    PspInputScript *script, char *line, const char **reason)
{
    /* At most three operands; only stick accepts an optional button chord. */
    char *cursor = line;
    char *fields[4] = {NULL, NULL, NULL, NULL};
    size_t field_count = 0;
    while (*cursor != '\0' && field_count < 4u) {
        while (*cursor == ' ' || *cursor == '\t') cursor++;
        if (*cursor == '\0') break;
        fields[field_count++] = cursor;
        while (*cursor != '\0' && *cursor != ' ' && *cursor != '\t') cursor++;
        if (*cursor != '\0') *cursor++ = '\0';
    }
    while (*cursor == ' ' || *cursor == '\t') cursor++;
    if (*cursor != '\0') {
        *reason = "trailing text";
        return false;
    }
    if (field_count == 0) return true;

    char *command = fields[0];
    size_t command_length = strlen(command);
    bool advance_while_busy = command_length > 5u
        && strcmp(command + command_length - 5u, "-live") == 0;
    bool advance_when_painted = command_length > 5u
        && strcmp(command + command_length - 5u, "-page") == 0;
    bool advance_in_text_entry = command_length > 5u
        && strcmp(command + command_length - 5u, "-text") == 0;
    if (advance_while_busy || advance_when_painted || advance_in_text_entry)
        command[command_length - 5u] = '\0';
    unsigned long count = 0;
    uint32_t buttons = 0;
    PspInputScriptStep *step = NULL;

    if (strcmp(command, "tap-after") == 0) {
        if (!advance_while_busy || field_count != 3u
            || !script_positive_count(fields[1], &count)
            || !script_parse_buttons(fields[2], &buttons)) {
            *reason = "tap-after-live needs a delay in milliseconds and buttons";
            return false;
        }
        step = script_push(script);
        if (step == NULL) { *reason = "too many steps"; return false; }
        step->kind = (uint8_t) PSP_INPUT_SCRIPT_STEP_TIMED_PRESS;
        step->advance_while_busy = true;
        step->ticks = 2u;
        step->delay_ms = (uint16_t) count;
        step->buttons = (uint16_t) buttons;
        return true;
    }

    if (strcmp(command, "wait") == 0 || strcmp(command, "until") == 0) {
        bool until = command[0] == 'u';
        if (field_count != 2u || !script_positive_count(fields[1], &count)) {
            *reason = until ? "until needs a positive frame bound"
                            : "wait needs a positive frame count";
            return false;
        }
        step = script_push(script);
        if (step == NULL) { *reason = "too many steps"; return false; }
        step->kind = (uint8_t) (until ? PSP_INPUT_SCRIPT_STEP_UNTIL
                                      : PSP_INPUT_SCRIPT_STEP_WAIT);
        step->advance_while_busy = advance_while_busy;
        step->advance_when_painted = advance_when_painted;
        step->advance_in_text_entry = advance_in_text_entry;
        step->ticks = (uint16_t) count;
        return true;
    }
    if (strcmp(command, "tap") == 0 || strcmp(command, "hold") == 0) {
        bool is_hold = command[0] == 'h';
        if (is_hold) {
            if (field_count != 3u
                || !script_positive_count(fields[1], &count)
                || !script_parse_buttons(fields[2], &buttons)) {
                *reason = "hold needs a frame count and buttons";
                return false;
            }
        } else {
            if (field_count != 2u
                || !script_parse_buttons(fields[1], &buttons)) {
                *reason = "tap needs buttons";
                return false;
            }
            count = 1u;
        }
        step = script_push(script);
        if (step == NULL) { *reason = "too many steps"; return false; }
        step->kind = (uint8_t) (is_hold ? PSP_INPUT_SCRIPT_STEP_HOLD
                                       : PSP_INPUT_SCRIPT_STEP_PRESS);
        step->advance_while_busy = advance_while_busy;
        step->advance_when_painted = advance_when_painted;
        step->advance_in_text_entry = advance_in_text_entry;
        /* A tap includes its release frame.  Without it, adjacent taps of the
           same button collapse into one edge because previous_buttons stays
           held across the step boundary. */
        step->ticks = (uint16_t) (is_hold ? count : 2u);
        step->buttons = (uint16_t) buttons;
        return true;
    }
    if (strcmp(command, "press") == 0) {
        if (field_count != 3u
            || !script_positive_count(fields[1], &count)
            || count > 0x7FFFul
            || !script_parse_buttons(fields[2], &buttons)) {
            *reason = "press needs a press count and buttons";
            return false;
        }
        step = script_push(script);
        if (step == NULL) { *reason = "too many steps"; return false; }
        step->kind = (uint8_t) PSP_INPUT_SCRIPT_STEP_PRESS;
        step->advance_while_busy = advance_while_busy;
        step->advance_when_painted = advance_when_painted;
        step->advance_in_text_entry = advance_in_text_entry;
        /* Held frame then released frame, so every pair is one press edge. */
        step->ticks = (uint16_t) (count * 2ul);
        step->buttons = (uint16_t) buttons;
        return true;
    }
    if (strcmp(command, "stick") == 0) {
        uint8_t analog_x = 128u, analog_y = 128u;
        if ((field_count != 3u && field_count != 4u)
            || !script_positive_count(fields[1], &count)
            || !script_analog_direction(
                   fields[2], &analog_x, &analog_y)
            || (field_count == 4u && !script_parse_buttons(fields[3], &buttons))) {
            *reason = "stick needs a frame count and direction";
            return false;
        }
        step = script_push(script);
        if (step == NULL) { *reason = "too many steps"; return false; }
        step->kind = (uint8_t) PSP_INPUT_SCRIPT_STEP_ANALOG;
        step->advance_while_busy = advance_while_busy;
        step->advance_when_painted = advance_when_painted;
        step->advance_in_text_entry = advance_in_text_entry;
        step->ticks = (uint16_t) count;
        step->analog_x = analog_x;
        step->analog_y = analog_y;
        step->buttons = (uint16_t) buttons;
        return true;
    }
    if (strcmp(command, "mark") == 0) {
        if (field_count != 2u
            || strlen(fields[1]) >= PSP_INPUT_SCRIPT_MARK_CAPACITY) {
            *reason = "mark needs a short name";
            return false;
        }
        step = script_push(script);
        if (step == NULL) { *reason = "too many steps"; return false; }
        step->kind = (uint8_t) PSP_INPUT_SCRIPT_STEP_MARK;
        step->advance_while_busy = advance_while_busy;
        step->advance_when_painted = advance_when_painted;
        step->advance_in_text_entry = advance_in_text_entry;
        step->ticks = 1u;
        snprintf(step->mark, sizeof(step->mark), "%s", fields[1]);
        return true;
    }
    if (strcmp(command, "answer-question") == 0) {
        if (field_count != 3u || advance_in_text_entry
            || !script_positive_count(fields[1], &count) || count < 2u
            || !script_parse_buttons(fields[2], &buttons)) {
            *reason = "answer-question needs a frame bound (2 or more) and buttons";
            return false;
        }
        step = script_push(script);
        if (step == NULL) { *reason = "too many steps"; return false; }
        step->kind = (uint8_t) PSP_INPUT_SCRIPT_STEP_ANSWER_QUESTION;
        step->advance_while_busy = advance_while_busy;
        step->advance_when_painted = advance_when_painted;
        step->ticks = (uint16_t) count;
        step->buttons = (uint16_t) buttons;
        return true;
    }
    if (strcmp(command, "focus-page-media") == 0) {
        if (field_count != 1u || advance_in_text_entry) {
            *reason = "focus-page-media takes no operands";
            return false;
        }
        step = script_push(script);
        if (step == NULL) { *reason = "too many steps"; return false; }
        step->kind = (uint8_t) PSP_INPUT_SCRIPT_STEP_PAGE_ACTION;
        step->advance_while_busy = advance_while_busy;
        step->advance_when_painted = advance_when_painted;
        step->page_action = (uint8_t) PSP_INPUT_SCRIPT_PAGE_ACTION_FOCUS_MEDIA;
        step->ticks = 1u;
        return true;
    }
    if (strcmp(command, "end") == 0) {
        if (field_count != 1u || advance_while_busy || advance_when_painted
            || advance_in_text_entry) {
            *reason = "end takes no operands";
            return false;
        }
        step = script_push(script);
        if (step == NULL) { *reason = "too many steps"; return false; }
        step->kind = (uint8_t) PSP_INPUT_SCRIPT_STEP_END;
        step->ticks = 1u;
        return true;
    }
    *reason = "unknown command";
    return false;
}

bool psp_input_script_parse(
    PspInputScript *script, const char *text, const char *path,
    PspInputScriptWarning warning, void *warning_context)
{
    if (script == NULL || text == NULL) return false;
    psp_input_script_reset(script);
    char line[192];
    size_t line_number = 0;
    const char *cursor = text;
    bool ok = true;
    while (*cursor != '\0' && ok) {
        size_t length = 0;
        while (cursor[length] != '\0' && cursor[length] != '\n') length++;
        line_number++;
        size_t copy = length;
        while (copy > 0 && cursor[copy - 1u] == '\r') copy--;
        if (copy >= sizeof(line)) {
            if (warning != NULL)
                warning(warning_context, path, line_number, "line too long");
            ok = false;
            break;
        }
        memcpy(line, cursor, copy);
        line[copy] = '\0';
        cursor += length;
        if (*cursor == '\n') cursor++;
        char *content = line;
        while (*content == ' ' || *content == '\t') content++;
        if (*content == '\0' || *content == '#') continue;
        if (!script->step_count && !script->no_focus_hashes
            && strcmp(content, "no-focus-hashes") == 0) {
            script->no_focus_hashes = true;
            continue;
        }
        const char *reason = "malformed line";
        if (!script_parse_line(script, content, &reason)) {
            if (warning != NULL)
                warning(warning_context, path, line_number, reason);
            ok = false;
        }
    }
    if (!ok || script->step_count == 0) {
        if (ok && warning != NULL)
            warning(warning_context, path, line_number, "no steps");
        psp_input_script_reset(script);
        return false;
    }
    script->step = 0;
    script->step_remaining = script->steps[0].ticks;
    script->armed = true;
    return true;
}

bool psp_input_script_load(
    PspInputScript *script, const char *path,
    PspInputScriptWarning warning, void *warning_context)
{
    if (script != NULL) psp_input_script_reset(script);
    if (script == NULL || path == NULL) return false;
#ifdef __PSP__
    /* HostFS may return a short first read even for a small regular file.
       Size first, then use the same exact native-read loop as the trust-bundle
       startup probe. This also distinguishes an empty file from a transient
       short read without involving newlib's unreliable host0: adapter. */
    SceIoStat file_stat;
    memset(&file_stat, 0, sizeof(file_stat));
    if (sceIoGetstat(path, &file_stat) < 0 || file_stat.st_size <= 0) {
        if (warning != NULL) warning(warning_context, path, 0, "not found");
        return false;
    }
    char text[8192];
    bool overflowed = (uint64_t) file_stat.st_size >= sizeof(text);
    size_t expected = overflowed ? 0u : (size_t) file_stat.st_size;
    SceUID file = overflowed ? -1 : sceIoOpen(path, PSP_O_RDONLY, 0);
    bool read_failed = !overflowed && file < 0;
    size_t read = 0;
    while (!read_failed && read < expected) {
        int result = sceIoRead(file, text + read, expected - read);
        if (result <= 0) {
            read_failed = true;
            break;
        }
        read += (size_t) result;
    }
    if (file >= 0 && sceIoClose(file) < 0) read_failed = true;
#else
    FILE *file = fopen(path, "rb");
    if (file == NULL) {
        if (warning != NULL) warning(warning_context, path, 0, "not found");
        return false;
    }
    /* Scripts are a few hundred bytes of text; refuse anything that is not,
       rather than sizing a buffer from a file the device just found. */
    char text[8192];
    size_t read = fread(text, 1u, sizeof(text) - 1u, file);
    bool read_failed = ferror(file) != 0;
    bool overflowed = false;
    if (!read_failed && read == sizeof(text) - 1u) {
        int extra = fgetc(file);
        if (extra != EOF) overflowed = true;
        else if (ferror(file) != 0) read_failed = true;
    }
    (void) fclose(file);
#endif
    if (read_failed || overflowed) {
        if (warning != NULL)
            warning(warning_context, path, 0,
                    read_failed ? "read failed" : "too large");
        return false;
    }
    text[read] = '\0';
    return psp_input_script_parse(
        script, text, path, warning, warning_context);
}

bool psp_input_script_armed(const PspInputScript *script)
{
    return script != NULL && script->armed;
}

void psp_input_script_interrupt(PspInputScript *script)
{
    if (script == NULL || !script->armed) return;
    script->finished = true;
    script->mark = NULL;
    script->page_action = 0u;
}

bool psp_input_script_eof_pending(const PspInputScript *script)
{
    return script != NULL && script->armed && !script->finished
        && (script->step >= script->step_count
            || (script->step_remaining == 0u
                && (size_t) script->step + 1u >= script->step_count));
}

const char *psp_input_script_mark(const PspInputScript *script)
{
    return script == NULL ? NULL : script->mark;
}

void psp_input_script_set_media_question(
    PspInputScript *script, bool question_pending, bool playing)
{
    if (script == NULL) return;
    script->media_question_pending = question_pending;
    script->media_playing = playing;
}

PspInputScriptQuestionOutcome psp_input_script_question_outcome(
    const PspInputScript *script)
{
    return script == NULL ? PSP_INPUT_SCRIPT_QUESTION_NONE
        : (PspInputScriptQuestionOutcome) script->question_outcome;
}

PspInputScriptPageAction psp_input_script_page_action(
    const PspInputScript *script)
{
    return script == NULL ? PSP_INPUT_SCRIPT_PAGE_ACTION_NONE
        : (PspInputScriptPageAction) script->page_action;
}

bool psp_input_script_exit_pending(const PspInputScript *script)
{
    return script != NULL && script->armed && script->finished
        && (script->reached_end || script->stalled);
}

bool psp_input_script_cancel_exhausted_modal(
    PspInputScript *script, PspUiInput *input)
{
    if (input == NULL || !psp_input_script_exit_pending(script)) return false;
    script->stalled = true;
    memset(input, 0, sizeof(*input));
    input->held = input->pressed = PSP_UI_BUTTON_MENU;
    input->analog_x = input->analog_y = 128;
    return true;
}

bool psp_input_script_awaiting_condition(const PspInputScript *script)
{
    return script != NULL && script->armed && !script->finished
        && script->step < script->step_count
        && script->step_remaining != 0u
        && script->steps[script->step].kind
               == (uint8_t) PSP_INPUT_SCRIPT_STEP_UNTIL;
}

void psp_input_script_satisfy_condition(PspInputScript *script)
{
    if (psp_input_script_awaiting_condition(script))
        script->condition_met = true;
}

bool psp_input_script_advance(
    PspInputScript *script, PspUiInput *input, uint32_t previous_buttons,
    bool ready)
{
    return psp_input_script_advance_with_page(
        script, input, previous_buttons, ready, false);
}

bool psp_input_script_advance_with_page(
    PspInputScript *script, PspUiInput *input, uint32_t previous_buttons,
    bool ready, bool page_ready)
{
    if (input != NULL) {
        input->held = 0;
        input->pressed = 0;
        input->analog_x = 128;
        input->analog_y = 128;
        /* Zero selects psp_ui_update()'s nominal 16 ms cadence, so overlay
           animation, focus repeat, and toast expiry advance by frame count
           rather than by however long the host took to get here. */
        input->elapsed_ms = 0;
    }
    if (script == NULL) return false;
    script->mark = NULL;
    script->page_action = 0u;
    script->pressed_us = 0;
    script->question_outcome = (uint8_t) PSP_INPUT_SCRIPT_QUESTION_NONE;
    if (!script->armed || script->finished) return false;
    while (script->step < script->step_count && script->step_remaining == 0u) {
        script->step++;
        script->question_pressing = false;
        script->step_due_us = script->next_step_due_us;
        script->next_step_due_us = 0;
        if (script->step < script->step_count)
            script->step_remaining = script->steps[script->step].ticks;
    }
    if (script->step >= script->step_count) {
        script->reached_end = true;
        script->finished = true;
        return false;
    }
    const PspInputScriptStep *step = &script->steps[script->step];
    if (step->kind == (uint8_t) PSP_INPUT_SCRIPT_STEP_TIMED_PRESS
        && script->step_remaining == 2u) {
        if (script->step_due_us == 0u) {
            uint64_t delay = (uint64_t) step->delay_ms * 1000u;
            script->step_due_us = delay > UINT64_MAX - script->now_us
                ? UINT64_MAX : script->now_us + delay;
        }
        if (script->now_us < script->step_due_us) return true;
    }
    if (step->kind == (uint8_t) PSP_INPUT_SCRIPT_STEP_UNTIL
        && script->condition_met && script->step_remaining > 1u)
        script->step_remaining = 1u;
    script->condition_met = false;
    ready = ready || (page_ready && step->advance_when_painted);
    if (step->advance_in_text_entry) ready = script->text_entry_open;
    /* A tap can synchronously enter a long operation on its held half. Its
       following half is a neutral release, not a second user action. Drain
       only that release while busy so an explicit `-live` step after the tap
       can reach the cooperative supervisor. Never drain an ordinary held
       frame or another ordinary step. */
    bool pending_tap_release =
        !ready && !step->advance_while_busy
        && step->kind == (uint8_t) PSP_INPUT_SCRIPT_STEP_PRESS
        && (script->step_remaining % 2u) != 0u;
    if (!ready && !step->advance_while_busy && !pending_tap_release) {
        if (script->stalled_ticks++ == 0)
            script->stall_started_us = script->now_us;
        uint64_t limit = script->stall_limit;
        uint64_t busy_us = script->now_us > script->stall_started_us
            ? script->now_us - script->stall_started_us : 0;
        bool expired = script->now_us != 0
            ? busy_us >= limit * PSP_INPUT_SCRIPT_NOMINAL_FRAME_US
              || script->stalled_ticks >= limit * 4u
            : script->stalled_ticks >= limit;
        if (limit != 0 && expired) {
            script->stalled = true;
            script->finished = true;
            return false;
        }
        /* No new scripted sample was consumed. Keep an already held chord
           latched while a hold or stick step is paused. Publishing neutral
           here would manufacture a release and a new Cross edge on resume,
           breaking drag gestures whenever layout interrupts the input loop. */
        if (input != NULL
            && (step->kind == (uint8_t) PSP_INPUT_SCRIPT_STEP_HOLD
                || step->kind == (uint8_t) PSP_INPUT_SCRIPT_STEP_ANALOG)) {
            input->held = previous_buttons & step->buttons;
        }
        return true;
    }
    script->stalled_ticks = 0;
    if (step->kind == (uint8_t) PSP_INPUT_SCRIPT_STEP_END) {
        script->reached_end = true;
        script->finished = true;
        return false;
    }
    if (step->kind == (uint8_t) PSP_INPUT_SCRIPT_STEP_MARK
        && script->step_remaining == step->ticks)
        script->mark = step->mark;
    if (step->kind == (uint8_t) PSP_INPUT_SCRIPT_STEP_PAGE_ACTION
        && script->step_remaining == step->ticks)
        script->page_action = step->page_action;
    if (step->kind == (uint8_t) PSP_INPUT_SCRIPT_STEP_ANSWER_QUESTION
        && !script->question_pressing) {
        /* Decide on this frame: a pending question becomes a tap (held
           frame, then release); media already playing, or the last frame
           of the bound, ends the step idle. */
        if (script->media_question_pending) {
            script->question_pressing = true;
            script->step_remaining = 2u;
            script->question_outcome =
                (uint8_t) PSP_INPUT_SCRIPT_QUESTION_ANSWERED;
        } else if (script->media_playing || script->step_remaining <= 1u) {
            script->step_remaining = 1u;
            script->question_outcome = (uint8_t) (script->media_playing
                ? PSP_INPUT_SCRIPT_QUESTION_NOT_ASKED
                : PSP_INPUT_SCRIPT_QUESTION_TIMED_OUT);
        }
    }
    bool holding = step->kind == (uint8_t) PSP_INPUT_SCRIPT_STEP_HOLD
        || (step->kind == (uint8_t) PSP_INPUT_SCRIPT_STEP_ANALOG
            && step->buttons != 0);
    if (step->kind == (uint8_t) PSP_INPUT_SCRIPT_STEP_PRESS
        || step->kind == (uint8_t) PSP_INPUT_SCRIPT_STEP_TIMED_PRESS) {
        /* Frames run down from an even total, so an even remainder is the
           held half and the following odd remainder releases it. */
        holding = (script->step_remaining % 2u) == 0u;
    }
    if (step->kind == (uint8_t) PSP_INPUT_SCRIPT_STEP_ANSWER_QUESTION)
        holding = script->question_pressing
            && script->step_remaining == 2u;
    if (holding && input != NULL) {
        input->held = step->buttons;
        input->pressed = step->buttons & ~previous_buttons;
        if (input->pressed != 0
            && step->kind == (uint8_t) PSP_INPUT_SCRIPT_STEP_TIMED_PRESS)
            script->pressed_us = script->step_due_us;
        script->held_ticks++;
        if (!ready && input->pressed != 0) script->busy_press_edges++;
    }
    if (step->kind == (uint8_t) PSP_INPUT_SCRIPT_STEP_ANALOG
        && input != NULL) {
        input->analog_x = step->analog_x;
        input->analog_y = step->analog_y;
    }
    if (!ready) script->busy_ticks++;
    script->step_remaining--;
    script->ticks++;
    if (script->step_remaining == 0u && script->step + 1u < script->step_count
        && script->steps[script->step + 1u].kind
               == (uint8_t) PSP_INPUT_SCRIPT_STEP_TIMED_PRESS) {
        /* Arm before returning to owner work. Waiting until the next poll
           would exclude exactly the busy interval this probe measures. */
        uint64_t delay = (uint64_t) script->steps[script->step + 1u].delay_ms * 1000u;
        script->next_step_due_us = delay > UINT64_MAX - script->now_us
            ? UINT64_MAX : script->now_us + delay;
    }
    return true;
}

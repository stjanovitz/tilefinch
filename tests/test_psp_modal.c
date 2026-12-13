/* Drive the native owner loop with deterministic pad, clock and LCD calls. */
#include "tilefinch/psp_ui.h"
#include <stdio.h>

#define CHECK(c) do { if (!(c)) { fprintf(stderr, "%d: %s\n", __LINE__, #c); return 1; } } while (0)
typedef struct { unsigned previous_buttons; uint64_t navigation_watchdog; } PspInteractiveState;
typedef struct {
    PspUiState supervisor_ui;
    unsigned supervisor_previous_buttons, fallback_previous_buttons;
    uint64_t last_checkpoint_us, cancellation_requested_us;
    bool owner_thread_only, cancellation, view;
} PspNavigationCooperate;
typedef struct { uint32_t Buttons; } SceCtrlData;
#include "../src/psp_app/psp_app_modal.h"

static PspNavigationCooperate psp_navigation_cooperate;
static bool home, psp_lifecycle = true, supervised, locked, pad_failed;
static int wait_result;
static unsigned buttons, latch, timer_ticks, restores, queued;
static uint64_t now, duration;
static uint16_t frame;
static bool psp_home_exit_pending(void) { return home; }
static bool psp_lifecycle_presentation_allowed(bool *allowed) { return *allowed; }
static bool psp_presentation_fence_acquire(void) { return locked = supervised; }
static void psp_presentation_fence_release(bool acquired) { if (acquired) locked = false; }
static const uint16_t *psp_supervisor_page_frame(PspNavigationCooperate *c)
{ (void)c; return &frame; }
static uint64_t sceKernelGetSystemTimeWide(void) { return now; }
static unsigned psp_controller_take_latched_pressed(void)
{ unsigned result = latch; latch = 0; return result; }
static int sceCtrlPeekBufferPositive(SceCtrlData *pad, int count)
{ pad->Buttons = buttons; return pad_failed ? -1 : count; }
static unsigned psp_ui_buttons(unsigned raw) { return raw >> 1; }
static PspUiInput psp_ui_input(SceCtrlData *pad, unsigned old, unsigned ms)
{
    (void)ms;
    unsigned held = psp_ui_buttons(pad->Buttons);
    return (PspUiInput){.held = held, .pressed = held & ~old};
}
static void psp_log_heartbeat(void) {}
static void psp_log_set_stage(const char *stage) { (void)stage; }
#define WORK_LEDGER_SLEEP 1u
static unsigned work_ledger_enter(unsigned id) { return id; }
static void work_ledger_leave(unsigned id) { (void)id; }
static int sceDisplayWaitVblankStart(void) { now += 16000; return wait_result; }
static void psp_display_timer_wait(const PspUiState *ui) { if (ui) ++timer_ticks; }
static bool psp_present_internal(const uint16_t *pixels, const PspUiState *ui, bool full)
{ if (pixels && ui && full) ++restores; return true; }
static void psp_navigation_watchdog_pause(uint64_t *paused, uint64_t us) { *paused += us; }
static void psp_page_dialog_add_open_us(uint64_t us) { duration += us; }
static void tilefinch_cancellation_request(bool *flag) { *flag = true; }
static void psp_navigation_cooperate_queue_page_input(unsigned mask) { queued |= mask; }
#include "../src/psp_app/psp_app_modal.inc"

int main(void)
{
    static PspUiState ui;
    PspInteractiveState interactive = {0};
    PspModalScope scope;
    PspNavigationCooperate *c = &psp_navigation_cooperate;
    supervised = c->view = true;
    latch = PSP_UI_BUTTON_CONFIRM;
    buttons = latch << 1;
    CHECK(!psp_modal_begin(&scope, &interactive, &ui, NULL, false) && !locked);
    CHECK(psp_modal_begin(&scope, &interactive, &ui, NULL, true) && locked);
    CHECK(!latch && scope.base == &c->supervisor_ui && scope.frame == &frame);
    CHECK(psp_modal_sample(&scope, false));
    CHECK(psp_modal_poll_work(&scope, UINT32_MAX)); /* still holding opener */
    buttons = 0;
    CHECK(psp_modal_poll_work(&scope, UINT32_MAX));
    latch = PSP_UI_BUTTON_PAGE_DOWN;
    CHECK(!psp_modal_poll_work(&scope, UINT32_MAX));
    CHECK(psp_modal_wait(&scope, "image") && scope.input.pressed == PSP_UI_BUTTON_PAGE_DOWN);
    CHECK(psp_modal_wait(&scope, NULL) && !scope.input.pressed && timer_ticks == 2);
    buttons = PSP_UI_BUTTON_CANCEL << 1;
    CHECK(!psp_modal_poll_work(&scope, PSP_UI_BUTTON_CANCEL));
    latch = PSP_UI_BUTTON_CANCEL;
    pad_failed = true;
    CHECK(psp_modal_finish(&scope, true, true) == 32000);
    CHECK(!locked && !latch && restores == 1 && duration == interactive.navigation_watchdog);
    CHECK(c->supervisor_previous_buttons == buttons && c->fallback_previous_buttons == buttons);
    CHECK(interactive.previous_buttons == PSP_UI_BUTTON_CANCEL);
    CHECK(c->cancellation && c->cancellation_requested_us == now && !queued);
    supervised = pad_failed = false;
    CHECK(psp_modal_begin(&scope, NULL, &ui, &frame, false));
    wait_result = -1;
    CHECK(!psp_modal_wait(&scope, NULL) && timer_ticks == 2);
    psp_modal_finish(&scope, false, true);
    CHECK(queued == PSP_UI_BUTTON_CANCEL && restores == 1);
    queued = 0;
    CHECK(psp_modal_begin(&scope, NULL, &ui, &frame, false));
    home = true;
    CHECK(!psp_modal_poll_work(&scope, UINT32_MAX) && scope.interrupted);
    psp_modal_finish(&scope, true, true);
    CHECK(!queued && restores == 1);
    home = false;
    psp_lifecycle = false;
    CHECK(!psp_modal_begin(&scope, NULL, &ui, &frame, false));
    return 0;
}

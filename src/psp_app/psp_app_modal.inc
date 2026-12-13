/* The owner never pumps page script inside a native modal. Keep the pad
   and frame fenced together through the final redraw and button handoff. */
bool psp_modal_active(void)
{
    return !psp_home_exit_pending()
        && psp_lifecycle_presentation_allowed(&psp_lifecycle);
}

bool psp_modal_begin(PspModalScope *scope, PspInteractiveState *interactive,
    const PspUiState *ui, const uint16_t *frame, bool use_supervised_view)
{
    if (!psp_modal_active()) return false;
    bool fenced = psp_presentation_fence_acquire();
    if (fenced && use_supervised_view) {
        ui = &psp_navigation_cooperate.supervisor_ui;
        frame = psp_supervisor_page_frame(&psp_navigation_cooperate);
    }
    if (!frame || !ui || !psp_modal_active()) {
        psp_presentation_fence_release(fenced);
        return false;
    }
    uint64_t now = sceKernelGetSystemTimeWide();
    *scope = (PspModalScope){.interactive = interactive, .base = ui, .frame = frame,
        .fenced = fenced, .opened_us = now, .sampled_us = now};
    (void) psp_controller_take_latched_pressed();
    return true;
}

bool psp_modal_sample(PspModalScope *scope, bool scripted)
{
    SceCtrlData pad = {0};
    if (!psp_modal_active() || sceCtrlPeekBufferPositive(&pad, 1) <= 0) return false;
    uint64_t now = sceKernelGetSystemTimeWide();
    uint32_t held = scope->input.held;
    scope->raw = pad.Buttons;
    scope->input = psp_ui_input(&pad, held, (unsigned)((now - scope->sampled_us) / 1000u));
    scope->input.pressed |= psp_controller_take_latched_pressed() & ~held;
    scope->sampled_us = now;
#ifdef TILEFINCH_PSP_VALIDATION_LOG
    if (scripted) (void) psp_input_script_text_frame(&scope->input);
#else
    (void) scripted;
#endif
    scope->input.pressed |= scope->pending;
    scope->pending = 0;
    return true;
}

/* A decoder checkpoint may observe a complete tap between two vblanks.
   Retain that edge for the modal only. Never advance the script or dispatch
   page work while the decoder owns its scratch allocator. */
bool psp_modal_poll_work(PspModalScope *scope, uint32_t stop_buttons)
{
    SceCtrlData pad = {0};
    if (!psp_modal_active() || sceCtrlPeekBufferPositive(&pad, 1) <= 0) {
        scope->interrupted = true;
        return false;
    }
    uint32_t held = psp_ui_buttons(pad.Buttons);
    scope->raw = pad.Buttons;
    scope->pending |= (held | psp_controller_take_latched_pressed()) & ~scope->input.held;
    scope->input.held = held;
    return !(scope->pending & stop_buttons);
}

bool psp_modal_wait(PspModalScope *scope, const char *stage)
{
    if (!psp_modal_active()) return false;
    psp_log_heartbeat();
    if (stage) psp_log_set_stage(stage);
    unsigned ledger = work_ledger_enter(WORK_LEDGER_SLEEP);
    int result = sceDisplayWaitVblankStart();
    work_ledger_leave(ledger);
    if (result < 0 || !psp_modal_sample(scope, true)) return false;
    psp_display_timer_wait(scope->base);
    return true;
}

uint64_t psp_modal_finish(PspModalScope *scope, bool restore, bool leave_page)
{
    PspNavigationCooperate *cooperate = &psp_navigation_cooperate;
    if (restore && psp_modal_active())
        (void) psp_present_internal(scope->frame, scope->base, true);
    SceCtrlData pad = {0};
    uint32_t still = sceCtrlPeekBufferPositive(&pad, 1) > 0 ? pad.Buttons : scope->raw;
    (void) psp_controller_take_latched_pressed();
    uint64_t now = sceKernelGetSystemTimeWide();
    uint64_t elapsed = now > scope->opened_us ? now - scope->opened_us : 0;
    if (scope->fenced) {
        cooperate->supervisor_previous_buttons = still;
        cooperate->fallback_previous_buttons = still;
        cooperate->last_checkpoint_us = now;
    }
    if (scope->interactive) {
        scope->interactive->previous_buttons = psp_ui_buttons(still);
        psp_navigation_watchdog_pause(&scope->interactive->navigation_watchdog, elapsed);
    }
    psp_page_dialog_add_open_us(elapsed);
    if (leave_page && psp_modal_active()) {
        if (scope->fenced && !cooperate->owner_thread_only && cooperate->view) {
            tilefinch_cancellation_request(&cooperate->cancellation);
            cooperate->cancellation_requested_us = now;
        } else {
            (void) psp_navigation_cooperate_queue_page_input(PSP_UI_BUTTON_CANCEL);
        }
    }
    psp_presentation_fence_release(scope->fenced);
    return elapsed;
}

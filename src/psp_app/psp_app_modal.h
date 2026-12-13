/* Private to the owner-thread modal runner and its host harness. */
#ifndef TILEFINCH_PSP_APP_MODAL_H
#define TILEFINCH_PSP_APP_MODAL_H

typedef struct {
    PspInteractiveState *interactive;
    const PspUiState *base;
    const uint16_t *frame;
    uint64_t opened_us, sampled_us;
    uint32_t raw, pending;
    PspUiInput input;
    bool fenced, interrupted;
} PspModalScope;

bool psp_modal_begin(PspModalScope *scope, PspInteractiveState *interactive,
    const PspUiState *ui, const uint16_t *frame, bool use_supervised_view);
bool psp_modal_sample(PspModalScope *scope, bool scripted);
bool psp_modal_poll_work(PspModalScope *scope, uint32_t stop_buttons);
bool psp_modal_wait(PspModalScope *scope, const char *stage);
bool psp_modal_active(void);
uint64_t psp_modal_finish(PspModalScope *scope, bool restore, bool leave_page);
#endif

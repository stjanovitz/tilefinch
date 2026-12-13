#include "tilefinch/psp_image_gallery.h"

bool psp_page_hold(PspPagePress *press, TilefinchView *page,
    PspUiState *ui, PspUiInput *input, uint64_t now_ms, TilefinchContextTarget *out)
{
    const uint32_t key = PSP_UI_BUTTON_CONFIRM;
    bool pending = press->target.identity != 0;
    if (!pending && input->pressed != key) return false;
    bool pointing = ui->cursor_visible && ui->analog_cursor_enabled;
    if (ui->screen != PSP_UI_SCREEN_PAGE || ui->captive_portal_active ||
        ui->page_gamepad_capture || ui->page_fullscreen || ui->loading ||
        ui->cursor_pointer_down || (ui->toast_frames && ui->toast_kind != PSP_UI_TOAST_PLAIN) ||
        (input->pressed & ~key) || !out || !page || tilefinch_view_work(page, TILEFINCH_WORK_LOADING) ||
        (pending && (press->target.document != tilefinch_view_document_id(page)
                     || press->pointing != pointing))) {
        press->target.identity = 0;
        return false;
    }
    /* Give moving presses straight back to the pointer (maps, sliders,
       dragging). A hold must remain stationary. */
    if (pointing && (input->analog_x < 104 || input->analog_x > 152
                    || input->analog_y < 104 || input->analog_y > 152)) {
        if (pending) {
            press->target.identity = 0;
            input->pressed |= key;
            input->held |= key;
        }
        return false;
    }
    if (pending && (input->held & key) && now_ms - press->since_ms < 450u) {
        input->pressed &= ~key;
        ui->cursor_idle_ms = 0;
        return false;
    }
    TilefinchContextTarget target;
    int x = ui->cursor_x_milli / 1000, y = ui->cursor_y_milli / 1000;
    bool found = (!pending || press->target.kind == TILEFINCH_IMAGE)
        && tilefinch_view_address_target(page, TILEFINCH_IMAGE, pointing, x, y, &target);
    if (!found && (!pending || press->target.kind != TILEFINCH_IMAGE))
        found = tilefinch_view_context_target(page, pointing ? TILEFINCH_AT_POINT : TILEFINCH_AT_FOCUS,
                                              x, y, &target);
    if (!pending) {
        if (!found || !(input->held & key)) return false;
        *press = (PspPagePress){.target = target, .since_ms = now_ms, .pointing = pointing};
        ui->cursor_idle_ms = 0;
        input->pressed &= ~key;
        return false;
    }
    uintptr_t previous = press->target.identity;
    press->target.identity = 0;
    input->pressed &= ~key;
    if (!found || previous != target.identity || press->target.source != target.source
        || press->target.kind != target.kind)
        return false;
    if (now_ms - press->since_ms >= 450u) {
        *out = target;
        return true;
    }
    /* Recreate the ordinary Cross edge, including the cursor's pointer-down.
       Its real release is observed by psp_ui_update on the following frame. */
    input->pressed |= key;
    input->held |= key;
    return false;
}

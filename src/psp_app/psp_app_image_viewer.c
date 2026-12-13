/* An image borrows its page only while the browser thread is stopped in
 * this modal. The live UI never holds a pointer into the modal. Actions
 * that might navigate or start a download run after relinquishing the pad. */
#include "psp_app_internal.h"
#include "tilefinch/psp_image_decode.h"

typedef struct {
    PspUiState ui;
    PspImagePanel panel;
    TilefinchImageGallery gallery;
    TilefinchContextTarget target;
    uint8_t *upgrade;
    bool tried_upgrade;
} ImageModal;

static void release_qr(Budget *budget, PspImagePanel *panel)
{
    budget_free(budget, (void *) panel->qr);
    panel->qr = NULL;
}

static void select_image(PspApp *app, ImageModal *modal, unsigned index)
{
    TilefinchImagePreview src;
    if (!tilefinch_view_image_preview(app->browser->view, &modal->gallery, index, &src)) return;
    modal->target = src.target;
    PspImagePanel *p = &modal->panel;
    image_resource_free_decoded(app->browser->budget, modal->upgrade);
    modal->upgrade = NULL;
    modal->tried_upgrade = false;
    p->rgba = src.rgba;
    p->width = src.width;
    p->height = src.height;
    p->count = modal->gallery.count;
    p->index = index;
    p->selected = 0;
    p->message = NULL;
    char url[TILEFINCH_URL_CAPACITY];
    p->actions = tilefinch_view_context_url(app->browser->view, &modal->target,
                                             url, sizeof(url), NULL);
    psp_image_view_init(&p->view, src.source_width, src.source_height);
}

static bool poll_upgrade(void *scope)
{
    return psp_modal_poll_work(scope, UINT32_MAX);
}

static bool poll_file(void *scope)
{
    return psp_modal_poll_work(scope, PSP_UI_BUTTON_CANCEL);
}

static bool upgrade_image(PspApp *app, ImageModal *modal, PspModalScope *scope)
{
    if (modal->tried_upgrade || !modal->gallery.count) return false;
    modal->tried_upgrade = true;
    PspImagePanel *p = &modal->panel;
    ImageResource replacement = {0};
    TilefinchImagePreview src;
    if (!tilefinch_view_image_preview(app->browser->view, &modal->gallery, p->index, &src)
        || src.target.identity != modal->target.identity || src.target.source != modal->target.source
        || !psp_image_refine_preview(app->browser->budget, &src, &replacement, poll_upgrade, scope))
        return false;
    modal->upgrade = replacement.pixels;
    p->rgba = replacement.pixels;
    p->width = replacement.width;
    p->height = replacement.height;
    return true;
}

/* False closes this modal only. The underlying page receives no presses,
   even from the frame on which Circle dismissed it. */
static bool viewer_step(PspApp *app, PspAppFrameState *frame,
    ImageModal *modal, PspModalScope *scope, bool *redraw, PspImageChoice *deferred)
{
    PspImagePanel *p = &modal->panel;
    PspUiInput input = scope->input;
    if (p->qr) {
        if (input.pressed & (PSP_UI_BUTTON_CANCEL | PSP_UI_BUTTON_CONFIRM)) {
            release_qr(app->browser->budget, p);
            *redraw = true;
        }
    } else if (p->menu) {
        PspImageChoice choice = psp_image_menu_input(p, input.pressed);
        *redraw = input.pressed != 0;
        if (choice == PSP_IMAGE_MENU_CLOSE) return false;
        if (choice == PSP_IMAGE_MENU_SAVE || choice == PSP_IMAGE_MENU_TAB) {
            *deferred = choice;
            return false;
        }
        if (choice == PSP_IMAGE_MENU_QR || choice == PSP_IMAGE_MENU_COPY)
            psp_app_image_action(app, frame, p, choice, &modal->target);
    } else {
        switch (psp_image_view_input(&p->view, input)) {
        case PSP_IMAGE_CLOSE: return false;
        case PSP_IMAGE_OPTIONS:
            p->menu = true;
            p->selected = 0;
            break;
        case PSP_IMAGE_PREVIOUS:
            if (p->index) select_image(app, modal, p->index - 1u);
            break;
        case PSP_IMAGE_NEXT:
            if (p->index + 1u < p->count) select_image(app, modal, p->index + 1u);
            break;
        case PSP_IMAGE_IDLE:
            /* Always present the preview before attempting a better decode.
               An input edge wins over starting optional decoder work. */
            *redraw = !input.pressed && upgrade_image(app, modal, scope);
            return true;
        case PSP_IMAGE_REDRAW: break;
        }
        *redraw = true;
    }
    return true;
}

static bool read_local(PspApp *app, ImageModal *modal, PspModalScope *scope, const char *path)
{
    TilefinchImageLimits limits = tilefinch_view_image_limits(app->browser->view);
    ImageResource image;
    if (!psp_image_read(app->browser->budget, path, limits.encoded, limits.decoded,
                        &image, poll_file, scope))
        return false;
    modal->upgrade = image.pixels;
    modal->panel.viewing = true;
    modal->panel.count = 1;
    modal->panel.rgba = image.pixels;
    modal->panel.width = image.width;
    modal->panel.height = image.height;
    return psp_image_view_init(&modal->panel.view, image.source_width, image.source_height);
}

static bool run_modal(PspApp *app, PspAppFrameState *frame, ImageModal *modal,
                      const char *path)
{
    PspUiState *base = &app->process->presentation.ui;
    modal->ui = *base;
    modal->ui.screen = PSP_UI_SCREEN_IMAGE;
    modal->ui.image_panel = &modal->panel;
    modal->ui.chrome_visible = false;
    modal->ui.toast_frames = 0;
    PspModalScope scope;
    if (!psp_modal_begin(&scope, app->interactive, base, app->views->frame, false))
        return !psp_modal_active();
    PspImageChoice deferred = PSP_IMAGE_MENU_NONE;
    uint64_t active = scope.opened_us;
    bool redraw = true;
    bool handled = true;
    if (psp_modal_sample(&scope, false)) {
        bool ready = !path || read_local(app, modal, &scope, path);
        /* Cancel handles the Library command, not a failed file open. */
        handled = ready || scope.interrupted || (scope.pending & PSP_UI_BUTTON_CANCEL);
        while (ready && !scope.interrupted && psp_modal_active()) {
            if (redraw && !psp_present_internal(scope.frame, &modal->ui, false)) break;
            if (!psp_modal_wait(&scope, NULL)) break;
            if (!viewer_step(app, frame, modal, &scope, &redraw, &deferred)) break;
            if (scope.input.pressed || redraw) active = scope.sampled_us;
            if (scope.sampled_us - active >= 1800000000u) break;
        }
    }
    release_qr(app->browser->budget, &modal->panel);
    image_resource_free_decoded(app->browser->budget, modal->upgrade);
    (void) psp_modal_finish(&scope, true, false);
    if (deferred != PSP_IMAGE_MENU_NONE && psp_modal_active())
        psp_app_image_action(app, frame, &modal->panel, deferred, &modal->target);
    return handled;
}

bool psp_app_image_file(PspApp *app, const char *path)
{
    if (!path || !app->views->frame) return false;
    Budget *budget = app->browser->budget;
    ImageModal *modal = budget_calloc_category(budget, BUDGET_CATEGORY_RENDER,
                                               1, sizeof(*modal));
    if (!modal) return false;
    bool handled = run_modal(app, NULL, modal, path);
    budget_free(budget, modal);
    return handled;
}

void psp_app_image_open_page(PspApp *app, PspAppFrameState *frame,
                             const TilefinchContextTarget *image, bool menu)
{
    Budget *budget = app->browser->budget;
    ImageModal *modal = budget_calloc_category(budget, BUDGET_CATEGORY_RENDER,
                                               1, sizeof(*modal));
    if (!modal) {
        psp_ui_show_status(&app->process->presentation.ui, "PAGE RAN OUT OF MEMORY", 180);
        return;
    }
    if (tilefinch_view_image_gallery(app->browser->view, image, &modal->gallery)) {
        select_image(app, modal, modal->gallery.index);
        modal->panel.menu = menu;
        if (modal->panel.rgba) (void) run_modal(app, frame, modal, NULL);
    }
    budget_free(budget, modal);
}

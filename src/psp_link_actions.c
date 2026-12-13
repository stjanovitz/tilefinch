#include "tilefinch/psp_link_actions.h"

#include "tilefinch/psp_tabs.h"
#include "tilefinch/omnibox.h"
#include "tilefinch/ui_language.h"
#include "tilefinch/url.h"
#include "qrcodegen.h"
#include <string.h>

bool psp_link_supported(const char *url)
{
    return tilefinch_address_actions(TILEFINCH_LINK, url) != 0;
}

bool psp_link_target(TilefinchView *page, const PspUiState *ui,
                     bool focused, char url[TILEFINCH_URL_CAPACITY])
{
    if (!psp_tabs_document_visible(ui)) return false;
    TilefinchContextTarget target;
    return tilefinch_view_address_target(page, focused ? TILEFINCH_LINK : TILEFINCH_PAGE,
                                         false, 0, 0, &target)
        && (tilefinch_view_context_url(page, &target, url, TILEFINCH_URL_CAPACITY, NULL)
            & (focused ? TILEFINCH_ACTION_BOOKMARK : TILEFINCH_ACTION_SHARE));
}

void psp_link_sync_focus(PspUiState *ui, TilefinchView *page,
                         const TilefinchPageSnapshot *view, uint64_t document_id)
{
    /* Resolve on a new focus, not on each paint. The hold itself checks
       the live target again before dispatching any action. */
    if (!ui->link_hint || !view->focus_is_link || view->loading
        || ui->screen != PSP_UI_SCREEN_PAGE || ui->captive_portal_active
        || ui->page_gamepad_capture || ui->page_fullscreen) {
        ui->focus_link_actions = false;
    } else if (!ui->focus_label_valid || ui->focus_navigation_generation != document_id
               || ui->focus_target_serial != view->focus_serial) {
        char url[TILEFINCH_URL_CAPACITY];
        ui->focus_link_actions = psp_link_target(page, ui, true, url);
    }
    const char *label = ui->focus_link_actions && !view->focus_label[0]
        ? tilefinch_ui_logical_text("Open") : view->focus_label;
    (void)psp_ui_set_focus_target_label(ui, label, document_id, view->focus_serial);
}

bool psp_link_copy(Budget *budget, char **clipboard, const char *url)
{
    return psp_link_supported(url) && psp_text_copy(budget, clipboard, url);
}

bool psp_text_copy(Budget *budget, char **clipboard, const char *text)
{
    if (!budget || !clipboard || !text || !text[0]) return false;
    size_t length = strnlen(text, PSP_UI_TEXT_ENTRY_CAPACITY + 1u);
    if (length > PSP_UI_TEXT_ENTRY_CAPACITY) return false;
    char *copy = budget_malloc_category(budget, BUDGET_CATEGORY_SESSION, length + 1u);
    if (copy == NULL) return false;
    memcpy(copy, text, length + 1u);
    budget_free(budget, *clipboard);
    *clipboard = copy;
    return true;
}

PspSelectionResult psp_selection_input(TilefinchView *view, uint32_t pressed)
{
    const TilefinchSelection *s = tilefinch_view_selection(view, NULL);
    if ((pressed & (PSP_UI_BUTTON_CANCEL | PSP_UI_BUTTON_MENU))
        || !s) return PSP_SELECTION_CANCEL;
    TilefinchSelectionMove move;
    if (pressed & PSP_UI_BUTTON_CONFIRM) {
        if (s->extending) return s->limit ? PSP_SELECTION_IDLE : PSP_SELECTION_COPY;
        move = TILEFINCH_SET_ANCHOR;
    } else if (pressed & PSP_UI_BUTTON_RELOAD) {
        return s->limit ? PSP_SELECTION_IDLE : PSP_SELECTION_ACTIONS;
    } else if (pressed & PSP_UI_BUTTON_LEFT) move = TILEFINCH_PREVIOUS_WORD;
    else if (pressed & PSP_UI_BUTTON_RIGHT) move = TILEFINCH_NEXT_WORD;
    else if (pressed & PSP_UI_BUTTON_UP) move = TILEFINCH_PREVIOUS_LINE;
    else if (pressed & PSP_UI_BUTTON_DOWN) move = TILEFINCH_NEXT_LINE;
    else if (pressed & PSP_UI_BUTTON_PAGE_UP) move = TILEFINCH_PREVIOUS_CLUSTER;
    else if (pressed & PSP_UI_BUTTON_PAGE_DOWN) move = TILEFINCH_NEXT_CLUSTER;
    else return PSP_SELECTION_IDLE;
    return tilefinch_view_selection_move(view, move)
        ? PSP_SELECTION_DRAW : PSP_SELECTION_CANCEL;
}

static void choice(PspContextMenu *m, PspContextChoice action, const char *label)
{
    if (m->count >= sizeof(m->labels) / sizeof(m->labels[0])) return;
    m->actions[m->count] = action;
    m->labels[m->count++] = label;
}

void psp_context_link(PspContextMenu *m, const char *url, unsigned allowed, bool image)
{
    *m = (PspContextMenu){.title = "Links", .address = url};
    if (image) choice(m, PSP_CONTEXT_VIEW, "View image");
    if (allowed & TILEFINCH_ACTION_TAB) {
        choice(m, PSP_CONTEXT_TAB, "Open link in new tab");
        choice(m, PSP_CONTEXT_BACKGROUND, "Open in background");
    }
    if (allowed & TILEFINCH_ACTION_BOOKMARK) choice(m, PSP_CONTEXT_BOOKMARK, "Bookmark link");
    if (allowed & TILEFINCH_ACTION_COPY) choice(m, PSP_CONTEXT_COPY, "Copy link");
    if (allowed & TILEFINCH_ACTION_SHARE) choice(m, PSP_CONTEXT_QR, "Link QR");
    if (allowed & TILEFINCH_ACTION_SAVE) choice(m, PSP_CONTEXT_DOWNLOAD, "Download link");
}

void psp_context_field(PspContextMenu *m, bool can_paste)
{
    *m = (PspContextMenu){.title = "Text field"};
    choice(m, PSP_CONTEXT_EDIT, "Edit");
    if (can_paste) choice(m, PSP_CONTEXT_PASTE, "Append clipboard text");
}

void psp_context_selection(PspContextMenu *m, const char *text)
{
    *m = (PspContextMenu){.title = "Selected text", .preview = text};
    choice(m, PSP_CONTEXT_SEARCH, "Search the web");
    choice(m, PSP_CONTEXT_WIKIPEDIA, "Search Wikipedia");
    choice(m, PSP_CONTEXT_YOUTUBE, "Search YouTube");
    if (strlen(text) <= TILEFINCH_FIND_QUERY_LIMIT) choice(m, PSP_CONTEXT_FIND, "Find in page");
    if (psp_link_supported(text)) choice(m, PSP_CONTEXT_OPEN, "Open address");
}

PspContextChoice psp_context_input(PspContextMenu *m, uint32_t pressed)
{
    if (!m || !m->count || m->selected >= m->count
        || (pressed & (PSP_UI_BUTTON_CANCEL | PSP_UI_BUTTON_MENU))) return PSP_CONTEXT_CANCEL;
    if (pressed & PSP_UI_BUTTON_UP) m->selected = m->selected ? m->selected - 1 : m->count - 1;
    else if (pressed & PSP_UI_BUTTON_DOWN) m->selected = (m->selected + 1) % m->count;
    else if (pressed & PSP_UI_BUTTON_CONFIRM) return m->actions[m->selected];
    return PSP_CONTEXT_WAIT;
}

bool psp_selection_destination(PspContextChoice action, const char *text,
    BrowserSearchEngine provider, const char *custom, char *url, size_t capacity)
{
    if (!text || !*text || !url || !capacity) return false;
    if (action == PSP_CONTEXT_OPEN) {
        if (!psp_link_supported(text) || strlen(text) >= capacity) return false;
        memcpy(url, text, strlen(text) + 1);
        return true;
    }
    BrowserQuickSearch quick = action == PSP_CONTEXT_SEARCH ? QUICK_SEARCH_DEFAULT
        : action == PSP_CONTEXT_YOUTUBE ? QUICK_SEARCH_PROVIDER
        : action == PSP_CONTEXT_WIKIPEDIA ? QUICK_SEARCH_WIKIPEDIA : QUICK_SEARCH_OFF;
    return quick && browser_omnibox_resolve_entry(text, quick, provider, custom, url, capacity);
}

PspUiShareQr *psp_link_qr_create(Budget *budget, const char *url, bool link)
{
    TilefinchUrl parsed;
    PspUiShareQr *view;
    if (!psp_link_supported(url) || !tilefinch_url_parse(url, &parsed) || parsed.host_length >= sizeof(view->host))
        return NULL;
    /* One offline symbol, byte mode. The largest scannable version still
       has two physical pixels/module and a four-module quiet zone. Never
       shorten a URL, split it across codes, or send it to a QR service. */
    const size_t bytes = qrcodegen_BUFFER_LEN_FOR_VERSION(TILEFINCH_DIAGNOSTIC_QR_VERSION);
    if (parsed.length > bytes) return NULL;
    view = budget_malloc_category(
        budget, BUDGET_CATEGORY_SESSION, sizeof(*view) + bytes);
    if (view == NULL) return NULL;
    uint8_t *scratch = budget_malloc_category(budget, BUDGET_CATEGORY_SESSION, bytes);
    uint8_t *qr = (uint8_t *) (view + 1);
    if (scratch != NULL) memcpy(scratch, url, parsed.length);
    bool encoded = scratch != NULL && qrcodegen_encodeBinary(
        scratch, parsed.length, qr, qrcodegen_Ecc_LOW, qrcodegen_VERSION_MIN,
        TILEFINCH_DIAGNOSTIC_QR_VERSION, qrcodegen_Mask_AUTO, true);
    budget_free(budget, scratch);
    if (!encoded) {
        budget_free(budget, view);
        return NULL;
    }
    view->modules = qr + 1;
    view->module_count = (unsigned) qrcodegen_getSize(qr);
    view->link = link;
    view->from_page = false;
    memcpy(view->host, url + parsed.host_offset, parsed.host_length);
    view->host[parsed.host_length] = '\0';
    return view;
}

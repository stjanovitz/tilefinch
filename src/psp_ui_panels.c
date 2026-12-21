/*
 * The overlay panels (menus, page tools, dialogs, Options and its
 * sub-screens, offers), the toasts, and the compositor that lays the
 * chrome over a page or a native surface.
 */
#include "psp_ui_internal.h"

static const char *ui_option_group_at(size_t group)
{
    static const char *groups[] = {
        "Appearance", "Browsing & input", "Video",
        "Privacy & security", "Device & storage", "Updates",
        "Advanced & experimental"
    };
    return tilefinch_ui_text(groups[group < UI_SETTINGS_GROUP_COUNT ? group : 0u]);
}

static const char *ui_option_description(UiOptionId option)
{
    return psp_ui_option_desc(option)->description;
}

const char *psp_ui_search_engine_name(BrowserSearchEngine engine)
{
    switch (engine) {
        case BROWSER_SEARCH_BING: return "Bing";
        case BROWSER_SEARCH_DUCKDUCKGO: return "DuckDuckGo Lite";
        case BROWSER_SEARCH_CUSTOM: return "Custom";
        case BROWSER_SEARCH_GOOGLE:
        default: return "Google";
    }
}

static const char *ui_chrome_theme_name(BrowserChromeTheme theme)
{
    switch (theme) {
        case BROWSER_CHROME_THEME_FINCH: return tilefinch_ui_text("Midnight");
        case BROWSER_CHROME_THEME_OCEAN: return tilefinch_ui_text("Cobalt");
        case BROWSER_CHROME_THEME_PLUM: return tilefinch_ui_text("Slate");
        case BROWSER_CHROME_THEME_EMBER: return tilefinch_ui_text("Ember");
        case BROWSER_CHROME_THEME_LIGHT: return tilefinch_ui_text("Daylight");
        /* A theme file's own name is shown as written. */
        case BROWSER_CHROME_THEME_CUSTOM:
            return psp_ui_theme_custom_label();
        default: return tilefinch_ui_text("Midnight");
    }
}

/*
 * Motion is offsets read out of small precomputed tables, never computed per
 * frame and never floating point. Each table is indexed by frames remaining,
 * so the last entry is always zero and the panel lands exactly where the
 * static layout puts it.
 */
static const uint8_t ui_panel_rise[PSP_THEME_MOTION_PANEL_FRAMES + 1] = {
    0, 1, 3, 5, 8, 12, 16, 21, 26
};

/* A 26px side entrance read as a flash on the 480px panel.  Nested screens
 * now travel far enough to make direction unmistakable, while root panels
 * retain the restrained vertical rise above.  Both tables have the same
 * eight-frame, integer-only budget. */
static const uint8_t ui_panel_slide[PSP_THEME_MOTION_PANEL_FRAMES + 1] = {
    0, 2, 6, 12, 21, 32, 45, 59, 72
};

static const uint8_t ui_toast_rise[PSP_THEME_MOTION_TOAST_FRAMES + 1] = {
    0, 1, 3, 5, 8, 11
};

static int ui_overlay_slide(const PspUiState *ui)
{
    if (ui == NULL) return 0;
    unsigned frames = ui->overlay_animation_frames;
    if (frames > PSP_THEME_MOTION_PANEL_FRAMES)
        frames = PSP_THEME_MOTION_PANEL_FRAMES;
    return (int) (ui != NULL && ui->overlay_motion != 0u
        ? ui_panel_slide[frames] : ui_panel_rise[frames]);
}

static void ui_apply_overlay_motion(const PspUiState *ui, UiRect *rect)
{
    if (rect == NULL) return;
    int offset = ui_overlay_slide(ui);
    if (ui != NULL && ui->overlay_motion == 1u)
        rect->x += offset;
    else if (ui != NULL && ui->overlay_motion == 2u)
        rect->x -= offset;
    else
        rect->y += offset;
}

/* Keep the repeated panel setup out of each painter. Offsets belong to the
   caller: differing separator and hint positions are intentional. */
static TILEFINCH_OUT_OF_LINE void draw_panel_furniture(
    uint16_t *pixels, int width, int height, int stride, UiRect box,
    int separator_offset, int hint_bottom_offset)
{
    psp_ui_draw_panel_shell(pixels, width, height, stride, box);
    psp_ui_draw_panel_rule(pixels, width, height, stride, box,
                    box.y + separator_offset);
    psp_ui_draw_panel_hint_bar(pixels, width, height, stride, box,
                        box.y + box.height - hint_bottom_offset);
}

/* A file name where a catalog label would stand: compact chrome when it is
   too wide at the larger scale, as for psp_ui_draw_fitted_ui_text. */
static int draw_fitted_file_name(
    uint16_t *pixels, int width, int height, int stride, int x, int y,
    const char *name, int right, uint16_t color, int scale, bool bold)
{
    if (scale > 1
        && psp_ui_chrome_text_width_bytes(name, strlen(name), scale, bold) > right - x)
        scale = 1;
    return psp_ui_draw_file_name_text(pixels, width, height, stride, x, y, name,
                               right, color, scale, bold);
}

static void draw_ui_label_value(
    uint16_t *pixels, int width, int height, int stride, int left, int right,
    int y, const char *label, const char *value, uint16_t ink,
    uint16_t value_ink, int scale)
{
    const int gap = 10;
    size_t label_bytes = strlen(label), value_bytes = strlen(value);
    int label_width = psp_ui_chrome_text_width_bytes(label, label_bytes, scale, false);
    int value_width = psp_ui_chrome_text_width_bytes(value, value_bytes, scale, true);
    if (scale > 1 && label_width + value_width + gap > right - left) {
        scale = 1;
        value_width = psp_ui_chrome_text_width_bytes(value, value_bytes, scale, true);
    }
    int value_left = right - value_width;
    psp_ui_draw_fitted_ui_text(pixels, width, height, stride, left, y, label,
        value_left - gap, ink, scale, false);
    psp_ui_draw_fitted_ui_text(pixels, width, height, stride, value_left, y, value,
        right, value_ink, scale, true);
}

static void draw_ui_settings_heading(
    uint16_t *pixels, int width, int height, int stride, UiRect box,
    const char *category, uint16_t text, uint16_t accent)
{
    /* The hint row starts here. A pack's descent must rise above it, which
       the text path does at the bottom of the surface it is given. */
    int bottom = box.y + 31 < height ? box.y + 31 : height;
    const char *settings = tilefinch_ui_text("Settings");
    int left = box.x + 16, right = box.x + box.width - 16;
    int scale = 2;
    if (psp_ui_chrome_text_width_bytes(settings, strlen(settings), scale, true)
        + psp_ui_chrome_text_width_bytes(category, strlen(category), scale, true)
        + 24 > right - left) scale = 1;
    if (scale == 1
        && psp_ui_chrome_text_width_bytes(settings, strlen(settings), scale, true)
            + psp_ui_chrome_text_width_bytes(category, strlen(category), scale, true)
            + 24 > right - left) {
        /* Two compact lines fit above the existing hint/rule. Do not truncate
           the category just because the translated parent title is wider. */
        psp_ui_draw_fitted_ui_text(pixels, width, bottom, stride, left,
            box.y + 4, settings, right, text, 1, true);
        psp_ui_draw_fitted_ui_text(pixels, width, bottom, stride, left,
            box.y + 18, category, right, accent, 1, true);
        return;
    }
    int end = psp_ui_draw_fitted_ui_text(pixels, width, bottom, stride, left,
        box.y + 14, settings, right, text, scale, true);
    end = psp_ui_draw_fitted_ui_text(pixels, width, bottom, stride, end + 8,
        box.y + 14, ">", right, accent, scale, true);
    psp_ui_draw_fitted_ui_text(pixels, width, bottom, stride, end + 8,
        box.y + 14, category, right, accent, scale, true);
}

static const char *const ui_site_storage_states[4] = {
    "Ask", "Memory Stick", "RAM only", "This session"
};

static TILEFINCH_OUT_OF_LINE void draw_menu(
                      const PspUiState *ui, uint16_t *pixels, int width,
                      int height, int stride, uint16_t panel,
                      uint16_t accent, uint16_t text, uint16_t muted)
{
    static const char *items[PSP_UI_MENU_ITEM_COUNT] = {
        "Home", "Tabs", "Page tools", "Library", "Settings",
        "Help & diagnostics", "Exit to XMB"
    };
    /* Chrome menu text is always 15px (scale 2): it names browser controls,
       not page content, so it must not shrink with the page-zoom setting.
       The panel then matches the options/tabs overlays' top and height for a
       steady frame when switching between them; only its width stays
       narrower and centred, which is deliberate. */
    const int scale = 2;
    const int row_spacing = 23;
    const int row_height = 21;
    UiRect shadow = { 58, 10, width - 116, 252 };
    ui_apply_overlay_motion(ui, &shadow);
    (void) panel;
    draw_panel_furniture(pixels, width, height, stride, shadow, 40, 18);
    psp_ui_draw_text_bold(pixels, width, height, stride,
                   shadow.x + 16, shadow.y + 14,
                   "Tilefinch", 24, text, scale);
    size_t first = 0;
    size_t end = first + UI_MENU_VISIBLE_ROWS;
    if (end > PSP_UI_MENU_ITEM_COUNT) end = PSP_UI_MENU_ITEM_COUNT;
    for (size_t at = first; at < end; at++) {
        int row_y = shadow.y + 52 + (int) (at - first) * row_spacing;
        if (at == ui->menu_selection) {
            psp_ui_fill_round_rect(pixels, width, height, stride,
                            (UiRect) { shadow.x + 8, row_y - 4,
                                       shadow.width - 16, row_height },
                            PSP_THEME_RADIUS_ROW, accent, 4);
        }
        bool exit_armed = at == UI_MENU_ROW_EXIT
            && ui->data_clear_confirmation == UI_MENU_EXIT_CONFIRMATION;
        psp_ui_draw_fitted_ui_text(
                  pixels, width, height, stride, shadow.x + 18, row_y,
                  tilefinch_ui_text(exit_armed ? "Press X again to exit" : items[at]),
                  shadow.x + shadow.width - 32,
                  at == ui->menu_selection
                      ? PSP_THEME_ON_ACCENT
                      : (at == PSP_UI_MENU_ITEM_COUNT - 1
                             ? PSP_THEME_TEXT_MUTED : PSP_THEME_TEXT_BODY),
                  scale, false);
        if (at >= UI_MENU_ROW_TABS && at <= UI_MENU_ROW_HELP)
            psp_ui_draw_chevron(
                pixels, width, height, stride,
                shadow.x + shadow.width - 20, row_y + 4, 1,
                at == ui->menu_selection ? PSP_THEME_ON_ACCENT : accent);
    }
    psp_ui_draw_fitted_ui_text(pixels, width, height, stride, shadow.x + 16,
              shadow.y + shadow.height - 18,
              tilefinch_ui_text("X Open   O Back   Start Address"),
              shadow.x + shadow.width - 12,
              muted, scale, false);
}

static void draw_routed_list(
    const PspUiState *ui, uint16_t *pixels, int width, int height,
    int stride, const char *title, const char *context,
    const char *const *labels, const char *const *values,
    size_t count, size_t selection, uint16_t accent, uint16_t text,
    uint16_t muted)
{
    /* Keep the long link actions legible beside the list's scroll gutter,
       including the Download row directly above Share. */
    int inset = ui->screen == PSP_UI_SCREEN_IMAGE ? 20
        : ui->screen == PSP_UI_SCREEN_PAGE_TOOLS || ui->screen == PSP_UI_SCREEN_SHARE
            || ui->screen == PSP_UI_SCREEN_CONTEXT
        ? 36 : 58;
    UiRect box = {inset, 10, width - 2 * inset, 252};
    ui_apply_overlay_motion(ui, &box);
    draw_panel_furniture(pixels, width, height, stride, box, 45, 20);
    int title_right = box.x + box.width - 16;
    if (context && (ui->screen == PSP_UI_SCREEN_IMAGE
                    || ui->screen == PSP_UI_SCREEN_PAGE_TOOLS)) {
        /* Image and outline positions are numbers, not URLs. Host fitting
           stops at the slash in a position such as 2/6. */
        int left = title_right - psp_ui_chrome_text_width_bytes(context, strlen(context), 1, true);
        if (left < box.x + box.width / 2) left = box.x + box.width / 2;
        psp_ui_draw_fitted_ui_text(pixels, width, height, stride, left, box.y + 15,
                            context, title_right, accent, 1, true);
        title_right = left - 10;
    } else if (context != NULL && context[0] != '\0') {
        /* The context is the page's site: right-aligned in the title row's
           right half, and shortened at its start so its end shows. */
        char shown[UI_HOST_SHOWN_BYTES];
        int room = title_right - (box.x + box.width / 2);
        UiHostFit fit = {room, 1, true, sizeof(shown)};
        int shown_width = psp_ui_host_fit_text(context, &fit, shown);
        if (shown_width < 0) {
            copy_string(shown, sizeof(shown), "...");
            shown_width = room;
        }
        int context_left = title_right - shown_width;
        psp_ui_draw_text_with_font(pixels, width, height, stride, context_left,
            box.y + 15, shown, sizeof(shown),
            title_right + 3 * psp_ui_ellipsis_advance(1, true, NULL), accent, 1,
            NULL, true);
        title_right = context_left - 10;
    }
    psp_ui_draw_fitted_ui_text(pixels, width, height, stride,
        box.x + 16, box.y + 14, tilefinch_ui_text(title),
        title_right, text, 2, true);
    /* Seven 24px rows fit above the fixed hint bar. Longer routed lists are
       selection-windowed; drawing an eighth physical row would overlap the
       bottom hint and make its action label unreadable. */
    size_t visible = count < UI_ROUTED_LIST_VISIBLE_ROWS
        ? count : UI_ROUTED_LIST_VISIBLE_ROWS;
    size_t first = 0u;
    if (count > visible) {
        if (selection >= count) first = count - visible;
        else if (selection >= visible) first = selection - visible + 1u;
    }
    size_t end = first + visible;
    /* A list longer than the window gives up a narrow right gutter for its
       arrows, as the Settings lists do. */
    bool scrolls = count > visible;
    int value_right = box.x + box.width - (scrolls ? 40 : 18);
    int pill_width = box.width - (scrolls ? 42 : 20);
    int rows_y = box.y + 57;
    if (ui->screen == PSP_UI_SCREEN_CONTEXT && ui->context_menu
        && ui->context_menu->preview && count < UI_ROUTED_LIST_VISIBLE_ROWS) {
        /* A selection is page content, not a URL or a translation key. */
        psp_ui_draw_page_text(pixels, width, height, stride, box.x + 18, rows_y,
            ui->context_menu->preview, PSP_UI_TEXT_ENTRY_CAPACITY,
            value_right, muted, 1, NULL, false);
        rows_y += 24;
    }
    for (size_t at = first; at < end; at++) {
        int row_y = rows_y + (int) (at - first) * 24;
        bool selected = at == selection;
        if (selected)
            psp_ui_fill_round_rect(
                pixels, width, height, stride,
                (UiRect) {box.x + 10, row_y - 5, pill_width, 22},
                PSP_THEME_RADIUS_ROW, accent, 4);
        if (!labels) {
            /* Article titles are content, never keys in the UI catalog. */
            const PageOutline *list = psp_ui_section_list(ui);
            const PageHeading *row = &list->rows[at];
            int x = box.x + 18 + ((int)row->level - 1) * 10;
            if (ui->history_open) {
                if (at == list->current)
                    psp_ui_draw_chevron(pixels, width, height, stride, x, row_y + 4, 1,
                                 selected ? PSP_THEME_ON_ACCENT : accent);
                x += 16;
            }
            psp_ui_draw_fitted_ui_text(pixels, width, height, stride, x, row_y,
                row->text, value_right, selected ? PSP_THEME_ON_ACCENT : text, 2, false);
            continue;
        }
        draw_ui_label_value(
            pixels, width, height, stride, box.x + 18, value_right, row_y,
            tilefinch_ui_text(labels[at]),
            values != NULL && values[at] != NULL ? tilefinch_ui_text(values[at]) : "",
            selected ? PSP_THEME_ON_ACCENT : PSP_THEME_TEXT_BODY,
            selected ? PSP_THEME_ON_ACCENT : accent, 2);
    }
    if (first != 0)
        psp_ui_draw_vertical_chevron(pixels, width, height, stride,
                              box.x + box.width - 17, box.y + 60, -1,
                              muted, 3);
    if (end < count)
        psp_ui_draw_vertical_chevron(
            pixels, width, height, stride, box.x + box.width - 17,
            box.y + 60 + ((int) visible - 1) * 24, 1, muted, 3);
    psp_ui_draw_fitted_ui_text(
        pixels, width, height, stride, box.x + 16,
        box.y + box.height - 20, tilefinch_ui_text(ui->screen == PSP_UI_SCREEN_CONTEXT
            ? "X Select   O Back" : "X Open or toggle   O Back"),
        box.x + box.width - 14, muted, 2, false);
}

static const char *const feed_modes[] = {"Show", "Automatic", "Off", "Default"};
static const char *const image_modes[] = {"Automatic", "On demand", "Default"};

static TILEFINCH_OUT_OF_LINE void draw_page_tools(
    const PspUiState *ui, uint16_t *pixels, int width, int height,
    int stride, uint16_t accent, uint16_t text, uint16_t muted)
{
    const PageOutline *list = psp_ui_section_list(ui);
    if (list) {
        char position[32];
        snprintf(position, sizeof(position), "%u/%u%s", ui->outline_selection + 1u,
                 list->count, list->partial ? "+" : "");
        draw_routed_list(ui, pixels, width, height, stride,
            ui->history_open ? "Back / Forward" : "Page outline",
            position, NULL, NULL, list->count, ui->outline_selection,
            accent, text, muted);
        return;
    }
    static const char *const row_labels[UI_PAGE_TOOLS_ROW_LIMIT] = {
        "Find in page", "Reader mode", "Basic view",
        "Add/remove bookmark", "Save article", "Save screenshot",
        "Site information", "Install offline app", "Download focused link",
        "Share & links", "Continue to YouTube", "Stop microphone", "Try full page"
    };
    const char *row_values[UI_PAGE_TOOLS_ROW_LIMIT] = {
        ">", ui->reader_mode ? "On" : "Off",
        ui->basic_mode ? "On" : "Off", NULL, NULL, NULL, ">", NULL, ">", ">", ">",
        NULL, NULL
    };
    /* Rows in display order (psp_ui_page_tools_row): the optional ones
       appear only while they apply. */
    const char *labels[UI_PAGE_TOOLS_ROW_LIMIT];
    const char *values[UI_PAGE_TOOLS_ROW_LIMIT];
    char resume[8], progress[8] = "";
    snprintf(resume, sizeof(resume), "%u%%", (unsigned)ui->resume_percent);
    if (ui->maximum_scroll_y > 0 && !ui->loading)
        snprintf(progress, sizeof(progress), "%u%%",
                 (unsigned)((int64_t)ui->scroll_y * 100 / ui->maximum_scroll_y));
    for (size_t row = 0; row < psp_ui_page_tools_count(ui); row++) {
        size_t at = psp_ui_page_tools_row(ui, row);
        if (at == UI_PAGE_TOOLS_ROW_HISTORY || at == UI_PAGE_TOOLS_ROW_RESUME) {
            labels[row] = at == UI_PAGE_TOOLS_ROW_HISTORY ? "Back / Forward" : "Resume reading";
            values[row] = at == UI_PAGE_TOOLS_ROW_HISTORY ? ">" : resume;
        } else if (at == UI_PAGE_TOOLS_ROW_OUTLINE || at == UI_PAGE_TOOLS_ROW_IMAGES) {
            labels[row] = at == UI_PAGE_TOOLS_ROW_OUTLINE ? "Page outline" : "Load images";
            values[row] = ">";
        } else if (at >= UI_PAGE_TOOLS_ROW_FEED) {
            labels[row] = ui->feed_original ? "Try full page" : "RSS / Atom";
            values[row] = ui->feed_count > 1 && ui->page_tools && ui->page_tools->feeds
                ? ui->page_tools->feeds->label[at - UI_PAGE_TOOLS_ROW_FEED] : ">";
        } else {
            labels[row] = row_labels[at];
            values[row] = row_values[at];
        }
    }
    draw_routed_list(
        ui, pixels, width, height, stride, "Page tools", progress[0] ? progress : NULL,
        labels, values, psp_ui_page_tools_count(ui), ui->menu_selection,
        accent, text, muted);
}

static TILEFINCH_OUT_OF_LINE void draw_share_menu(
    const PspUiState *ui, uint16_t *pixels, int width, int height,
    int stride, uint16_t accent, uint16_t text, uint16_t muted)
{
    const char *labels[UI_SHARE_ITEM_COUNT];
    for (unsigned i = 0; i < UI_SHARE_ITEM_COUNT; ++i) labels[i] = psp_share_items[i].label;
    draw_routed_list(ui, pixels, width, height, stride, "Share & links", NULL,
                     labels, NULL, UI_SHARE_ITEM_COUNT, ui->menu_selection,
                     accent, text, muted);
}

static TILEFINCH_OUT_OF_LINE void draw_site_controls(
    const PspUiState *ui, uint16_t *pixels, int width, int height,
    int stride, uint16_t accent, uint16_t text, uint16_t muted)
{
    static const char *const labels[UI_SITE_CONTROLS_ITEM_COUNT] = {
        "JavaScript", "Content blocking", "Cookie notices",
        "Always Reader", "Third-party cookies", "Mixed HTTP (session)",
        "Unencrypted audio", "Microphone", "Site storage", "RSS / Atom",
        "Page images", "Blocked here"
    };
    static const char *const audio_answers[3] = {"Ask", "Allow", "Block"};
    char domain[64], detail[64];
    psp_ui_url_presentation(ui, domain, sizeof(domain), detail, sizeof(detail));
    bool blocker_available = ui->content_blocker_mode != CONTENT_BLOCKER_OFF
        && psp_ui_content_blocker_site_available(ui);
    /* The requests the blocker refused while this page loaded (the
       count the page legend shows as "B12"); no URLs are kept. */
    char blocked[12];
    snprintf(blocked, sizeof(blocked), "%u",
             (unsigned) ui->page_requests_blocked);
    const char *values[UI_SITE_CONTROLS_ITEM_COUNT] = {
        !ui->javascript_enabled ? "Global off"
            : (ui->site_javascript_enabled ? "On" : "Off"),
        !blocker_available ? "N/A"
            : (ui->content_blocker_site_allowed ? "Off" : "On"),
        !psp_ui_content_blocker_site_available(ui) ? "N/A"
            : (ui->cookie_banner_hidden ? "Hidden" : "Shown"),
        ui->reader_site_always ? "On" : "Off",
        ui->third_party_cookie_site_allowed ? "Allow" : "Block",
        ui->mixed_content_site_allowed ? "Allow" : "Block",
        audio_answers[ui->insecure_audio_site_answer % 3u],
        /* MediaCapturePermission order is Ask, Allow, Block too. */
        audio_answers[ui->microphone_site_answer % 3u],
        ui_site_storage_states[ui->site_storage_state],
        psp_ui_content_blocker_site_available(ui) ? feed_modes[ui->feed_site] : "N/A",
        psp_ui_content_blocker_site_available(ui) ? image_modes[ui->image_site % 3] : "N/A",
        psp_ui_content_blocker_site_available(ui) ? blocked : "N/A"
    };
    draw_routed_list(
        ui, pixels, width, height, stride, "Permissions & controls", domain,
        labels, values, UI_SITE_CONTROLS_ITEM_COUNT,
        ui->menu_selection, accent, text, muted);
}

static TILEFINCH_OUT_OF_LINE void draw_help(
    const PspUiState *ui, uint16_t *pixels, int width, int height,
    int stride, uint16_t accent, uint16_t text, uint16_t muted)
{
    static const char *const labels[UI_HELP_ITEM_COUNT] = {
        "Check Wi-Fi sign-in", "Diagnostic QR", "Last error summary",
        "Controls guide", "Version & system", "Licences"
    };
    static const char *const values[UI_HELP_ITEM_COUNT] = {
        ">", ">", ">", ">", ">", ">"
    };
    draw_routed_list(
        ui, pixels, width, height, stride, "Help & diagnostics", NULL,
        labels, values, UI_HELP_ITEM_COUNT, ui->menu_selection,
        accent, text, muted);
}

/* Where the site's storage is kept, in the words the Site data & storage
   list uses for it (psp_app_storage.c): "Memory Stick", "This session",
   "RAM only", or "RAM", which is the same in every language. A
   this-session grant reads "Memory Stick (This session)" where the row has
   room for it. */
static const char *ui_site_information_place(const PspUiState *ui,
                                             bool compact, char *out,
                                             size_t capacity)
{
    switch (ui->site_storage_state) {
    case 1u: return tilefinch_ui_text("Memory Stick");
    case 2u: return tilefinch_ui_text("RAM only");
    case 3u: {
        if (compact) return tilefinch_ui_text("This session");
        const char *pieces[] = {tilefinch_ui_text("Memory Stick"), " (",
                                tilefinch_ui_text("This session"), ")"};
        return psp_ui_join_reading_order(out, capacity, pieces, 4u);
    }
    default: return "RAM";
    }
}

/* "Cookies: 3  |  Storage: 12  |  1400 KB", in reading order. The site
   name, TLS version and certificate issuer come from the page and stay as
   sent. */
static void ui_site_information_data(const PspUiState *ui, char *out,
                                     size_t capacity)
{
    char cookies[12], storage[12], size[16];
    snprintf(cookies, sizeof(cookies), "%u", (unsigned) ui->site_cookie_count);
    snprintf(storage, sizeof(storage), "%u",
             (unsigned) ui->site_storage_count);
    snprintf(size, sizeof(size), "%u KB",
             (unsigned) ((ui->site_data_bytes + 1023u) / 1024u));
    const char *pieces[] = {
        tilefinch_ui_text("Cookies:"), " ", cookies, "  |  ",
        tilefinch_ui_text("Storage:"), " ", storage, "  |  ", size
    };
    psp_ui_join_reading_order(out, capacity, pieces, 9u);
}

static TILEFINCH_OUT_OF_LINE void draw_page_information(
    const PspUiState *ui, uint16_t *pixels, int width, int height,
    int stride, uint16_t accent, uint16_t text, uint16_t muted)
{
    UiRect box = {42, 12, width - 84, 248};
    ui_apply_overlay_motion(ui, &box);
    draw_panel_furniture(pixels, width, height, stride, box, 40, 20);
    int left = box.x + 16, right = box.x + box.width - 16;
    psp_ui_draw_fitted_ui_text(pixels, width, height, stride, left, box.y + 14,
                        tilefinch_ui_text("Site information"), right, text,
                        2, true);
    char domain[64], detail[128];
    char connection[TILEFINCH_UI_TRANSLATION_VALUE_BYTES + 24u];
    char data[2u * TILEFINCH_UI_TRANSLATION_VALUE_BYTES + 48u];
    char session_place[2u * TILEFINCH_UI_TRANSLATION_VALUE_BYTES + 4u];
    psp_ui_url_presentation(ui, domain, sizeof(domain), detail, sizeof(detail));
    bool tls_verified = ui->secure
        && ui->site_tls_verify_result_available
        && ui->site_tls_verify_result == 0;
    bool custom_roots = ui->secure && ui->custom_ca_bundle_active;
    const char *connection_pieces[] = {
        tilefinch_ui_text(tls_verified
            ? (custom_roots ? "Custom root CAs" : "Secure")
            : (ui->secure && !ui->site_tls_verify_result_available
                   ? "TLS status unavailable"
                   : (ui->secure ? "Certificate warning" : "Not secure"))),
        "  |  ", ui->site_tls_version
    };
    psp_ui_join_reading_order(connection, sizeof(connection),
                              connection_pieces, 3u);
    ui_site_information_data(ui, data, sizeof(data));
    psp_ui_draw_host_text(pixels, width, height, stride,
                   left, box.y + 49, domain, right, accent, 2, true);
    psp_ui_draw_fitted_ui_text(pixels, width, height, stride, left, box.y + 72,
        connection, right,
        (tls_verified && !custom_roots) ? PSP_THEME_TEXT_BODY : PSP_THEME_WARN,
        1, false);
    /* The issuer is the server's own text, page text; only the placeholder
       for its absence is the catalog's. */
    const char *issuer = ui->site_tls_issuer;
    if (strcmp(issuer, tilefinch_ui_text("Certificate issuer unavailable")) == 0
        || strcmp(issuer, tilefinch_ui_text("No TLS certificate")) == 0)
        psp_ui_draw_text_with_font(pixels, width, height, stride,
            left, box.y + 89, issuer, 54, right, muted, 1, NULL, false);
    else
        psp_ui_draw_page_text(pixels, width, height, stride, left, box.y + 89,
            issuer, 54, right, muted, 1, NULL, false);
    psp_ui_draw_fitted_ui_text(pixels, width, height, stride, left, box.y + 107,
        data, right, muted, 1, false);
    static const char *const site_info_actions[UI_SITE_INFO_ACTION_COUNT] = {
        "Permissions & controls", "Site storage",
        "Clear data for this site", "Reset permissions"
    };
    for (size_t at = 0; at < UI_SITE_INFO_ACTION_COUNT; at++) {
        UiRect row = {box.x + 12, box.y + 124 + (int) at * 24,
                      box.width - 24, 22};
        bool selected = ui->menu_selection == at;
        bool confirm = selected
            && ui->data_clear_confirmation == (uint8_t) (at + 1u);
        bool child = at <= UI_SITE_INFO_ROW_SITE_STORAGE && !confirm;
        if (selected)
            psp_ui_fill_round_rect(pixels, width, height, stride, row,
                            PSP_THEME_RADIUS_ROW,
                            PSP_THEME_SURFACE_FOCUS, 4);
        /* Clear data and Reset permissions destroy what the site kept or
           was granted; they read as danger focused or not, and armed. */
        bool destructive = at > UI_SITE_INFO_ROW_SITE_STORAGE;
        uint16_t ink = destructive ? PSP_THEME_DANGER
            : (selected ? text : PSP_THEME_TEXT_BODY);
        const char *label = tilefinch_ui_text(
            confirm ? "Press X again to confirm" : site_info_actions[at]);
        int label_right = row.x + row.width - (child ? 22 : 8);
        if (at == UI_SITE_INFO_ROW_SITE_STORAGE) {
            /* Where its storage is kept, right-aligned before the arrow. */
            int place_right = row.x + row.width - 26;
            int room = place_right - 10 - (row.x + 8)
                - psp_ui_chrome_text_width_bytes(label, strlen(label), 1, false);
            const char *place = ui_site_information_place(
                ui, false, session_place, sizeof(session_place));
            int place_width = psp_ui_chrome_text_width_bytes(
                place, strlen(place), 1, false);
            if (place_width > room) {
                place = ui_site_information_place(
                    ui, true, session_place, sizeof(session_place));
                place_width = psp_ui_chrome_text_width_bytes(
                    place, strlen(place), 1, false);
            }
            psp_ui_draw_text_right_aligned(pixels, width, height, stride,
                place_right, row.y + 4, place,
                TILEFINCH_UI_TRANSLATION_BYTES, selected ? accent : muted,
                1, false);
            label_right = place_right - 10 - place_width;
        }
        psp_ui_draw_fitted_ui_text(pixels, width, height, stride,
            row.x + 8, row.y + 4, label, label_right, ink, 1, false);
        if (child)
            psp_ui_draw_text_right_aligned(
                pixels, width, height, stride,
                row.x + row.width - 8, row.y + 4, ">", 2,
                selected ? accent : muted, 1, true);
    }
    psp_ui_draw_fitted_ui_text(pixels, width, height, stride,
        left, box.y + box.height - 20,
        tilefinch_ui_text("X Open / confirm   O Back"),
        right, muted, 1, false);
}

/* Out of line: inlined, it grew the browser composite (a measured hot
   function) past its ceiling in validation builds. */
static TILEFINCH_OUT_OF_LINE void draw_file_download(
    const PspUiState *ui, uint16_t *pixels,
    int width, int height, int stride, uint16_t accent, uint16_t text, uint16_t muted)
{
    const PspUiFileDownloadPreview *view = ui->download_preview;
    if (view == NULL) return;
    UiRect box = {42, 22, width - 84, 228};
    ui_apply_overlay_motion(ui, &box);
    draw_panel_furniture(pixels, width, height, stride, box, 40, 20);
    int left = box.x + 16, right = box.x + box.width - 16;
    psp_ui_draw_fitted_ui_text(pixels, width, height, stride, left, box.y + 14,
        tilefinch_ui_text("Save file?"), right, text, 2, true);
    draw_fitted_file_name(pixels, width, height, stride, left, box.y + 54,
        view->name, right, accent, 2, true);
    psp_ui_draw_host_text(pixels, width, height, stride, left, box.y + 82,
        view->origin, right, muted, 1, false);
    static const char *const notes[] = {
        "Save to the Memory Stick.", "The server may change the filename.",
        "Files are not installed or run.", "The link is kept for retry."
    };
    for (size_t i = 0; i < sizeof(notes) / sizeof(notes[0]); i++)
        psp_ui_draw_fitted_ui_text(pixels, width, height, stride, left, box.y + 110 + (int)i * 20,
            tilefinch_ui_text(notes[i]), right, muted, 1, false);
    psp_ui_draw_fitted_ui_text(pixels, width, height, stride, left, box.y + box.height - 20,
        tilefinch_ui_text("X Save   O Cancel"), right, muted, 1, false);
}

static void draw_zip_install(const PspUiState *ui, uint16_t *pixels,
    int width, int height, int stride, uint16_t accent, uint16_t text, uint16_t muted)
{
    const ZipInstallPreview *view = ui->zip_install_preview;
    if (view == NULL) return;
    UiRect box = {42, 16, width - 84, 240};
    ui_apply_overlay_motion(ui, &box);
    draw_panel_furniture(pixels, width, height, stride, box, 40, 20);
    int left = box.x + 16, right = box.x + box.width - 16;
    psp_ui_draw_fitted_ui_text(pixels, width, height, stride, left, box.y + 14,
        tilefinch_ui_text(view->removing ? "Remove homebrew?" : "Install homebrew?"), right, text, 2, true);
    /* The app's title and where it goes are file names, page text. */
    draw_fitted_file_name(pixels, width, height, stride, left, box.y + 54,
        view->title[0] ? view->title : view->name, right, accent, 2, true);
    psp_ui_draw_file_name_text(pixels, width, height, stride, left, box.y + 82,
        view->destination, right, muted, 1, false);
    char counts[320], number[12], size[24];
    snprintf(number, sizeof(number), "%u", (unsigned) view->files);
    snprintf(size, sizeof(size), "%lu KB",
        (unsigned long) ((view->unpacked_bytes + 1023u) / 1024u));
    const char *files[] = {number, " ", tilefinch_ui_text("files"), " | ", size};
    psp_ui_draw_fitted_ui_text(pixels, width, height, stride, left, box.y + 106,
        psp_ui_join_reading_order(counts, sizeof(counts), files, 5u), right,
        muted, 1, false);
    if (!view->removing) {
        snprintf(number, sizeof(number), "%u", (unsigned) view->skipped_files);
        const char *extras[] = {number, " ", tilefinch_ui_text("extras kept in ZIP")};
        psp_ui_draw_fitted_ui_text(pixels, width, height, stride, left, box.y + 124,
            psp_ui_join_reading_order(counts, sizeof(counts), extras, 3u),
            right, muted, 1, false);
    }
    static const char *const notes[] = {
        "Only install software you trust.", "Existing folders are not replaced.",
        "The ZIP is kept. Nothing runs automatically."
    };
    /* Removal states what it deletes in the danger color. */
    for (size_t i = 0; i < sizeof(notes) / sizeof(notes[0]); i++)
        psp_ui_draw_fitted_ui_text(pixels, width, height, stride, left, box.y + 146 + (int)i * 20,
            tilefinch_ui_text(view->removing ? (i == 0 ? "The whole app folder will be deleted." : i == 1
                ? "Saved data inside it will also be deleted." : "Downloaded ZIP files are kept.") : notes[i]), right,
            view->removing && i < 2u ? PSP_THEME_DANGER : muted, 1, false);
    psp_ui_draw_fitted_ui_text(pixels, width, height, stride, left, box.y + box.height - 20,
        tilefinch_ui_text(view->removing ? "X Remove   O Cancel" : "X Install   O Cancel"), right, muted, 1, false);
}

/*
 * A page's alert(), confirm() or prompt(). Deliberately not the panel
 * family: square corners, no shadow, no accent and no hint band, so page
 * text never wears the look of Tilefinch's own questions. The real address
 * bar stays above it, and the requesting host is named under a catalog
 * label rather than built into a sentence. Page text is wrapped here and
 * cut with an ellipsis; it arrives plain and bounded.
 */
enum {
    UI_PAGE_DIALOG_LINE = 16,
    UI_PAGE_DIALOG_LINE_BYTES = PAGE_DIALOG_MESSAGE_BYTES
};

/* One display line from TEXT: the whole words that fit MAXIMUM pixels (a
   longer word breaks between glyphs). Returns its byte length; *next is
   where the following line starts. */
static size_t ui_page_dialog_line(const char *text, size_t length,
                                  int maximum, int scale, size_t *next)
{
    size_t at = 0, space = SIZE_MAX;
    int used_width = 0;
    while (at < length) {
        if (text[at] == '\n') {
            *next = at + 1u;
            return at;
        }
        unsigned codepoint = 0;
        size_t used = psp_ui_text_next_glyph(text + at, length - at, &codepoint,
                                         NULL);
        if (used == 0 || used > length - at) break;
        int advance = psp_ui_chrome_glyph_advance(codepoint, scale, false);
        if (used_width + advance > maximum && at != 0) {
            if (codepoint == ' ') {
                *next = at + 1u;
                return at;
            }
            if (space != SIZE_MAX) {
                *next = space + 1u;
                return space;
            }
            *next = at;
            return at;
        }
        if (codepoint == ' ') space = at;
        used_width += advance;
        at += used;
    }
    *next = length;
    return length;
}

/* The chrome faces have no U+2026; the painter's own ellipsis is three
   dots, the same three bytes wide in UTF-8, so the swap is in place. */
static void ui_page_dialog_dots(char *text)
{
    for (char *at = text; (at = strstr(at, "\xe2\x80\xa6")) != NULL; at += 3)
        memcpy(at, "...", 3);
}

static void ui_page_dialog_outline(uint16_t *pixels, int width, int height,
                                   int stride, UiRect box, uint16_t color)
{
    psp_ui_fill_rect(pixels, width, height, stride,
              (UiRect) {box.x, box.y, box.width, 1}, color, 4);
    psp_ui_fill_rect(pixels, width, height, stride,
              (UiRect) {box.x, box.y + box.height - 1, box.width, 1}, color, 4);
    psp_ui_fill_rect(pixels, width, height, stride,
              (UiRect) {box.x, box.y, 1, box.height}, color, 4);
    psp_ui_fill_rect(pixels, width, height, stride,
              (UiRect) {box.x + box.width - 1, box.y, 1, box.height}, color, 4);
}

static TILEFINCH_OUT_OF_LINE void draw_page_dialog(
    const PspUiState *ui, uint16_t *pixels, int width, int height,
    int stride, uint16_t text, uint16_t muted)
{
    const PspUiPageDialogView *view = ui->page_dialog;
    if (view == NULL) return;
    UiRect box = {32, UI_TOP_HEIGHT + 6, width - 64,
                  height - UI_TOP_HEIGHT - 12};
    psp_ui_fill_rect(pixels, width, height, stride, box, PSP_THEME_PANEL, 4);
    ui_page_dialog_outline(pixels, width, height, stride, box, muted);
    int left = box.x + 12, right = box.x + box.width - 12;
    int y = box.y + 7;
    psp_ui_draw_fitted_ui_text(pixels, width, height, stride, left, y,
        view->browser_draft ? "Tilefinch" : tilefinch_ui_text("Page message"), right, muted, 1, false);
    y += UI_PAGE_DIALOG_LINE;
    /* The host keeps its right end, where the registrable name is:
       "...pay.example.com", never "pay.example.com.attacker...". */
    if (view->host != NULL && view->host[0] != '\0')
        psp_ui_draw_host_text(pixels, width, height, stride, left, y, view->host,
                       right, text, 1, true);
    y += UI_PAGE_DIALOG_LINE + 2;
    psp_ui_fill_rect(pixels, width, height, stride,
              (UiRect) {box.x + 1, y, box.width - 2, 1}, muted, 2);
    y += 6;

    bool prompt = view->kind == PAGE_DIALOG_PROMPT;
    int hints = view->browser_draft ? 1 : view->offer_suppress ? 3 : 2;
    int hint_top = box.y + box.height - 6 - hints * UI_PAGE_DIALOG_LINE;
    int message_bottom = hint_top - 4 - (prompt ? 24 : 0);
    const char *message = view->message != NULL ? view->message : "";
    size_t length = strlen(message), at = 0;
    char line[UI_PAGE_DIALOG_LINE_BYTES + 4];
    /* Bounded by the box: at most one pass per display row. */
    while (at < length && y + UI_PAGE_DIALOG_LINE <= message_bottom) {
        size_t next = at;
        size_t bytes = ui_page_dialog_line(message + at, length - at,
                                           right - left, 1, &next);
        if (bytes > UI_PAGE_DIALOG_LINE_BYTES) bytes = UI_PAGE_DIALOG_LINE_BYTES;
        memcpy(line, message + at, bytes);
        line[bytes] = '\0';
        at += next == 0 ? 1u : next;
        /* More text than room: the last row says so. */
        if (y + 2 * UI_PAGE_DIALOG_LINE > message_bottom && at < length)
            memcpy(line + bytes, "...", 4);
        ui_page_dialog_dots(line);
        int row_left = left, row_right = right;
        int row_width = psp_ui_chrome_text_width_bytes(line, strlen(line), 1, false);
        /* A row that fits (every row psp_ui_page_dialog_prepare cut, in
           either direction, whatever the first paragraph's) is drawn whole:
           without the ellipsis allowance the painter cut its last glyphs,
           for a right-to-left row the start of the sentence. A right-to-left
           dialog ends each such row at the box edge. */
        if (row_width <= right - left) {
            if (view->right_to_left) row_left = right - row_width;
            row_right = right + 3 * psp_ui_ellipsis_advance(1, false, NULL);
        }
        psp_ui_draw_text_with_font(pixels, width, height, stride, row_left, y, line,
            sizeof(line), row_right, text, 1, NULL, false);
        y += UI_PAGE_DIALOG_LINE;
    }
    if (prompt) {
        UiRect field = {left, message_bottom + 2, right - left, 20};
        psp_ui_fill_rect(pixels, width, height, stride, field, PSP_THEME_SURFACE, 4);
        ui_page_dialog_outline(pixels, width, height, stride, field, muted);
        if (view->value != NULL && view->value[0] != '\0') {
            snprintf(line, sizeof(line), "%s", view->value);
            ui_page_dialog_dots(line);
            /* A prepared answer is cut to the field already; one that fits
               is drawn whole, as the message rows are. */
            int value_right = field.x + field.width - 5;
            if (psp_ui_chrome_text_width_bytes(line, strlen(line), 1, false)
                    <= value_right - (field.x + 5))
                value_right += 3 * psp_ui_ellipsis_advance(1, false, NULL);
            psp_ui_draw_text_with_font(pixels, width, height, stride, field.x + 5,
                field.y + 4, line, PAGE_DIALOG_PROMPT_BYTES,
                value_right, text, 1, NULL, false);
        }
    }
    const char *primary = view->browser_draft ? "X Leave without saving   O Stay"
        : view->kind == PAGE_DIALOG_ALERT ? "X OK"
        : prompt ? "X Edit   START OK   O Cancel" : "X OK   O Cancel";
    int hint_y = hint_top;
    psp_ui_draw_fitted_ui_text(pixels, width, height, stride, left, hint_y,
        tilefinch_ui_text(primary), right, muted, 1, false);
    if (view->browser_draft) return;
    hint_y += UI_PAGE_DIALOG_LINE;
    psp_ui_draw_fitted_ui_text(pixels, width, height, stride, left, hint_y,
        tilefinch_ui_text("Triangle Leave page"), right, muted, 1, false);
    hint_y += UI_PAGE_DIALOG_LINE;
    if (view->offer_suppress)
        psp_ui_draw_fitted_ui_text(pixels, width, height, stride, left, hint_y,
            tilefinch_ui_text("Square Don't let this page show dialogs"),
            right, muted, 1, false);
}

/*
 * The browser's microphone question. Tilefinch's own panel, attached under
 * the real address bar (the modal forces it visible), naming the top-level
 * host from the URL: a page cannot draw over it, change its words, or
 * answer it, since the modal loop owns the pad while it shows.
 */
static TILEFINCH_OUT_OF_LINE void draw_microphone_prompt(
    const PspUiState *ui, uint16_t *pixels, int width, int height,
    int stride, uint16_t accent, uint16_t text, uint16_t muted)
{
    const PspUiMicrophonePromptView *view = ui->microphone_prompt;
    if (view == NULL) return;
    UiRect box = {36, UI_TOP_HEIGHT + 4, width - 72, 216};
    draw_panel_furniture(pixels, width, height, stride, box, 38, 24);
    int left = box.x + 14, right = box.x + box.width - 14;
    psp_ui_draw_fitted_ui_text(pixels, width, height, stride, left, box.y + 11,
        tilefinch_ui_text("Use your microphone?"), right, text, 2, true);
    /* The host keeps its right end, where the registrable name is. */
    psp_ui_draw_host_text(pixels, width, height, stride, left, box.y + 46,
                   view->host != NULL && view->host[0] != '\0'
                       ? view->host : "?",
                   right, accent, 2, false);
    /* A delegated frame asks in the top-level site's name: the decision
       and the host shown are that site's. */
    psp_ui_draw_fitted_ui_text(pixels, width, height, stride, left, box.y + 72,
        tilefinch_ui_text("This site wants to hear you."),
        right, PSP_THEME_TEXT_BODY, 1, false);
    psp_ui_draw_fitted_ui_text(pixels, width, height, stride, left, box.y + 88,
        tilefinch_ui_text("A red microphone shows while it listens."),
        right, muted, 1, false);
    static const char *const rows[MEDIA_CAPTURE_PROMPT_ROW_COUNT] = {
        "Allow this time", "Always allow on this site", "Block"
    };
    int row_y = box.y + 108;
    for (unsigned at = 0; at < MEDIA_CAPTURE_PROMPT_ROW_COUNT; at++) {
        bool disabled = at == 1u && !view->can_remember;
        UiRect row = {box.x + 8, row_y, box.width - 16, 24};
        if (at == view->selection && !disabled) {
            psp_ui_fill_round_rect(pixels, width, height, stride, row,
                            PSP_THEME_RADIUS_ROW, PSP_THEME_SURFACE_FOCUS, 4);
            psp_ui_fill_rect(pixels, width, height, stride,
                      (UiRect) {row.x, row.y + 4, 3, row.height - 8},
                      accent, 4);
        }
        /* A full site list cannot remember: the row shows, faint, and
           the selection steps over it. */
        psp_ui_draw_fitted_ui_text(pixels, width, height, stride, left, row_y + 5,
            tilefinch_ui_text(rows[at]),
            right, disabled ? PSP_THEME_TEXT_FAINT : text, 1,
            at == view->selection);
        row_y += 26;
    }
    psp_ui_draw_fitted_ui_text(pixels, width, height, stride, left,
        box.y + box.height - 18,
        tilefinch_ui_text("X OK   O Cancel"), right, muted, 1, false);
}

/* The "microphone on" mark: a red pill with a microphone, drawn last over
   everything, under the address bar when it shows and at the top edge
   otherwise. Drawn from primitives, in no language. */
void psp_ui_draw_microphone_indicator(uint16_t *pixels, int width,
                                      int height, int stride,
                                      bool below_chrome)
{
    if (pixels == NULL || width < 40 || height < 40) return;
    const uint16_t red = rgb565(214, 32, 40);
    const uint16_t white = rgb565(255, 255, 255);
    int w = 30, h = 20;
    int x = width - w - 6, y = below_chrome ? UI_TOP_HEIGHT + 4 : 4;
    psp_ui_fill_round_rect(pixels, width, height, stride,
                    (UiRect) {x - 1, y - 1, w + 2, h + 2}, 10, white, 4);
    psp_ui_fill_round_rect(pixels, width, height, stride, (UiRect) {x, y, w, h}, 9,
                    red, 4);
    int cx = x + w / 2;
    /* Capsule, cradle, stem and foot. */
    psp_ui_fill_round_rect(pixels, width, height, stride,
                    (UiRect) {cx - 3, y + 3, 7, 9}, 3, white, 4);
    psp_ui_fill_rect(pixels, width, height, stride,
              (UiRect) {cx - 6, y + 7, 2, 4}, white, 4);
    psp_ui_fill_rect(pixels, width, height, stride,
              (UiRect) {cx + 5, y + 7, 2, 4}, white, 4);
    psp_ui_fill_rect(pixels, width, height, stride,
              (UiRect) {cx - 5, y + 11, 2, 2}, white, 4);
    psp_ui_fill_rect(pixels, width, height, stride,
              (UiRect) {cx + 4, y + 11, 2, 2}, white, 4);
    psp_ui_fill_rect(pixels, width, height, stride,
              (UiRect) {cx - 3, y + 13, 7, 1}, white, 4);
    psp_ui_fill_rect(pixels, width, height, stride,
              (UiRect) {cx, y + 14, 1, 2}, white, 4);
    psp_ui_fill_rect(pixels, width, height, stride,
              (UiRect) {cx - 3, y + 16, 7, 1}, white, 4);
}

static TILEFINCH_OUT_OF_LINE void draw_offline_app_preview(
    const PspUiState *ui, uint16_t *pixels, int width, int height,
    int stride, uint16_t accent, uint16_t text, uint16_t muted)
{
    const PspUiOfflineAppPreview *preview = ui->offline_app_preview;
    UiRect box = {42, 12, width - 84, 248};
    ui_apply_overlay_motion(ui, &box);
    draw_panel_furniture(pixels, width, height, stride, box, 40, 20);
    static const char *const operations[] = {
        "Install offline app", "Update offline app", "Reinstall offline app",
        "Recompile offline app"
    };
    static const char *const modes[] = {
        "Browser", "Minimal UI", "Standalone", "Fullscreen"
    };
    unsigned operation = preview == NULL
            || preview->operation > PSP_UI_OFFLINE_APP_RECOMPILE
        ? 0u : preview->operation;
    bool recompile = operation == PSP_UI_OFFLINE_APP_RECOMPILE;
    unsigned mode = preview == NULL || preview->display_mode >= 4u
        ? 0u : preview->display_mode;
    psp_ui_draw_text_bold(pixels, width, height, stride, box.x + 16, box.y + 14,
                   operations[operation], 36, text, 2);
    if (preview == NULL) return;
    /* The app's name is the page's own text. */
    psp_ui_draw_page_text(pixels, width, height, stride, box.x + 16, box.y + 54,
                   preview->name, 48, box.x + box.width - 16, accent, 2,
                   NULL, true);
    char size_line[64], resource_line[72], mode_line[48];
    uint64_t kib = (preview->estimated_bytes + 1023u) / 1024u;
    const char *size_label = recompile ? "Saved size" : "Estimated size";
    if (kib < 1024u)
        snprintf(size_line, sizeof(size_line), "%s: %llu KB", size_label,
                 (unsigned long long) kib);
    else
        snprintf(size_line, sizeof(size_line), "%s: %llu.%01llu MB",
                 size_label, (unsigned long long) (kib / 1024u),
                 (unsigned long long) ((kib % 1024u) * 10u / 1024u));
    if (recompile)
        snprintf(resource_line, sizeof(resource_line),
                 "%u scripts to recompile",
                 (unsigned) preview->captured_resources);
    else
        snprintf(resource_line, sizeof(resource_line),
                 "%u captured  |  %u unavailable",
                 (unsigned) preview->captured_resources,
                 (unsigned) preview->unavailable_resources);
    snprintf(mode_line, sizeof(mode_line), "Display: %s", modes[mode]);
    psp_ui_draw_text(pixels, width, height, stride,
              box.x + 16, box.y + 84, size_line, 54,
              PSP_THEME_TEXT_BODY, 1);
    psp_ui_draw_text(pixels, width, height, stride,
              box.x + 16, box.y + 106, resource_line, 60,
              preview->unavailable_resources == 0 ? muted : PSP_THEME_WARN, 1);
    psp_ui_draw_text(pixels, width, height, stride,
              box.x + 16, box.y + 128, mode_line, 40, muted, 1);
    if (preview->theme_color_valid) {
        uint16_t swatch = rgb565(
            (preview->theme_color >> 16) & 0xffu,
            (preview->theme_color >> 8) & 0xffu,
            preview->theme_color & 0xffu);
        /* A 1 px muted ring keeps a theme color close to the panel's own
           (a dark app on a dark theme) from vanishing into the sheet. */
        psp_ui_fill_round_rect(
            pixels, width, height, stride,
            (UiRect) {box.x + 15, box.y + 150, 26, 16},
            PSP_THEME_RADIUS_CHIP + 1, muted, 4);
        psp_ui_fill_round_rect(
            pixels, width, height, stride,
            (UiRect) {box.x + 16, box.y + 151, 24, 14},
            PSP_THEME_RADIUS_CHIP, swatch, 4);
        psp_ui_draw_text(pixels, width, height, stride,
                  box.x + 48, box.y + 152, "App theme color", 30, muted, 1);
    }
    psp_ui_draw_text_with_font(
        pixels, width, height, stride,
        box.x + 16, box.y + 177,
        recompile
            ? "Saved by an older browser. Recompiling now avoids a slow "
              "first start."
            : preview->unavailable_resources == 0
            ? "Only already-loaded same-origin resources are included."
            : "Unavailable resources may still need a network connection.",
        64, box.x + box.width - 16, muted, 1, NULL, false);
    psp_ui_draw_fitted_ui_text(pixels, width, height, stride,
              box.x + 16, box.y + box.height - 20,
              recompile ? "X Recompile   Square Open anyway   O Back"
                        : tilefinch_ui_text("X Confirm   O Back"),
              box.x + box.width - 16, muted, 1, false);
}

static const char *ui_tls_guidance_text(unsigned guidance)
{
    switch ((TilefinchTlsGuidance) guidance) {
        case TILEFINCH_TLS_GUIDANCE_TIME:
            return tilefinch_ui_text(
                "Make sure date/time in XMB Settings is correct");
        case TILEFINCH_TLS_GUIDANCE_UNTRUSTED:
            return tilefinch_ui_text("Try another Wi-Fi or update Tilefinch");
        case TILEFINCH_TLS_GUIDANCE_REDIRECTED:
            return tilefinch_ui_text(
                "Secure connection was redirected. Try another Wi-Fi network");
        case TILEFINCH_TLS_GUIDANCE_UNSUPPORTED:
            return tilefinch_ui_text(
                "Secure connection unsupported. Update Tilefinch");
        case TILEFINCH_TLS_GUIDANCE_DETAILS:
            return tilefinch_ui_text("Open Help & diagnostics for details");
        default:
            return "";
    }
}

const char *psp_ui_failure_headline(unsigned diagnostic_code)
{
    switch ((TilefinchDiagnosticCode) diagnostic_code) {
        case TILEFINCH_DIAGNOSTIC_ALLOCATION_FAILED:
            return "Not enough memory to open this page";
        case TILEFINCH_DIAGNOSTIC_LIMIT_REACHED:
            return "This page is too large for the PSP";
        case TILEFINCH_DIAGNOSTIC_TIMEOUT:
            return "The site took too long to answer";
        case TILEFINCH_DIAGNOSTIC_NETWORK_FAILED:
            return "Could not reach the site";
        case TILEFINCH_DIAGNOSTIC_PARSE_FAILED:
            return "The page could not be read";
        case TILEFINCH_DIAGNOSTIC_SCRIPT_FAILED:
            return "The page's scripts could not run";
        case TILEFINCH_DIAGNOSTIC_LAYOUT_FAILED:
        case TILEFINCH_DIAGNOSTIC_RENDER_FAILED:
            return "The page could not be drawn";
        default:
            return "Something went wrong opening this page";
    }
}

const char *psp_ui_failure_next_step(unsigned diagnostic_code)
{
    switch ((TilefinchDiagnosticCode) diagnostic_code) {
        case TILEFINCH_DIAGNOSTIC_ALLOCATION_FAILED:
            return "Basic view uses less memory";
        case TILEFINCH_DIAGNOSTIC_LIMIT_REACHED:
        case TILEFINCH_DIAGNOSTIC_PARSE_FAILED:
        case TILEFINCH_DIAGNOSTIC_LAYOUT_FAILED:
        case TILEFINCH_DIAGNOSTIC_RENDER_FAILED:
            return "Basic view may still show it";
        case TILEFINCH_DIAGNOSTIC_TIMEOUT:
            return "Retry, or try again later";
        case TILEFINCH_DIAGNOSTIC_NETWORK_FAILED:
            return "Check Wi-Fi, then Retry";
        case TILEFINCH_DIAGNOSTIC_SCRIPT_FAILED:
            return "Turning JavaScript off may help";
        default:
            return "Retry. Diagnostic QR has the details";
    }
}

static TILEFINCH_OUT_OF_LINE void draw_failure_recovery(
    const PspUiState *ui, uint16_t *pixels, int width, int height,
    int stride, uint16_t accent, uint16_t text, uint16_t muted)
{
    UiRect box = {38, 8, width - 76, 256};
    ui_apply_overlay_motion(ui, &box);
    draw_panel_furniture(pixels, width, height, stride, box, 40, 20);
    /* Titled like every other panel, in the theme's text: the fixed
       warning orange read as the retired Ember accent under every theme. */
    psp_ui_draw_text_bold(pixels, width, height, stride,
                   box.x + 15, box.y + 13,
                   ui->failure_recovery_heavy ? "Too heavy for the PSP"
                                              : "Page did not open", 34,
                   text, 2);
    /* A failed load's detail is two catalog lines, its headline and next
       step (psp_ui_failure_headline); any other detail is one line, as
       sent. */
    const char *second = strchr(ui->status, '\n');
    if (second != NULL) {
        char first[PSP_UI_STATUS_CAPACITY];
        size_t length = (size_t) (second - ui->status);
        memcpy(first, ui->status, length);
        first[length] = '\0';
        psp_ui_draw_fitted_ui_text(pixels, width, height, stride, box.x + 15,
            box.y + 48, tilefinch_ui_text(first), box.x + box.width - 15,
            text, 1, false);
        psp_ui_draw_fitted_ui_text(pixels, width, height, stride, box.x + 15,
            box.y + 64, tilefinch_ui_text(second + 1),
            box.x + box.width - 15, muted, 1, false);
    } else {
        psp_ui_draw_text_with_font(
            pixels, width, height, stride, box.x + 15, box.y + 48,
            ui->status, 64, box.x + box.width - 15, muted, 1, NULL, false);
    }
    bool clock_hint = second == NULL && ui->toast_kind == PSP_UI_TOAST_TLS
        && ui->toast_payload == TILEFINCH_TLS_GUIDANCE_TIME;
    if (clock_hint) {
        psp_ui_draw_text_with_font(
            pixels, width, height, stride, box.x + 15, box.y + 64,
            ui_tls_guidance_text(TILEFINCH_TLS_GUIDANCE_TIME), 64,
            box.x + box.width - 15, muted, 1, NULL, false);
    }
    const char *labels[10] = {0};
    size_t count = psp_ui_menu_failure_labels(ui, labels, 10u);
    int top = box.y + (clock_hint || second != NULL ? 86 : 70);
    /* Rows share the space between the detail and the hint bar. */
    int available = box.height - (top - box.y) - 22;
    int row_height = count > 6u ? 23 : 25;
    if (count != 0u && row_height * (int) count > available)
        row_height = available / (int) count;
    for (size_t at = 0; at < count; at++) {
        UiRect row = {box.x + 11, top + (int) at * row_height,
                      box.width - 22, row_height - 2};
        bool selected = ui->menu_selection == at;
        /* The chosen action wears the accent pill, as in the menus. */
        if (selected)
            psp_ui_fill_round_rect(pixels, width, height, stride, row,
                            PSP_THEME_RADIUS_ROW, accent, 4);
        psp_ui_draw_text(pixels, width, height, stride, row.x + 8, row.y + 3,
                  labels[at], 48,
                  selected ? PSP_THEME_ON_ACCENT : PSP_THEME_TEXT_BODY, 1);
    }
    psp_ui_draw_fitted_ui_text(pixels, width, height, stride,
              box.x + 15, box.y + box.height - 20,
              tilefinch_ui_text("X Choose   O Return"),
              box.x + box.width - 15, muted, 1, false);
}

static TILEFINCH_OUT_OF_LINE void draw_help_detail(
    const PspUiState *ui, uint16_t *pixels, int width, int height,
    int stride, uint16_t accent, uint16_t text, uint16_t muted)
{
    UiRect box = {52, 24, width - 104, 224};
    ui_apply_overlay_motion(ui, &box);
    draw_panel_furniture(pixels, width, height, stride, box, 43, 20);
    const char *title;
    const char *lines[6] = {NULL, NULL, NULL, NULL, NULL, NULL};
    /* Each line is a whole catalog sentence. The version string, the
       screen size and clock, and "MIT" are the same in every language. */
    if (ui->menu_selection == 2u) {
        title = "Last error summary";
        lines[0] = tilefinch_ui_text("Included first in Diagnostic QR");
        lines[1] = tilefinch_ui_text(
            "Photograph every part to keep the full report.");
    } else if (ui->menu_selection == 3u) {
        title = "Controls guide";
        lines[0] = tilefinch_ui_text("Up/Down selects a menu item.");
        lines[1] = tilefinch_ui_text("X opens or toggles.  O goes back.");
        lines[2] = tilefinch_ui_text("Start opens Address.  Square reloads.");
        lines[3] = tilefinch_ui_text("Select: menu.  L/R: page/category.");
        lines[4] = tilefinch_ui_text("Analog moves the pointer or scrolls.");
        lines[5] = tilefinch_ui_text("Hold Start+Select for page controls.");
    } else if (ui->menu_selection == 4u) {
        title = "Version & system";
        lines[0] = "Tilefinch " TILEFINCH_VERSION_STRING;
        lines[1] = tilefinch_ui_text("Sony PSP release build");
        lines[2] = "480 x 272  |  333 MHz";
    } else {
        title = "Licences";
        lines[0] = "Tilefinch Community License 1.0";
        lines[1] = tilefinch_ui_text(
            "Third-party and font licences are included.");
        lines[2] = "fonts/NOTICES.txt";
    }
    psp_ui_draw_fitted_ui_text(pixels, width, height, stride,
                        box.x + 16, box.y + 14, tilefinch_ui_text(title),
                        box.x + box.width - 16, text, 2, true);
    for (size_t at = 0; at < 6u; at++) {
        if (lines[at] == NULL) continue;
        psp_ui_draw_fitted_ui_text(
            pixels, width, height, stride, box.x + 18,
            box.y + 61 + (int) at * 24, lines[at],
            box.x + box.width - 18,
            at == 0u ? accent : PSP_THEME_TEXT_BODY,
            at == 0u ? 2 : 1, false);
    }
    psp_ui_draw_fitted_ui_text(pixels, width, height, stride,
        box.x + 16, box.y + box.height - 20, tilefinch_ui_text("O Back"),
        box.x + box.width - 16, muted, 2, false);
}

static TILEFINCH_OUT_OF_LINE void draw_tabs(
                      const PspUiState *ui, uint16_t *pixels, int width,
                      int height, int stride, uint16_t panel,
                      uint16_t accent, uint16_t text, uint16_t muted)
{
    UiRect box = {52, 8, width - 104, 256};
    ui_apply_overlay_motion(ui, &box);
    (void) panel;
    draw_panel_furniture(pixels, width, height, stride, box, 40, 19);
    psp_ui_draw_text_bold(pixels, width, height, stride, box.x + 16, box.y + 13,
                   tilefinch_ui_text("Tabs"), 32, text, 2);

    size_t count = ui->tabs == NULL ? 1u : ui->tabs->count;
    if (count == 0 || count > PSP_UI_TAB_LIMIT) count = 1u;
    size_t rows = count
        + (ui->tabs != NULL && ui->tabs->can_create
               && count < PSP_UI_TAB_LIMIT ? 1u : 0u);
    for (size_t at = 0; at < rows; at++) {
        int y = box.y + 46 + (int) at * 34;
        bool selected = at == ui->tab_selection;
        if (selected) {
            psp_ui_fill_round_rect(
                pixels, width, height, stride,
                (UiRect) {box.x + 8, y - 3, box.width - 16, 33},
                PSP_THEME_RADIUS_ROW, accent, 4);
        }
        if (at < count) {
            bool active = ui->tabs != NULL
                && at == ui->tabs->active_index;
            char label[PSP_UI_TAB_TITLE_CAPACITY + 8];
            /* Titles are page text, laid out by their own direction, so
               a placeholder is the catalog's logical text. */
            const char *title = ui->tabs == NULL
                ? tilefinch_ui_logical_text("CURRENT PAGE")
                : ui->tabs->titles[at];
            bool hibernated = ui->tabs != NULL
                && (ui->tabs->hibernated_mask & (uint8_t) (1u << at)) != 0;
            snprintf(
                label, sizeof(label), "%s%s",
                title == NULL || title[0] == '\0'
                    ? tilefinch_ui_logical_text("Untitled") : title,
                hibernated ? " [Z]" : "");
            bool has_thumbnail = ui->tabs != NULL
                && (ui->tabs->thumbnail_valid_mask
                    & (uint8_t) (1u << at)) != 0;
            UiRect thumbnail_box = {
                box.x + 13, y - 2,
                PSP_UI_TAB_THUMBNAIL_WIDTH,
                PSP_UI_TAB_THUMBNAIL_HEIGHT
            };
            if (ui->tabs && (ui->tabs->queued_mask & (1u << at))) {
                /* Keep this visible even when the title is shortened. */
                psp_ui_fill_round_rect(pixels, width, height, stride, thumbnail_box,
                                PSP_THEME_RADIUS_ROW, PSP_THEME_SURFACE, 4);
                const char *badge = tilefinch_ui_text("New");
                int w = psp_ui_chrome_text_width_bytes(badge, strlen(badge), 1, true);
                int pad = w < thumbnail_box.width ? (thumbnail_box.width - w) / 2 : 0;
                psp_ui_draw_fitted_ui_text(pixels, width, height, stride,
                    thumbnail_box.x + pad, thumbnail_box.y + 11, badge,
                    thumbnail_box.x + thumbnail_box.width,
                    selected ? PSP_THEME_TEXT : accent, 1, true);
            } else if (has_thumbnail) {
                const uint16_t *thumbnail = ui->tabs->thumbnails[at];
                /* Copied, not drawn: placed by hand in a mirrored panel,
                   and the page's picture itself never turns. */
                UiRect placed = ui_mirrored(thumbnail_box);
                int left = placed.x < 0 ? 0 : placed.x;
                int top = placed.y < 0 ? 0 : placed.y;
                int right = placed.x + placed.width;
                int bottom = placed.y + placed.height;
                if (right > width) right = width;
                if (bottom > height) bottom = height;
                if (left < right && top < bottom) {
                    size_t source_x = (size_t) (left - placed.x);
                    size_t row_bytes = (size_t) (right - left)
                        * sizeof(uint16_t);
                    for (int destination_y = top;
                         destination_y < bottom; destination_y++) {
                        size_t source_y =
                            (size_t) (destination_y - thumbnail_box.y);
                        memcpy(
                            pixels + (size_t) destination_y * (size_t) stride
                                + (size_t) left,
                            thumbnail
                                + source_y * PSP_UI_TAB_THUMBNAIL_WIDTH
                                + source_x,
                            row_bytes);
                    }
                }
            } else {
                /*
                 * The placeholder is one letter, so it must be copied out
                 * rather than character-capped: capping a longer title
                 * trips the shared helper's ellipsis path, and with no
                 * maximum_x to stop them the three dots marched out of the
                 * box and landed on the domain line beside it.
                 */
                char initial[8] = "?";
                const char *source = title == NULL || title[0] == '\0'
                    ? "?" : title;
                unsigned codepoint = 0;
                size_t used = font_utf8_next(
                    source, strlen(source), &codepoint);
                if (used != 0 && used < sizeof(initial)) {
                    memcpy(initial, source, used);
                    initial[used] = '\0';
                }
                psp_ui_fill_round_rect(
                    pixels, width, height, stride, thumbnail_box,
                    PSP_THEME_RADIUS_ROW, PSP_THEME_SURFACE, 4);
                int initial_width = psp_ui_chrome_text_width_bytes(
                    initial, strlen(initial), 2, true);
                psp_ui_draw_text_bold(
                    pixels, width, height, stride,
                    thumbnail_box.x
                        + (PSP_UI_TAB_THUMBNAIL_WIDTH - initial_width) / 2,
                    thumbnail_box.y + 10, initial, 1,
                    selected ? PSP_THEME_TEXT : accent, 2);
            }
            if (active) {
                psp_ui_fill_rect(
                    pixels, width, height, stride,
                    (UiRect) {box.x + 9, y - 2, 3, 30},
                    selected ? PSP_THEME_ON_ACCENT : accent, 4);
            }
            psp_ui_draw_page_text(
                pixels, width, height, stride, box.x + 82, y + 3,
                label, 38, box.x + box.width - 14,
                selected ? PSP_THEME_ON_ACCENT : PSP_THEME_TEXT, 1, NULL,
                true);
            const char *domain = ui->tabs == NULL
                ? "" : ui->tabs->domains[at];
            psp_ui_draw_host_text(
                pixels, width, height, stride, box.x + 82, y + 16,
                domain, box.x + box.width - 14,
                /* Was a dark teal companion to the pre-ember accent; on an
                   ember selection fill it hue-clashed. The selected row now
                   uses the on-accent ink its title uses. */
                selected ? PSP_THEME_ON_ACCENT : muted, 1, false);
        } else {
            psp_ui_draw_text(
                pixels, width, height, stride, box.x + 22, y,
                "+  New tab", 12,
                selected ? PSP_THEME_ON_ACCENT : PSP_THEME_TEXT_BODY, 1);
        }
    }
    psp_ui_draw_fitted_ui_text(
        pixels, width, height, stride, box.x + 16,
        box.y + box.height - 19,
        count > 1u ? tilefinch_ui_text("X Open   Square Close   O Back")
                   : tilefinch_ui_text("X Open   O Back"),
        box.x + box.width - 12, muted, 1, false);
}

static TILEFINCH_OUT_OF_LINE void draw_options(
                      const PspUiState *ui, uint16_t *pixels, int width,
                         int height, int stride, uint16_t panel,
                         uint16_t accent, uint16_t text, uint16_t muted)
{
    UiRect box = {42, 17, width - 84, 238};
    ui_apply_overlay_motion(ui, &box);
    (void) panel;
    draw_panel_furniture(pixels, width, height, stride, box, 43, 20);
    psp_ui_draw_fitted_ui_text(pixels, width, height, stride, box.x + 16, box.y + 14,
        tilefinch_ui_text("Settings"), box.x + box.width - 16, text, 2, true);
    for (size_t at = 0; at < UI_SETTINGS_GROUP_COUNT; at++) {
        int row_y = box.y + 55 + (int) at * 24;
        bool selected = at == ui->options_group_selection;
        if (selected) {
            psp_ui_fill_round_rect(
                pixels, width, height, stride,
                (UiRect) {box.x + 10, row_y - 5, box.width - 20, 23},
                PSP_THEME_RADIUS_ROW, accent, 4);
        }
        psp_ui_draw_fitted_ui_text(
            pixels, width, height, stride, box.x + 20, row_y,
            ui_option_group_at(at), box.x + box.width - 42,
            selected ? PSP_THEME_ON_ACCENT : PSP_THEME_TEXT_BODY,
            2, false);
        psp_ui_draw_text_right_aligned(
            pixels, width, height, stride, box.x + box.width - 20,
            row_y, ">", 1,
            selected ? PSP_THEME_ON_ACCENT : accent, 2, true);
    }
    psp_ui_draw_fitted_ui_text(
        pixels, width, height, stride, box.x + 16,
        box.y + box.height - 20, tilefinch_ui_text("X Open   O Back"),
        box.x + box.width - 14, muted, 2, false);
}

static const char *ui_video_language_name(unsigned language)
{
    switch ((BrowserVideoLanguage) language) {
        case BROWSER_VIDEO_LANGUAGE_SYSTEM: return "PSP system";
        case BROWSER_VIDEO_LANGUAGE_ORIGINAL: return "Original";
        case BROWSER_VIDEO_LANGUAGE_ENGLISH: return "English";
        case BROWSER_VIDEO_LANGUAGE_SPANISH: return "Spanish";
        case BROWSER_VIDEO_LANGUAGE_FRENCH: return "French";
        case BROWSER_VIDEO_LANGUAGE_GERMAN: return "German";
        case BROWSER_VIDEO_LANGUAGE_ITALIAN: return "Italian";
        case BROWSER_VIDEO_LANGUAGE_PORTUGUESE: return "Portuguese";
        case BROWSER_VIDEO_LANGUAGE_JAPANESE: return "Japanese";
        case BROWSER_VIDEO_LANGUAGE_KOREAN: return "Korean";
        case BROWSER_VIDEO_LANGUAGE_CHINESE_SIMPLIFIED:
            return "Chinese (S)";
        case BROWSER_VIDEO_LANGUAGE_CHINESE_TRADITIONAL:
            return "Chinese (T)";
        case BROWSER_VIDEO_LANGUAGE_RUSSIAN: return "Russian";
        case BROWSER_VIDEO_LANGUAGE_COUNT:
        default: return "PSP system";
    }
}

static const char *ui_subtitle_language_name(unsigned language)
{
    if (language == BROWSER_SUBTITLE_LANGUAGE_SYSTEM) return "PSP system";
    if (language == BROWSER_SUBTITLE_LANGUAGE_SAME_AS_AUDIO)
        return "Same as audio";
    return ui_video_language_name(language);
}

static const char *ui_alternate_language_name(unsigned language)
{
    return language == BROWSER_ALTERNATE_LANGUAGE_NONE
        ? "None" : ui_video_language_name(language);
}

static const char *ui_subtitle_size_name(unsigned size)
{
    return size == BROWSER_SUBTITLE_SIZE_SMALL ? "Small" : "Standard";
}

static const char *ui_subtitle_background_name(unsigned background)
{
    return background == BROWSER_SUBTITLE_BACKGROUND_SHADOW
        ? "Shadow" : "Box";
}

static TILEFINCH_OUT_OF_LINE void ui_option_row_presentation(
    const PspUiState *ui, size_t selection, const char **label,
    const char **value, char *formatted, size_t formatted_size)
{
    UiOptionId option = psp_ui_option_id(selection);
    const char *fixed_label = psp_ui_option_desc(option)->label;
    *label = fixed_label == NULL ? "" : fixed_label;
    *value = "";
    if (formatted_size != 0u) formatted[0] = '\0';
    switch (option) {
        case UI_OPTION_BROWSER_UI_SCALE:
            *value = ui->browser_ui_scale >= 2u ? "Large" : "Compact";
            break;
        case UI_OPTION_PAGE_FONT_PERCENT:
            *label = (ui->reader_mode || ui->basic_mode)
                ? "Extracted text" : "Web pages";
            snprintf(formatted, formatted_size, "%u%%", ui->page_font_percent);
            *value = formatted;
            break;
        case UI_OPTION_PAGE_ZOOM:
            snprintf(formatted, formatted_size, "%u%%",
                     ui->page_zoom_percent);
            *value = formatted;
            break;
        case UI_OPTION_READER_FONT:
            *value = ui->reader_font_serif ? "Serif" : "Sans";
            break;
        case UI_OPTION_WEB_FONTS:
            *value = ui->web_font_mode == WEB_FONTS_ON ? "On"
                : ui->web_font_mode == WEB_FONTS_OFF ? "Off" : "Smart";
            break;
        case UI_OPTION_REMEMBER_READER_SCALE:
            *value = ui->remember_reader_site_scale ? "Per site" : "Off";
            break;
        case UI_OPTION_READER_AUTO_MODE:
            *value = ui->reader_auto_mode ? "On" : "Off";
            break;
        case UI_OPTION_HEAVY_PAGES:
            *value = ui->heavy_pages_mode == BROWSER_HEAVY_PAGES_RUN
                ? "Run"
                : (ui->heavy_pages_mode == BROWSER_HEAVY_PAGES_BASIC
                       ? "Basic view" : "Ask");
            break;
        case UI_OPTION_LINK_HINT:
            *value = ui->link_hint ? "On" : "Off";
            break;
        case UI_OPTION_READING:
            *value = ui->reading_enabled ? "On" : "Off";
            break;
        case UI_OPTION_IMAGE_MODE:
            *value = image_modes[ui->image_mode];
            break;
        case UI_OPTION_FEED_VIEW:
            *value = feed_modes[ui->feed_mode];
            break;
        case UI_OPTION_BASIC_FALLBACK:
            *value = ui->basic_fallback_mode == BROWSER_BASIC_FALLBACK_ASK
                ? "Ask"
                : (ui->basic_fallback_mode == BROWSER_BASIC_FALLBACK_OFF
                       ? "Off" : "Automatic");
            break;
        case UI_OPTION_CUSTOM_HOMEPAGE:
            *value = ui->custom_homepage_enabled ? "My links" : "Built-in";
            break;
        case UI_OPTION_HISTORY:
            *value = ui->history_enabled ? "On" : "Off";
            break;
        case UI_OPTION_RESTORE_LAST_PAGE:
            *value = ui->restore_last_page ? "On" : "Off";
            break;
        case UI_OPTION_TAB_HIBERNATION:
            *value = ui->tab_hibernation_enabled ? "On" : "Off";
            break;
        case UI_OPTION_EXPERIMENTAL:
            *value = ">";
            break;
        case UI_OPTION_ANALOG_CURSOR:
            *value = ui->analog_cursor_enabled ? "On" : "Off";
            break;
        case UI_OPTION_JAVASCRIPT:
            *value = ui->javascript_enabled ? "On" : "Off";
            break;
        case UI_OPTION_SITE_JAVASCRIPT:
            *value = !ui->javascript_enabled
                ? "Global off" : (ui->site_javascript_enabled ? "On" : "Off");
            break;
        case UI_OPTION_TEXT_ENTRY:
            *value = ui->danzeff_text_input ? "Danzeff" : "PSP OSK";
            break;
        case UI_OPTION_GAMEPAD_FACE_MAPPING:
            *value = ui->gamepad_circle_primary ? "O primary" : "X primary";
            break;
        case UI_OPTION_QUICK_LEFT:
        case UI_OPTION_QUICK_RIGHT: {
            bool right = option == UI_OPTION_QUICK_RIGHT;
            snprintf(formatted, formatted_size, "%s  %s", right ? "R" : "L", tilefinch_ui_text("Search"));
            *label = formatted;
            *value = browser_quick_search_name(right ? ui->quick_right : ui->quick_left);
            break;
        }
        case UI_OPTION_SEARCH_URL:
            snprintf(formatted, formatted_size, "%s URL", tilefinch_ui_text("Search"));
            *label = formatted;
            *value = ui->has_search_url ? "Edit" : "Set";
            break;
        case UI_OPTION_SEARCH_ENGINE:
            *value = psp_ui_search_engine_name(ui->search_engine);
            break;
        case UI_OPTION_COLOR_MODE:
            *value = ui->color_mode == BROWSER_COLOR_MODE_DARK
                ? "Dark" : (ui->color_mode == BROWSER_COLOR_MODE_LIGHT
                                ? "Light" : "Auto");
            break;
        case UI_OPTION_CHROME_THEME:
            *value = ui_chrome_theme_name((BrowserChromeTheme) ui->chrome_theme);
            break;
        case UI_OPTION_LANGUAGE_AND_EMOJI:
            *value = ">";
            break;
        case UI_OPTION_VIDEO_SCALING:
            *value = ui->video_scaling_sharp ? "Sharp" : "Smooth";
            break;
        case UI_OPTION_ROTATE_HINT:
            *value = ui->rotate_hint_always ? "Always" : "Auto";
            break;
        case UI_OPTION_YOUTUBE_QUALITY:
            snprintf(formatted, formatted_size, "%up",
                     ui->youtube_240p ? 240u : 360u);
            *value = formatted;
            break;
        case UI_OPTION_VIDEO_LANGUAGE:
            *value = ">";
            break;
        case UI_OPTION_YOUTUBE_AUDIO_ONLY:
            *value = ui->youtube_audio_only ? "On" : "Off";
            break;
        case UI_OPTION_YOUTUBE_RESULTS:
            *value = ui->youtube_compact_results ? "Compact" : "Detailed";
            break;
        case UI_OPTION_YOUTUBE_CHANNEL_BANNERS:
            *value = ui->youtube_channel_banners ? "Show" : "Hide";
            break;
        case UI_OPTION_VIDEO_STARTUP_BUFFERING:
            *value = ui->video_startup_buffering ? "Buffered" : "Immediate";
            break;
        case UI_OPTION_RESUME_DOWNLOADS:
            *value = ui->resume_offline_downloads ? "On" : "Off";
            break;
        case UI_OPTION_SAVE_PLAYBACK_POSITIONS:
            *value = ui->save_playback_positions ? "On" : "Off";
            break;
        case UI_OPTION_CLEAR_PLAYBACK_POSITIONS:
            *value = ">";
            break;
        case UI_OPTION_CONTENT_BLOCKER: {
            const char *mode = ui->content_blocker_mode == CONTENT_BLOCKER_BASIC
                ? "Basic" : (ui->content_blocker_mode == CONTENT_BLOCKER_CUSTOM
                                ? "Custom" : "Off");
            char count[12];
            if (ui->total_requests_blocked >= UINT64_C(1000000))
                snprintf(count, sizeof(count), "%lluM", (unsigned long long)
                         (ui->total_requests_blocked / UINT64_C(1000000)));
            else if (ui->total_requests_blocked >= UINT64_C(1000))
                snprintf(count, sizeof(count), "%lluK", (unsigned long long)
                         (ui->total_requests_blocked / UINT64_C(1000)));
            else
                snprintf(count, sizeof(count), "%llu",
                         (unsigned long long) ui->total_requests_blocked);
            const char *pieces[] = {tilefinch_ui_text(mode), " / ", count};
            *value = psp_ui_join_reading_order(formatted, formatted_size,
                                               pieces, 3u);
            break;
        }
        case UI_OPTION_COSMETIC_HIDING:
            *value = ui->content_blocker_cosmetic_hiding ? "On" : "Off";
            break;
        case UI_OPTION_PAYWALL_SCRIPTS:
            *value = ui->content_blocker_paywall_scripts ? "Block" : "Allow";
            break;
        case UI_OPTION_SCREEN_TIMEOUT:
            *value = ui->screen_timeout_mode == BROWSER_SCREEN_TIMEOUT_SYSTEM
                ? "Follow system"
                : (ui->screen_timeout_mode == BROWSER_SCREEN_TIMEOUT_ALWAYS_ON
                    ? "Always on" : "Smart");
            break;
        case UI_OPTION_PAGE_ARROW_KEYS:
            *value = ui->page_arrow_keys ? "On" : "Off";
            break;
        case UI_OPTION_COOKIE_BANNERS:
            *value = !psp_ui_content_blocker_site_available(ui)
                ? "N/A" : (ui->cookie_banner_hidden ? "Hidden" : "Shown");
            break;
        case UI_OPTION_ALLOW_SITE:
            *value = ui->content_blocker_mode == CONTENT_BLOCKER_OFF
                    || !psp_ui_content_blocker_site_available(ui)
                ? "N/A" : (ui->content_blocker_site_allowed ? "Yes" : "No");
            break;
        case UI_OPTION_LOAD_ALLOWLIST:
            *value = ">";
            break;
        case UI_OPTION_SITE_DATA_ALLOWED:
            *value = ui->site_data_allowed ? "Allow" : "Block";
            break;
        case UI_OPTION_TLS_SESSION_PERSISTENCE:
            *value = ui->tls_session_persistence ? "On" : "Off";
            break;
        case UI_OPTION_CUSTOM_CA_BUNDLE:
            /* On but not in use: the file was missing or invalid. */
            *value = ui->custom_ca_bundle_restart ? "Restart"
                : (!ui->custom_ca_bundle ? "Off"
                   : (ui->custom_ca_bundle_active ? "On" : "Error"));
            break;
        case UI_OPTION_MIXED_CONTENT_SITE:
            *value = ui->mixed_content_site_allowed ? "Allow" : "Block";
            break;
        case UI_OPTION_THIRD_PARTY_COOKIES_SITE:
            *value = ui->third_party_cookie_site_allowed ? "Allow" : "Block";
            break;
        case UI_OPTION_NETWORK_PROFILE:
            if (ui->network_profile_label_valid
                && ui->network_profile_label[0] != '\0') {
                *value = ui->network_profile_label;
            } else {
                char number[12];
                snprintf(number, sizeof(number), "%u",
                         ui->network_profile == 0u ? 1u
                                                   : (unsigned) ui->network_profile);
                const char *pieces[] = {tilefinch_ui_text("Profile"), " ",
                                        number};
                *value = psp_ui_join_reading_order(formatted, formatted_size,
                                                   pieces, 3u);
            }
            break;
        case UI_OPTION_DIAGNOSTIC_QR:
            *value = ">";
            break;
        case UI_OPTION_SAVE_DIAGNOSTIC_REPORTS:
            *value = ui->save_diagnostic_reports ? "On" : "Off";
            break;
        case UI_OPTION_WIFI_DIAGNOSTICS:
            *value = ui->wifi_diagnostics ? "Verbose (RAM)" : "Off";
            break;
        case UI_OPTION_YOUTUBE_SIGNIN_DIAGNOSTICS:
            *value = ui->youtube_signin_diagnostics ? "On (RAM)" : "Off";
            break;
        case UI_OPTION_YOUTUBE_LANGUAGE:
            *value = ui->youtube_system_language ? "Follow system" : "Interface language";
            break;
        case UI_OPTION_YOUTUBE_TOPICS:
            *value = ui->youtube_topics ? "On" : "Off";
            break;
        case UI_OPTION_YOUTUBE_LOGIN:
            *value = ui->youtube_login_policy == 1u ? "Always"
                : ui->youtube_login_policy == 2u ? "Never" : "Ask";
            break;
#ifdef TILEFINCH_PSP_POWER_TEST_MENU
        case UI_OPTION_POWER_TEST:
            *value = ui->validation_power_test_phase != 0
                ? "Running" : "2 min auto";
            break;
        case UI_OPTION_MEDIA_TEST:
            *value = ui->validation_media_test_phase != 0 ? "Running" : "Auto";
            break;
#endif
        case UI_OPTION_UPDATE_CHECK:
            *value = ui->update_check_enabled ? "On" : "Off";
            break;
        case UI_OPTION_UPDATE:
            *value = ui->update_release_available ? "New" : ">";
            break;
        case UI_OPTION_SITE_DATA:
            *value = ">";
            break;
    }
}

static TILEFINCH_OUT_OF_LINE void draw_option_items(
                              const PspUiState *ui, uint16_t *pixels,
                              int width, int height, int stride,
                              uint16_t panel, uint16_t accent,
                              uint16_t text, uint16_t muted)
{
    UiRect box = {58, 10, width - 116, 252};
    ui_apply_overlay_motion(ui, &box);
    (void) panel;
    draw_panel_furniture(pixels, width, height, stride, box, 48, 18);
    draw_ui_settings_heading(pixels, width, height, stride, box,
        ui_option_group_at(psp_ui_option_group_index(
            psp_ui_option_id(ui->options_selection))), text, accent);
    psp_ui_draw_text_right_aligned(
        pixels, width, height, stride, box.x + box.width - 16,
        box.y + 31, tilefinch_ui_text("X or Left/Right change   L/R category   O Back"), 48,
        muted, 1, false);
    size_t group = psp_ui_option_group_index(
        psp_ui_option_id(ui->options_selection));
    size_t group_items[UI_OPTIONS_ITEM_COUNT];
    size_t group_count = 0;
    size_t selected_row = 0;
    for (size_t position = 0; position < UI_OPTIONS_ITEM_COUNT; position++) {
        size_t at = psp_ui_option_at_display(position);
        if (psp_ui_option_group_index(psp_ui_option_id(at)) != group) continue;
        if (at == ui->options_selection) selected_row = group_count;
        group_items[group_count++] = at;
    }
    size_t first = 0;
    if (selected_row >= UI_OPTIONS_VISIBLE_ROWS)
        first = selected_row - UI_OPTIONS_VISIBLE_ROWS + 1u;
    size_t maximum_first = group_count > UI_OPTIONS_VISIBLE_ROWS
        ? group_count - UI_OPTIONS_VISIBLE_ROWS : 0u;
    if (first > maximum_first) first = maximum_first;
    size_t end = first + UI_OPTIONS_VISIBLE_ROWS;
    if (end > group_count) end = group_count;
    const int row_spacing = 23;
    const int row_height = 21;
    /* A group that fits on one screen reserves no right gutter, so its values
       and selection pill run to a normal margin. Only a scrolling group gives
       up a narrow strip on the right for its (smaller) chevrons; values and
       the pill stop short of it so neither can merge with an arrow. */
    bool scrolls = first != 0 || end != group_count;
    const int value_right = box.x + box.width - (scrolls ? 46 : 16);
    const int pill_width = box.width - (scrolls ? 48 : 20);
    const int scroll_gutter_x = box.x + box.width - 17;
    for (size_t row = first; row < end; row++) {
        size_t at = group_items[row];
        const char *label = "";
        const char *value = "";
        char formatted[TILEFINCH_UI_TRANSLATION_VALUE_BYTES + 16];
        ui_option_row_presentation(
            ui, at, &label, &value, formatted, sizeof(formatted));
        int row_y = box.y + 60 + (int) (row - first) * row_spacing;
        bool selected = at == ui->options_selection;
        if (selected)
            psp_ui_fill_round_rect(
                pixels, width, height, stride,
                (UiRect) {
                    box.x + 10, row_y - 4, pill_width, row_height
                },
                PSP_THEME_RADIUS_ROW, accent, 4);
        /* Clear playback positions acts on one press. */
        bool destructive =
            psp_ui_option_id(at) == UI_OPTION_CLEAR_PLAYBACK_POSITIONS;
        draw_ui_label_value(
            pixels, width, height, stride, box.x + 18, value_right, row_y,
            tilefinch_ui_text(label), psp_ui_option_id(at) == UI_OPTION_NETWORK_PROFILE
                ? value : tilefinch_ui_text(value),
            selected ? PSP_THEME_ON_ACCENT
                : (destructive ? PSP_THEME_DANGER : PSP_THEME_TEXT_BODY),
            selected ? PSP_THEME_ON_ACCENT : accent, 2);
    }
    if (first != 0)
        psp_ui_draw_vertical_chevron(
            pixels, width, height, stride,
            scroll_gutter_x, box.y + 63, -1, muted, 3);
    if (end < group_count)
        psp_ui_draw_vertical_chevron(
            pixels, width, height, stride,
            scroll_gutter_x,
            box.y + 63
                + ((int) UI_OPTIONS_VISIBLE_ROWS - 1) * row_spacing,
            1, muted, 3);
    psp_ui_draw_fitted_ui_text(
        pixels, width, height, stride, box.x + 16, box.y + box.height - 18,
        tilefinch_ui_text(
            ui_option_description(psp_ui_option_id(ui->options_selection))),
        box.x + box.width - 16, muted, 1, false);
}

static TILEFINCH_OUT_OF_LINE void draw_experimental_options(
    const PspUiState *ui, uint16_t *pixels, int width, int height,
    int stride, uint16_t panel, uint16_t accent, uint16_t text,
    uint16_t muted)
{
    /* The optional component row made this a full-height menu. Keep every
       highlight above the fixed hint band in both shipping and validation
       builds; a shorter panel caused the last rows to overlap the footer. */
    UiRect box = {42, 14, width - 84, 244};
    ui_apply_overlay_motion(ui, &box);
    (void) panel;
    draw_panel_furniture(pixels, width, height, stride, box, 41, 22);
    psp_ui_draw_fitted_ui_text(pixels, width, height, stride, box.x + 16,
                        box.y + 14, tilefinch_ui_text("Experimental"),
                        box.x + box.width - 16, text, 2, true);
    /* Each row is a catalog name and its catalog value, joined in reading
       order. */
    enum { ROW_BYTES = 2u * TILEFINCH_UI_TRANSLATION_VALUE_BYTES + 16u };
    char voice[ROW_BYTES], model[ROW_BYTES], search[ROW_BYTES],
        memory[ROW_BYTES], updates[ROW_BYTES], developer[ROW_BYTES],
        channels[ROW_BYTES];
    const char *voice_pieces[] = {
        tilefinch_ui_text("Voice input"), "  ",
        tilefinch_ui_text(ui->experimental_voice_input ? "On" : "Off")};
    psp_ui_join_reading_order(voice, sizeof(voice), voice_pieces, 3u);
    const char *search_pieces[] = {
        tilefinch_ui_text("Voice search"),
        ui->experimental_voice_input ? "..." : "  (",
        ui->experimental_voice_input ? NULL : tilefinch_ui_text("Off"),
        ui->experimental_voice_input ? NULL : ")"};
    psp_ui_join_reading_order(search, sizeof(search), search_pieces, 4u);
    const char *memory_pieces[] = {
        tilefinch_ui_text("Voice memory"), " ",
        tilefinch_ui_text(ui->adaptive_voice_memory ? "Adaptive" : "Full")};
    psp_ui_join_reading_order(memory, sizeof(memory), memory_pieces, 3u);
    static const char *const model_states[] = {
        "Checking...", "Not installed", "Checking...", "Downloading...",
        "Installing...", "Installed", "Try again", "Legacy slot model"
    };
    unsigned model_phase = ui->voice_component_phase;
    if (model_phase >= sizeof(model_states) / sizeof(model_states[0]))
        model_phase = 0;
    char percent[8];
    const char *model_state = tilefinch_ui_text(model_states[model_phase]);
    if (ui->voice_component_remove_confirmation) {
        model_state = tilefinch_ui_text("Remove?");
    } else if ((model_phase == PSP_UI_VOICE_COMPONENT_DOWNLOADING
                || model_phase == PSP_UI_VOICE_COMPONENT_INSTALLING)
               && ui->voice_component_progress_plus_one != 0) {
        snprintf(percent, sizeof(percent), "%d%%",
                 ((int) ui->voice_component_progress_plus_one - 1) / 10);
        model_state = percent;
    } else if (model_phase == PSP_UI_VOICE_COMPONENT_NOT_INSTALLED) {
        model_state = tilefinch_ui_text("Download (9.1 MB)");
    }
    const char *model_pieces[] = {
        tilefinch_ui_text("Voice model"), "  ", model_state};
    psp_ui_join_reading_order(model, sizeof(model), model_pieces, 3u);
    const char *updates_pieces[] = {
        tilefinch_ui_text(ui->update_channel == BROWSER_UPDATE_CHANNEL_DEVELOPER
                              ? "Updates" : "Update channel"), "  ",
        tilefinch_ui_text(
            ui->update_channel == BROWSER_UPDATE_CHANNEL_DEVELOPER
                ? "Dev URL (untrusted)"
                : (ui->update_channel == BROWSER_UPDATE_CHANNEL_BETA
                       ? "Beta" : "Stable"))};
    psp_ui_join_reading_order(updates, sizeof(updates), updates_pieces, 3u);
    const char *developer_pieces[] = {
        tilefinch_ui_text("Developer URL"), "  ",
        tilefinch_ui_text(ui->developer_update_available ? "Edit" : "Set"),
        "..."};
    psp_ui_join_reading_order(developer, sizeof(developer),
                              developer_pieces, 4u);
#ifdef TILEFINCH_PSP_POWER_TEST_MENU
    char decoder[48];
    snprintf(decoder, sizeof(decoder), "%s  %s",
             ui->experimental_decoder_restart_prompt
                 ? "Restart to apply?" : "Video decoder",
             ui->experimental_decoder_restart_prompt
                 ? "X Yes  O Later"
                 : psp_media_wide_program_choice(
                       ui->experimental_decoder_choice
                       % PSP_MEDIA_WIDE_PROGRAM_CHOICE_COUNT));
#endif
    const char *channel_pieces[] = {
        "YouTube channel switching", "  ",
        tilefinch_ui_text(ui->youtube_channel_switching ? "On" : "Off")};
    psp_ui_join_reading_order(channels, sizeof(channels), channel_pieces, 3u);
    const char *rows[UI_EXPERIMENTAL_OPTIONS_ITEM_COUNT] = {
        voice, model, search, memory, updates, developer,
#ifdef TILEFINCH_PSP_POWER_TEST_MENU
        decoder,
#endif
        channels
    };
    for (size_t at = 0; at < UI_EXPERIMENTAL_OPTIONS_ITEM_COUNT; at++) {
        int row_y = box.y + 55 + (int) at * 21;
        if (at == ui->experimental_options_selection) {
            psp_ui_fill_round_rect(
                pixels, width, height, stride,
                (UiRect) {box.x + 10, row_y - 5, box.width - 20, 20},
                PSP_THEME_RADIUS_ROW, accent, 4);
        }
        psp_ui_draw_fitted_ui_text(
            pixels, width, height, stride, box.x + 18, row_y,
            rows[at], box.x + box.width - 14,
            at == ui->experimental_options_selection
                ? PSP_THEME_ON_ACCENT : PSP_THEME_TEXT_BODY,
            2, false);
    }
    const char *hint = ui->experimental_options_selection == 5
        ? "X Edit URL   O Back" : "X Select   O Back";
    if (ui->experimental_options_selection == 1) {
        hint = ui->voice_component_remove_confirmation
            ? "X Remove model   O Cancel"
                   : (ui->voice_component_phase == PSP_UI_VOICE_COMPONENT_READY
                   ? "X Remove model   O Back"
                   : ui->voice_component_phase
                              == PSP_UI_VOICE_COMPONENT_LEGACY
                          ? "X Download shared copy   O Back"
                   : (ui->voice_component_phase
                              == PSP_UI_VOICE_COMPONENT_CHECKING
                          || ui->voice_component_phase
                              == PSP_UI_VOICE_COMPONENT_DOWNLOADING
                          || ui->voice_component_phase
                              == PSP_UI_VOICE_COMPONENT_INSTALLING
                          ? "X Cancel   O Back"
                          : "X Download 9.1 MB   O Back"));
    }
#ifdef TILEFINCH_PSP_POWER_TEST_MENU
    if (ui->experimental_decoder_restart_prompt)
        hint = "X Restart now   O Apply next launch";
    else if (ui->experimental_options_selection
             == UI_EXPERIMENTAL_ROW_VIDEO_DECODER)
        hint = "Left/Right choose   X Save   O Back";
#endif
    psp_ui_draw_fitted_ui_text(pixels, width, height, stride, box.x + 16,
              box.y + box.height - 22, tilefinch_ui_text(hint),
              box.x + box.width - 16, muted, 2, false);
}

static const char *ui_glyph_language_name(unsigned language)
{
    switch ((BrowserGlyphLanguage) language) {
        case BROWSER_GLYPH_LANGUAGE_JAPANESE: return "Japanese";
        case BROWSER_GLYPH_LANGUAGE_CHINESE_SIMPLIFIED:
            return "Chinese (Simplified)";
        case BROWSER_GLYPH_LANGUAGE_CHINESE_TRADITIONAL:
            return "Chinese (Traditional)";
        case BROWSER_GLYPH_LANGUAGE_KOREAN: return "Korean";
        case BROWSER_GLYPH_LANGUAGE_CYRILLIC: return "Cyrillic";
        case BROWSER_GLYPH_LANGUAGE_LATIN_EXTENDED:
            return "Extended Latin";
        case BROWSER_GLYPH_LANGUAGE_ARABIC: return "Arabic";
        case BROWSER_GLYPH_LANGUAGE_HEBREW: return "Hebrew";
        case BROWSER_GLYPH_LANGUAGE_DEVANAGARI: return "Devanagari (Hindi)";
        case BROWSER_GLYPH_LANGUAGE_BENGALI_ASSAMESE: return "Bengali-Assamese";
        case BROWSER_GLYPH_LANGUAGE_COUNT:
        case BROWSER_GLYPH_LANGUAGE_EMBEDDED:
        default: return "Embedded";
    }
}

/* A translated "Downloading"/"Installing" (up to 35 bytes in the v11
   catalogs) plus " 100%" and the terminator, with headroom for a longer
   future translation. */
#define UI_GLYPH_PACK_STATE_BYTES 64u

static const char *ui_glyph_pack_state(
    const PspUiState *ui, TilefinchGlyphPack pack,
    char output[UI_GLYPH_PACK_STATE_BYTES])
{
    unsigned phase = ui->glyph_operation_pack == (unsigned) pack
        ? ui->glyph_component_phase : PSP_UI_GLYPH_COMPONENT_UNKNOWN;
    if ((phase == PSP_UI_GLYPH_COMPONENT_DOWNLOADING
         || phase == PSP_UI_GLYPH_COMPONENT_INSTALLING)
        && ui->glyph_component_progress_plus_one != 0) {
        char percent[8];
        snprintf(percent, sizeof(percent), "%d%%",
                 ((int) ui->glyph_component_progress_plus_one - 1) / 10);
        const char *pieces[] = {
            phase == PSP_UI_GLYPH_COMPONENT_DOWNLOADING
                ? tilefinch_ui_text("Downloading")
                : tilefinch_ui_text("Installing"),
            " ", percent
        };
        return psp_ui_join_reading_order(output, UI_GLYPH_PACK_STATE_BYTES,
                                         pieces, 3u);
    }
    switch ((PspUiGlyphComponentPhase) phase) {
        case PSP_UI_GLYPH_COMPONENT_CHECKING: return "Checking...";
        case PSP_UI_GLYPH_COMPONENT_DOWNLOADING: return "Downloading...";
        case PSP_UI_GLYPH_COMPONENT_INSTALLING: return "Installing...";
        case PSP_UI_GLYPH_COMPONENT_ERROR: return "Try again";
        default:
            return (ui->glyph_installed_mask & (1u << (unsigned) pack)) != 0
                ? "Installed" : "Not installed";
    }
}

static TILEFINCH_OUT_OF_LINE void draw_theme_options(
    const PspUiState *ui, uint16_t *pixels, int width, int height, int stride,
    uint16_t accent, uint16_t text, uint16_t muted)
{
    const PspUiThemeCatalog *catalog = psp_ui_theme_catalog_bound();
    const size_t builtins = BROWSER_CHROME_THEME_CUSTOM;
    size_t custom_count = psp_ui_theme_catalog_count(catalog);
    size_t count = builtins + custom_count;
    UiRect box = {58, 10, width - 116, 252};
    ui_apply_overlay_motion(ui, &box);
    draw_panel_furniture(pixels, width, height, stride, box, 48, 18);
    draw_ui_settings_heading(pixels, width, height, stride, box,
        tilefinch_ui_text("Themes"), text, accent);
    psp_ui_draw_text_right_aligned(pixels, width, height, stride,
                            box.x + box.width - 16, box.y + 31,
                            tilefinch_ui_text("X Apply   O Back"), 48, muted,
                            1, false);

    size_t selected = ui->data_options_selection;
    if (selected >= count) selected = 0u;
    size_t first = selected >= UI_OPTIONS_VISIBLE_ROWS
        ? selected - UI_OPTIONS_VISIBLE_ROWS + 1u : 0u;
    size_t maximum_first = count > UI_OPTIONS_VISIBLE_ROWS
        ? count - UI_OPTIONS_VISIBLE_ROWS : 0u;
    if (first > maximum_first) first = maximum_first;
    size_t end = first + UI_OPTIONS_VISIBLE_ROWS;
    if (end > count) end = count;
    size_t active_custom = psp_ui_theme_catalog_selected(catalog);
    for (size_t row = first; row < end; row++) {
        bool row_selected = row == selected;
        bool custom = row >= builtins;
        size_t custom_index = custom ? row - builtins : 0u;
        const char *label = custom
            ? psp_ui_theme_catalog_label(catalog, custom_index)
            : ui_chrome_theme_name((BrowserChromeTheme) row);
        const PspUiThemePalette *palette = custom ? NULL
            : psp_ui_theme_palette((BrowserChromeTheme) row);
        uint16_t row_accent = custom
            ? psp_ui_theme_catalog_accent(catalog, custom_index)
            : palette->accent;
        bool active = custom
            ? ui->chrome_theme == BROWSER_CHROME_THEME_CUSTOM
                && active_custom == custom_index
            : ui->chrome_theme == row;
        int row_y = box.y + 60 + (int) (row - first) * 23;
        if (row_selected)
            psp_ui_fill_round_rect(
                pixels, width, height, stride,
                (UiRect) {box.x + 10, row_y - 4, box.width - 20, 21},
                PSP_THEME_RADIUS_ROW, accent, 4);
        psp_ui_fill_round_rect(
            pixels, width, height, stride,
            (UiRect) {box.x + box.width - 48, row_y - 1, 18, 10},
            PSP_THEME_RADIUS_CHIP, row_accent, 4);
        const char *active_label = tilefinch_ui_text("Active");
        int label_right = box.x + box.width - 82;
        if (active) {
            int active_left = box.x + box.width - 58
                - psp_ui_chrome_text_width_bytes(active_label, strlen(active_label), 1, true);
            if (label_right > active_left - 10) label_right = active_left - 10;
        }
        psp_ui_draw_text_with_font(
            pixels, width, height, stride, box.x + 18, row_y,
            label == NULL ? tilefinch_ui_text("Unnamed") : label,
            TILEFINCH_UI_TRANSLATION_BYTES, label_right,
            row_selected ? PSP_THEME_ON_ACCENT : PSP_THEME_TEXT_BODY,
            2, NULL, false);
        if (active)
            psp_ui_draw_text_right_aligned(
                pixels, width, height, stride, box.x + box.width - 58,
                row_y, active_label, TILEFINCH_UI_TRANSLATION_BYTES,
                row_selected ? PSP_THEME_ON_ACCENT : accent, 1, true);
    }
    const char *hint = custom_count == 0u
        ? "Copy .tfth files into data/themes"
        : (psp_ui_theme_catalog_truncated(catalog)
               ? "Showing first 12 valid theme files"
               : "Built-ins and downloaded theme files");
    psp_ui_draw_fitted_ui_text(pixels, width, height, stride, box.x + 16,
                        box.y + box.height - 18, tilefinch_ui_text(hint),
                        box.x + box.width - 16, muted, 1, false);
}

static TILEFINCH_OUT_OF_LINE void draw_glyph_options(
    const PspUiState *ui, uint16_t *pixels, int width, int height,
    int stride, uint16_t panel, uint16_t accent, uint16_t text,
    uint16_t muted)
{
    UiRect box = {42, 14, width - 84, 244};
    ui_apply_overlay_motion(ui, &box);
    (void) panel;
    draw_panel_furniture(pixels, width, height, stride, box, 41, 22);
    psp_ui_draw_fitted_ui_text(pixels, width, height, stride,
                   box.x + 16, box.y + 14,
                   tilefinch_ui_text("Language & emoji"),
                   box.x + box.width - 16, text, 2, true);
    TilefinchGlyphPack language_pack = TILEFINCH_GLYPH_PACK_JAPANESE;
    bool downloadable = tilefinch_glyph_pack_for_language(
        ui->glyph_language, &language_pack);
    char language_state[UI_GLYPH_PACK_STATE_BYTES];
    char emoji_state[UI_GLYPH_PACK_STATE_BYTES];
    const TilefinchUiLanguageSpec *locale = tilefinch_ui_language_spec(ui->ui_language);
    const char *labels[UI_GLYPH_OPTION_ROWS] = {
        "Page glyphs", "Emoji", "Language pack", "Color emoji pack",
        "Offer language packs", "Reset declined offers", "Interface language"
    };
    const char *values[UI_GLYPH_OPTION_ROWS] = {
        ui_glyph_language_name(ui->glyph_language),
        ui->color_emoji ? "Color pack" : "Embedded",
        downloadable ? ui_glyph_pack_state(ui, language_pack, language_state) : "Built-in",
        ui_glyph_pack_state(ui, TILEFINCH_GLYPH_PACK_COLOR_EMOJI, emoji_state),
        ui->glyph_offers_off ? "Off" : "Ask", "", locale ? locale->label : "English"
    };
    for (size_t at = 0; at < UI_GLYPH_OPTION_ROWS; at++) {
        int row_y = box.y + 54 + (int) at * 24;
        bool selected = at == ui->glyph_options_selection;
        if (selected)
            psp_ui_fill_round_rect(
                pixels, width, height, stride,
                (UiRect) {box.x + 10, row_y - 5, box.width - 20, 24},
                PSP_THEME_RADIUS_ROW, accent, 4);
        draw_ui_label_value(
            pixels, width, height, stride, box.x + 18, box.x + box.width - 14, row_y,
            tilefinch_ui_text(labels[at]), tilefinch_ui_text(values[at]),
            selected ? PSP_THEME_ON_ACCENT : PSP_THEME_TEXT_BODY,
            selected ? PSP_THEME_ON_ACCENT : accent, 2);
    }
    const char *hint = "Left/Right choose   O Back";
    if (ui->glyph_options_selection == 6u) {
        hint = "X Install language   O Back";
    } else if (ui->glyph_options_selection == 5u) {
        hint = "X Reset   O Back";
    } else if (ui->glyph_options_selection == 2u
               || ui->glyph_options_selection == 3u) {
        TilefinchGlyphPack pack = ui->glyph_options_selection == 2u
            ? language_pack : TILEFINCH_GLYPH_PACK_COLOR_EMOJI;
        bool available = ui->glyph_options_selection != 2u || downloadable;
        bool active = available
            && ui->glyph_operation_pack == (unsigned) pack
            && (ui->glyph_component_phase
                    == PSP_UI_GLYPH_COMPONENT_CHECKING
                || ui->glyph_component_phase
                    == PSP_UI_GLYPH_COMPONENT_DOWNLOADING
                || ui->glyph_component_phase
                    == PSP_UI_GLYPH_COMPONENT_INSTALLING);
        bool installed = available
            && (ui->glyph_installed_mask & (1u << (unsigned) pack)) != 0;
        if (!available) hint = "Choose a language above   O Back";
        else if (active) hint = "X Cancel   O Back";
        else if (ui->glyph_component_remove_confirmation)
            hint = "Square remove   O Cancel";
        else if (installed) hint = "X Check update   Square remove";
        else hint = "X Download pack   O Back";
    }
    psp_ui_draw_fitted_ui_text(
        pixels, width, height, stride, box.x + 16,
        box.y + box.height - 22, tilefinch_ui_text(hint),
        box.x + box.width - 14, muted, 1, false);
}

static TILEFINCH_OUT_OF_LINE void draw_video_language_options(
    const PspUiState *ui, uint16_t *pixels, int width, int height,
    int stride, uint16_t panel, uint16_t accent, uint16_t text,
    uint16_t muted)
{
    UiRect box = {42, 30, width - 84, 210};
    ui_apply_overlay_motion(ui, &box);
    (void) panel;
    draw_panel_furniture(pixels, width, height, stride, box, 41, 22);
    draw_ui_settings_heading(pixels, width, height, stride, box,
        tilefinch_ui_text("Audio & subtitles"), text, accent);
    static const char *const labels[5] = {
        "Audio language", "Subtitle language", "Alternate language",
        "Subtitle size", "Subtitle background"
    };
    const char *values[5] = {
        ui_video_language_name(ui->video_language),
        ui_subtitle_language_name(ui->subtitle_language),
        ui_alternate_language_name(ui->alternate_language),
        ui_subtitle_size_name(ui->subtitle_size),
        ui_subtitle_background_name(ui->subtitle_background)
    };
    for (size_t at = 0; at < 5u; at++) {
        int row_y = box.y + 51 + (int) at * 27;
        bool selected = at == ui->data_options_selection;
        if (selected)
            psp_ui_fill_round_rect(
                pixels, width, height, stride,
                (UiRect) {box.x + 10, row_y - 5, box.width - 20, 22},
                PSP_THEME_RADIUS_ROW, accent, 4);
        uint16_t color = selected ? PSP_THEME_ON_ACCENT
                                  : PSP_THEME_TEXT_BODY;
        draw_ui_label_value(pixels, width, height, stride, box.x + 18,
            box.x + box.width - 18, row_y, tilefinch_ui_text(labels[at]),
            tilefinch_ui_text(values[at]), color, color, 1);
    }
    psp_ui_draw_fitted_ui_text(
        pixels, width, height, stride, box.x + 16,
        box.y + box.height - 22, tilefinch_ui_text("Left/Right choose   O Back"),
        box.x + box.width - 14, muted, 1, false);
}

static TILEFINCH_OUT_OF_LINE void draw_update(
    const PspUiState *ui, uint16_t *pixels, int width, int height,
    int stride, uint16_t panel, uint16_t accent, uint16_t text,
    uint16_t muted)
{
    UiRect box = {42, 14, width - 84, 244};
    ui_apply_overlay_motion(ui, &box);
    (void) panel;
    draw_panel_furniture(pixels, width, height, stride, box, 41, 18);
    int right = box.x + box.width - 14;
    psp_ui_draw_fitted_ui_text(
        pixels, width, height, stride, box.x + 16, box.y + 14,
        tilefinch_ui_text("Tilefinch update"), right, text, 2, false);
    /* The status, notes and button label are English keys; messages built
       from runtime text (a version, a server error) have none and stay as
       they are. */
    char current[128];
    const char *version[] = {
        tilefinch_ui_text("Current version"), "  ",
        ui->update_version[0] == '\0'
            ? tilefinch_ui_text("Unknown") : ui->update_version
    };
    psp_ui_join_reading_order(current, sizeof(current), version, 3u);
    psp_ui_draw_fitted_ui_text(
        pixels, width, height, stride, box.x + 16, box.y + 56,
        current, right, PSP_THEME_TEXT_BODY, 2, false);
    psp_ui_draw_fitted_ui_text(
        pixels, width, height, stride, box.x + 16, box.y + 80,
        tilefinch_ui_text(ui->update_status), right, accent, 2, false);
    if (ui->update_notes[0] != '\0') {
        psp_ui_draw_fitted_ui_text(
            pixels, width, height, stride, box.x + 16, box.y + 101,
            tilefinch_ui_text(ui->update_notes), right,
            PSP_THEME_TEXT_BODY, 2, false);
    }
    if (ui->update_progress_per_mille >= 0) {
        UiRect track = {box.x + 16, box.y + 119, box.width - 32, 8};
        psp_ui_fill_round_rect(
            pixels, width, height, stride, track, PSP_THEME_RADIUS_CHIP,
            PSP_THEME_SURFACE, 4);
        int filled = track.width * ui->update_progress_per_mille / 1000;
        if (filled > 0) {
            psp_ui_fill_round_rect(
                pixels, width, height, stride,
                (UiRect) {track.x, track.y, filled, track.height},
                PSP_THEME_RADIUS_CHIP, accent, 4);
        }
    }
    if (ui->update_primary_label[0] != '\0') {
        /* Disabled is a surface with faint ink, never a filled button in a
           colour that still invites the press. */
        psp_ui_fill_round_rect(
            pixels, width, height, stride,
            (UiRect) {box.x + 16, box.y + box.height - 48,
                      box.width - 32, 25},
            PSP_THEME_RADIUS_CHIP,
            ui->update_primary_enabled ? accent : PSP_THEME_SURFACE, 4);
        psp_ui_draw_fitted_ui_text(
            pixels, width, height, stride, box.x + 28,
            box.y + box.height - 42,
            tilefinch_ui_text(ui->update_primary_label),
            box.x + box.width - 28,
            ui->update_primary_enabled
                ? PSP_THEME_ON_ACCENT : PSP_THEME_TEXT_FAINT, 2, false);
    }
    if (ui->update_discard_enabled
        || (!ui->update_cancel_enabled
            && ui->update_channel == BROWSER_UPDATE_CHANNEL_STABLE)) {
        psp_ui_draw_fitted_ui_text(
            pixels, width, height, stride, box.x + 16,
            box.y + box.height - 15,
            tilefinch_ui_text(ui->update_discard_enabled
                                  ? "Square Discard   O Back"
                                  : "Square Versions   O Back"),
            right, muted, 1, false);
    } else {
        psp_ui_draw_fitted_ui_text(
            pixels, width, height, stride, box.x + 16,
            box.y + box.height - 18,
            tilefinch_ui_text(ui->update_cancel_enabled ? "O Stop" : "O Back"),
            right, muted, 2, false);
    }
}

static TILEFINCH_OUT_OF_LINE void draw_update_versions(
    const PspUiState *ui, uint16_t *pixels, int width, int height,
    int stride, uint16_t accent, uint16_t text, uint16_t muted)
{
    UiRect box = {70, 14, width - 140, 244};
    ui_apply_overlay_motion(ui, &box);
    draw_panel_furniture(pixels, width, height, stride, box, 41, 22);
    int right = box.x + box.width - 14;
    /* The range counter ("1-6 of 9") keeps its place at the right. */
    psp_ui_draw_fitted_ui_text(pixels, width, height, stride,
                        box.x + 16, box.y + 14,
                        tilefinch_ui_text("Previous versions"),
                        ui->update_history_count > 6u
                            ? box.x + box.width - 88 : right,
                        text, 2, true);
    psp_ui_draw_fitted_ui_text(
        pixels, width, height, stride, box.x + 16, box.y + 49,
        tilefinch_ui_text("Signed and installed as an A/B trial"), right,
        muted, 1, false);
    size_t count = ui->update_history_count;
    if (ui->update_history_phase == TILEFINCH_UPDATE_HISTORY_LOADING) {
        psp_ui_draw_fitted_ui_text(
            pixels, width, height, stride, box.x + 20, box.y + 92,
            tilefinch_ui_text("Loading releases..."), right, text, 1, false);
    } else if (ui->update_history_phase == TILEFINCH_UPDATE_HISTORY_ERROR) {
        psp_ui_draw_fitted_ui_text(
            pixels, width, height, stride, box.x + 20, box.y + 92,
            tilefinch_ui_text("Could not load releases"), right, text, 1,
            false);
        psp_ui_draw_fitted_ui_text(
            pixels, width, height, stride, box.x + 20, box.y + 115,
            tilefinch_ui_text("Check Wi-Fi, then press X to retry"), right,
            muted, 1, false);
    } else if (count == 0) {
        psp_ui_draw_fitted_ui_text(
            pixels, width, height, stride, box.x + 20, box.y + 92,
            tilefinch_ui_text("No earlier releases found"), right, text, 1,
            false);
    } else {
        const size_t visible_capacity = 6u;
        size_t visible = count < visible_capacity
            ? count : visible_capacity;
        size_t start = 0;
        if (ui->data_options_selection >= visible)
            start = ui->data_options_selection - visible + 1u;
        if (start + visible > count) start = count - visible;
        if (count > visible) {
            char range[16];
            snprintf(range, sizeof(range), "%u-%u of %u",
                     (unsigned) start + 1u,
                     (unsigned) (start + visible), (unsigned) count);
            psp_ui_draw_text_with_font(
                pixels, width, height, stride,
                box.x + box.width - 82, box.y + 16,
                range, 14, box.x + box.width - 14,
                muted, 1, NULL, false);
        }
        for (size_t row = 0; row < visible; row++) {
            size_t index = start + row;
            int y = box.y + 68 + (int) row * 27;
            bool selected = index == ui->data_options_selection;
            if (selected) {
                psp_ui_fill_round_rect(
                    pixels, width, height, stride,
                    (UiRect) {box.x + 10, y - 3, box.width - 20, 24},
                    PSP_THEME_RADIUS_CHIP, PSP_THEME_SURFACE, 4);
                psp_ui_fill_rect(
                    pixels, width, height, stride,
                    (UiRect) {box.x + 10, y - 3, 3, 24}, accent, 4);
            }
            char label[24];
            snprintf(label, sizeof(label), "Tilefinch %s",
                     ui->update_history_versions[index]);
            psp_ui_draw_text_with_font(
                pixels, width, height, stride, box.x + 20, y,
                label, 22, box.x + box.width - 14,
                selected ? text : PSP_THEME_TEXT_BODY,
                1, NULL, false);
        }
    }
    const char *hint = ui->update_history_phase
            == TILEFINCH_UPDATE_HISTORY_ERROR
        ? tilefinch_ui_text("X Retry   O Back")
        : count != 0 ? tilefinch_ui_text("X Select   O Back") : tilefinch_ui_text("O Back");
    psp_ui_draw_fitted_ui_text(
        pixels, width, height, stride, box.x + 16,
        box.y + box.height - 18, hint,
        box.x + box.width - 14, muted, 1, false);
}

/* "812 KB", "1.4 MB", "3.2 GB": one decimal once past a megabyte. */
void psp_ui_format_bytes(char *out, size_t capacity, uint64_t bytes)
{
    if (bytes < 1024u * 1024u) {
        snprintf(out, capacity, "%u KB",
                 (unsigned) ((bytes + 1023u) / 1024u));
        return;
    }
    const char *unit = "MB";
    uint64_t scale = 1024u * 1024u;
    if (bytes >= scale * 1024u) {
        unit = "GB";
        scale *= 1024u;
    }
    unsigned tenths = (unsigned) ((bytes * 10u + scale / 2u) / scale);
    snprintf(out, capacity, "%u.%u %s", tenths / 10u, tenths % 10u, unit);
}

/* One display line of Site data & storage; a heading has row -1 and the
   empty-list note -2. */
typedef struct {
    const char *label;
    int row;
} UiSiteDataLine;

static TILEFINCH_OUT_OF_LINE void draw_site_data(
    const PspUiState *ui, uint16_t *pixels, int width, int height,
    int stride, uint16_t accent, uint16_t text, uint16_t muted)
{
    UiRect box = {54, 15, width - 108, 242};
    ui_apply_overlay_motion(ui, &box);
    draw_panel_furniture(pixels, width, height, stride, box, 41, 22);
    const PspUiSiteStorageView *view = ui->site_storage;
    const char *title = tilefinch_ui_text("Site data & storage");
    int title_left = box.x + 16, title_right = box.x + box.width - 14;
    int title_y = box.y + 14, free_y = box.y + 19;
    if (view != NULL && view->stick_free[0] != '\0') {
        /* The free space sits right of the title; when even a compact
           title would not fit beside it, the two take a line each. */
        int free_width = psp_ui_chrome_text_width_bytes(
            view->stick_free, strlen(view->stick_free), 1, false);
        if (psp_ui_chrome_text_width_bytes(title, strlen(title), 1, true)
            > title_right - title_left - free_width - 10) {
            title_y = box.y + 4;
            free_y = box.y + 20;
        } else {
            title_right -= free_width + 10;
        }
        psp_ui_draw_text_right_aligned(
            pixels, width, height, stride, box.x + box.width - 14,
            free_y, view->stick_free, TILEFINCH_UI_TRANSLATION_BYTES,
            muted, 1, false);
    }
    psp_ui_draw_fitted_ui_text(pixels, width, height, stride, title_left, title_y,
                        title, title_right, text,
                        title_y == box.y + 14 ? 2 : 1, true);
    enum {
        LINE_LIMIT = 4 + PSP_UI_SITE_STORAGE_ROW_LIMIT + 1
            + UI_SITE_DATA_FIXED_ROWS
    };
    UiSiteDataLine lines[LINE_LIMIT];
    size_t count = 0;
    size_t sites = psp_ui_site_data_sites(ui);
    lines[count++] = (UiSiteDataLine) {"SITES", -1};
    if (sites == 0)
        lines[count++] = (UiSiteDataLine) {"No site is storing data", -2};
    for (size_t at = 0; at < sites; at++)
        lines[count++] = (UiSiteDataLine) {view->rows[at].origin,
                                             (int) at};
    static const char *const fixed[UI_SITE_DATA_FIXED_ROWS] = {
        "Offer Memory Stick", "Save RAM storage at exit", "Memory cache",
        "Disk cache", "Keep compiled scripts", "Clear HTTP caches",
        "Clear compiled scripts", "Clear cookies", "Clear local storage",
        "Clear session storage"
    };
    for (size_t at = 0; at < UI_SITE_DATA_FIXED_ROWS; at++) {
        if (at == UI_SITE_DATA_OFFER)
            lines[count++] = (UiSiteDataLine) {"MEMORY STICK", -1};
        else if (at == UI_SITE_DATA_MEMORY_CACHE)
            lines[count++] = (UiSiteDataLine) {"CACHES", -1};
        else if (at == UI_SITE_DATA_CLEAR_CACHE)
            lines[count++] = (UiSiteDataLine) {"CLEAR ALL SITES", -1};
        lines[count++] = (UiSiteDataLine) {fixed[at], (int) (sites + at)};
    }
    size_t rows = sites + UI_SITE_DATA_FIXED_ROWS;
    size_t selection = ui->data_options_selection < rows
        ? ui->data_options_selection : rows - 1u;
    size_t selected_line = 0;
    for (size_t at = 0; at < count; at++)
        if (lines[at].row == (int) selection) selected_line = at;
    size_t first = selected_line >= UI_SITE_DATA_VISIBLE_LINES
        ? selected_line - UI_SITE_DATA_VISIBLE_LINES + 1u : 0u;
    size_t end = first + UI_SITE_DATA_VISIBLE_LINES < count
        ? first + UI_SITE_DATA_VISIBLE_LINES : count;
    int right = box.x + box.width - 36;
    char live[16], disk[16], compiled[16];
    if (ui->live_cache_kib < 1024u)
        snprintf(live, sizeof(live), "%u KB", ui->live_cache_kib);
    else
        snprintf(live, sizeof(live), "%u MB", ui->live_cache_kib / 1024u);
    snprintf(disk, sizeof(disk), "%u MB", ui->persistent_cache_mb);
    /* On, it shows the Memory Stick space its files use. */
    psp_ui_format_bytes(compiled, sizeof(compiled),
                        (uint64_t) ui->compiled_scripts_kib * 1024u);
    for (size_t at = first; at < end; at++) {
        int line_y = box.y + 49 + (int) (at - first) * 21;
        int row = lines[at].row;
        if (row < 0) {
            psp_ui_draw_fitted_ui_text(pixels, width, height, stride, box.x + 18,
                                line_y + (row == -1 ? 5 : 3),
                                tilefinch_ui_text(lines[at].label), right,
                                row == -1 ? accent : muted,
                                row == -1 ? 1 : 2, false);
            continue;
        }
        bool selected = (size_t) row == selection;
        if (selected)
            psp_ui_fill_round_rect(
                pixels, width, height, stride,
                (UiRect) {box.x + 10, line_y - 4, box.width - 42, 20},
                PSP_THEME_RADIUS_ROW, accent, 4);
        size_t fixed_row = (size_t) row >= sites ? (size_t) row - sites
                                                 : UI_SITE_DATA_FIXED_ROWS;
        bool destructive = fixed_row >= UI_SITE_DATA_CLEAR_CACHE
            && fixed_row < UI_SITE_DATA_FIXED_ROWS;
        bool armed = destructive
            && ui->data_clear_confirmation == (uint8_t) (row + 1);
        uint16_t color = selected ? PSP_THEME_ON_ACCENT
            : (destructive ? PSP_THEME_DANGER : PSP_THEME_TEXT_BODY);
        const char *value = NULL;
        if ((size_t) row < sites) {
            /* The origin is the site's own name; its size and where it is
               kept were translated when the view was filled. */
            const char *detail = view->rows[row].detail;
            int detail_width = psp_ui_chrome_text_width_bytes(
                detail, strlen(detail), 1, false);
            psp_ui_draw_text_right_aligned(
                pixels, width, height, stride, right, line_y + 3,
                detail, TILEFINCH_UI_TRANSLATION_BYTES,
                selected ? PSP_THEME_ON_ACCENT : muted, 1, false);
            psp_ui_draw_host_text(
                pixels, width, height, stride, box.x + 18, line_y,
                lines[at].label, right - detail_width - 10, color, 2,
                false);
            continue;
        }
        if (fixed_row == UI_SITE_DATA_OFFER)
            value = tilefinch_ui_text(ui->site_storage_offers ? "Ask" : "Off");
        else if (fixed_row == UI_SITE_DATA_SAVE_AT_EXIT)
            value = tilefinch_ui_text(ui->persist_local_storage ? "On" : "Off");
        else if (fixed_row == UI_SITE_DATA_MEMORY_CACHE)
            value = live;
        else if (fixed_row == UI_SITE_DATA_DISK_CACHE)
            value = ui->persistent_cache_mb == 0
                ? tilefinch_ui_text("Off") : disk;
        else if (fixed_row == UI_SITE_DATA_COMPILED_SCRIPTS)
            value = !ui->keep_compiled_scripts ? tilefinch_ui_text("Off")
                : ui->compiled_scripts_kib == 0 ? tilefinch_ui_text("On")
                : compiled;
        int label_right = right;
        if (value != NULL) {
            int value_width = psp_ui_chrome_text_width_bytes(
                value, strlen(value), 2, true);
            psp_ui_draw_text_right_aligned(
                pixels, width, height, stride, right, line_y, value,
                TILEFINCH_UI_TRANSLATION_BYTES,
                selected ? PSP_THEME_ON_ACCENT : accent, 2, true);
            label_right = right - value_width - 10;
        }
        /* Both armed rows ask for the same second press. */
        psp_ui_draw_fitted_ui_text(
            pixels, width, height, stride, box.x + 18, line_y,
            tilefinch_ui_text(armed ? "Press X again to confirm"
                                    : lines[at].label),
            label_right, color, 2, false);
    }
    if (first != 0)
        psp_ui_draw_vertical_chevron(pixels, width, height, stride,
                              box.x + box.width - 17, box.y + 52, -1,
                              muted, 3);
    if (end < count)
        psp_ui_draw_vertical_chevron(
            pixels, width, height, stride, box.x + box.width - 17,
            box.y + 52 + ((int) UI_SITE_DATA_VISIBLE_LINES - 1) * 21, 1,
            muted, 3);
    const char *hint = ui->data_clear_confirmation != 0
        ? tilefinch_ui_text("X Confirm clear   O Cancel")
        : selection < sites ? tilefinch_ui_text("X Open   Left/Right change   O Back")
        : selection == sites + UI_SITE_DATA_COMPILED_SCRIPTS
            ? tilefinch_ui_text("Faster revisits; uses Memory Stick space")
            : tilefinch_ui_text("X or Left/Right change   L/R section");
    psp_ui_draw_fitted_ui_text(pixels, width, height, stride, box.x + 16,
              box.y + box.height - 22, hint,
              box.x + box.width - 16, muted, 2, false);
}

static TILEFINCH_OUT_OF_LINE void draw_storage_site(
    const PspUiState *ui, uint16_t *pixels, int width, int height,
    int stride, uint16_t accent, uint16_t text, uint16_t muted)
{
    static const char *const explanations[4] = {
        "Offers the Memory Stick when RAM runs out.",
        "Kept on the Memory Stick across restarts.",
        "Stays in RAM; the Memory Stick is never offered.",
        "On the Memory Stick until you exit."
    };
    const PspUiSiteStorageView *view = ui->site_storage;
    size_t site = ui->data_options_selection;
    UiRect box = {54, 15, width - 108, 242};
    ui_apply_overlay_motion(ui, &box);
    draw_panel_furniture(pixels, width, height, stride, box, 41, 22);
    if (view == NULL || site >= view->count) return;
    const PspUiSiteStorageRow *row = &view->rows[site];
    psp_ui_draw_host_text(pixels, width, height, stride, box.x + 16,
                   box.y + 14, row->origin, box.x + box.width - 14,
                   text, 2, true);
    psp_ui_draw_fitted_ui_text(pixels, width, height, stride, box.x + 18,
                        box.y + 52, row->detail, box.x + box.width - 18,
                        muted, 2, false);
    uint8_t focus = ui->data_clear_confirmation;
    for (size_t at = 0; at < 2u; at++) {
        int line_y = box.y + 84 + (int) at * 26;
        bool selected = (at == 0u) == (focus == 0u);
        if (selected)
            psp_ui_fill_round_rect(
                pixels, width, height, stride,
                (UiRect) {box.x + 10, line_y - 4, box.width - 20, 21},
                PSP_THEME_RADIUS_ROW, accent, 4);
        uint16_t color = selected ? PSP_THEME_ON_ACCENT
            : (at == 1u ? PSP_THEME_DANGER : PSP_THEME_TEXT_BODY);
        if (at == 0u)
            draw_ui_label_value(
                pixels, width, height, stride, box.x + 18,
                box.x + box.width - 18, line_y,
                tilefinch_ui_text("Site storage"),
                tilefinch_ui_text(ui_site_storage_states[row->state & 3u]),
                color, selected ? PSP_THEME_ON_ACCENT : accent, 2);
        else
            psp_ui_draw_fitted_ui_text(
                pixels, width, height, stride, box.x + 18, line_y,
                tilefinch_ui_text(focus == 2u ? "Press X again to confirm"
                                              : "Delete its data"),
                box.x + box.width - 18, color, 2, false);
    }
    psp_ui_draw_fitted_ui_text(pixels, width, height, stride, box.x + 18,
                        box.y + 146,
                        tilefinch_ui_text(explanations[row->state & 3u]),
                        box.x + box.width - 14, muted, 1, false);
    psp_ui_draw_fitted_ui_text(pixels, width, height, stride, box.x + 16,
              box.y + box.height - 22,
              focus == 0u ? tilefinch_ui_text("X or Left/Right change   O Back")
                          : tilefinch_ui_text("X Delete   O Back"),
              box.x + box.width - 16, muted, 2, false);
}

/* The language-pack confirmation, in the Memory Stick offer's panel
   style: the size comes from the signed metadata, never the catalog. */
static TILEFINCH_OUT_OF_LINE void draw_glyph_confirm(
    const PspUiState *ui, uint16_t *pixels, int width, int height,
    int stride, uint16_t text, uint16_t muted)
{
    const TilefinchGlyphPackSpec *spec =
        tilefinch_glyph_pack_spec((TilefinchGlyphPack) ui->glyph_confirm_pack);
    if (spec == NULL) return;
    UiRect box = {50, 66, width - 100, 140};
    ui_apply_overlay_motion(ui, &box);
    draw_panel_furniture(pixels, width, height, stride, box, 41, 22);
    /* The pack's catalog name and its signed size, then the question. */
    char title[128], size[16];
    bool ready = ui->glyph_confirm_phase == PSP_UI_GLYPH_CONFIRM_READY;
    bool failed = ui->glyph_confirm_phase == PSP_UI_GLYPH_CONFIRM_ERROR;
    const char *label = tilefinch_ui_text(spec->label);
    if (ready) {
        psp_ui_format_bytes(size, sizeof(size), ui->glyph_confirm_bytes);
        const char *pieces[] = {label, "  (", size, ")"};
        psp_ui_join_reading_order(title, sizeof(title), pieces, 4u);
    } else {
        snprintf(title, sizeof(title), "%s", label);
    }
    int right = box.x + box.width - 14;
    psp_ui_draw_fitted_ui_text(pixels, width, height, stride, box.x + 16,
                        box.y + 14, title, right, text, 2, true);
    /* A failure's message is stored sentence-cased; the catalog lookup
       ignores case, and its translations are already sentence-cased. */
    const char *body = failed
        ? tilefinch_ui_text(ui->glyph_confirm_message)
        : tilefinch_ui_text(ready ? "Install this font pack?"
                                  : "Checking size...");
    psp_ui_draw_fitted_ui_text(pixels, width, height, stride, box.x + 16,
                        box.y + 54, body, right, PSP_THEME_TEXT_BODY, 2,
                        false);
    if (ready)
        psp_ui_draw_fitted_ui_text(
            pixels, width, height, stride, box.x + 16, box.y + 76,
            tilefinch_ui_text("Signed, verified, kept on the Memory Stick."),
            right, PSP_THEME_TEXT_BODY, 2, false);
    psp_ui_draw_fitted_ui_text(pixels, width, height, stride, box.x + 16,
                        box.y + box.height - 22,
                        tilefinch_ui_text(ready ? "X Install   O Cancel"
                                          : failed ? "O Close" : "O Cancel"),
                        right, muted, 2, false);
}

static TILEFINCH_OUT_OF_LINE void draw_youtube_login_offer(
    const PspUiState *ui, uint16_t *pixels, int width, int height,
    int stride, uint16_t accent, uint16_t text, uint16_t muted)
{
    UiRect box = {24, 24, width - 48, 224};
    ui_apply_overlay_motion(ui, &box);
    psp_ui_draw_panel_shell(pixels, width, height, stride, box);
    const char *lines[] = {
        "Save YouTube login?", "Session cookies, not your password.",
        "Unencrypted on the Memory Stick.", "Anyone with the card may use your login.",
        "Save; ask next time", "Always save; don't ask", "Not now; ask next time", "Never save; don't ask"
    };
    for (unsigned i = 0; i < 8u; i++) {
        char line[TILEFINCH_UI_TRANSLATION_VALUE_BYTES + 4];
        /* The marker points at the choice, from where the line starts. */
        const char *pieces[] = {
            i >= 4u && ui->menu_selection == i - 4u ? "> " : NULL,
            tilefinch_ui_text(lines[i])
        };
        psp_ui_join_reading_order(line, sizeof(line), pieces, 2u);
        int y = i < 4u ? box.y + 14 + (int) i * 23 : box.y + 100 + (int) (i - 4u) * 25;
        /* The chosen answer wears the accent pill, as in the menus. */
        bool chosen = i >= 4u && ui->menu_selection == i - 4u;
        if (chosen)
            psp_ui_fill_round_rect(pixels, width, height, stride,
                            (UiRect) {box.x + 8, y - 4, box.width - 16, 23},
                            PSP_THEME_RADIUS_ROW, accent, 4);
        /* A line too wide at the larger scale (most translations) drops
           to the compact one rather than losing its end. */
        psp_ui_draw_fitted_ui_text(pixels, width, height, stride, box.x + 14, y,
            line, box.x + box.width - 14,
            chosen ? PSP_THEME_ON_ACCENT
                   : (i == 0u || i >= 4u ? text : muted),
            i == 0u || i >= 4u ? 2 : 1, i == 0u);
    }
    /* Circle and Select both answer Not now (psp_ui_menu's Select). */
    psp_ui_draw_fitted_ui_text(pixels, width, height, stride, box.x + 14, box.y + 203,
        tilefinch_ui_text("Up/Down Choose   X Confirm   O/Select Not now"),
        box.x + box.width - 14, muted, 1, false);
}

/* The frame offer (psp_ui_show_heavy_frame_offer), in the interface
   language: the frame's site, its held scripts' size, no time. */
static TILEFINCH_OUT_OF_LINE void draw_heavy_frame_offer(
    const PspUiState *ui, uint16_t *pixels, int width, int height,
    int stride, UiRect box, uint16_t text, uint16_t muted)
{
    int left = box.x + 16, right = box.x + box.width - 14;
    psp_ui_draw_fitted_ui_text(pixels, width, height, stride, left, box.y + 14,
                        tilefinch_ui_text("A frame has a large script"),
                        right, text, 2, true);
    psp_ui_draw_host_text(pixels, width, height, stride, left, box.y + 52,
                   ui->heavy_offer_site, right, text, 2, false);
    char size[16];
    psp_ui_format_bytes(size, sizeof(size), ui->heavy_offer_script_bytes);
    const char *pieces[] = {tilefinch_ui_text("Script size:"), " ", size};
    char line[160];
    psp_ui_join_reading_order(line, sizeof(line), pieces,
                              sizeof(pieces) / sizeof(pieces[0]));
    psp_ui_draw_fitted_ui_text(pixels, width, height, stride, left, box.y + 78,
                        line, right, text, 2, false);
    psp_ui_draw_fitted_ui_text(pixels, width, height, stride, left, box.y + 100,
                        tilefinch_ui_text("It may take a minute or more."),
                        right, text, 2, false);
    psp_ui_draw_fitted_ui_text(pixels, width, height, stride, left, box.y + 126,
                        tilefinch_ui_text("Start it?"), right, text, 2,
                        false);
    psp_ui_draw_fitted_ui_text(pixels, width, height, stride, left, box.y + 152,
                        tilefinch_ui_text("Scripts can run out of PSP memory."),
                        right, muted, 1, false);
    psp_ui_draw_fitted_ui_text(pixels, width, height, stride, left,
                        box.y + box.height - 22,
                        tilefinch_ui_text("X Start   O Not now"), right,
                        muted, 2, false);
}

static TILEFINCH_OUT_OF_LINE void draw_heavy_offer(
    const PspUiState *ui, uint16_t *pixels, int width, int height,
    int stride, uint16_t text, uint16_t muted)
{
    UiRect box = {40, 34, width - 80, 204};
    ui_apply_overlay_motion(ui, &box);
    draw_panel_furniture(pixels, width, height, stride, box, 41, 22);
    if (ui->heavy_offer_frame) {
        draw_heavy_frame_offer(ui, pixels, width, height, stride, box, text,
                               muted);
        return;
    }
    psp_ui_draw_text_bold(pixels, width, height, stride,
                   box.x + 16, box.y + 14, "This site is a large app", 28,
                   text, 2);
    char size[16], line[96];
    psp_ui_format_bytes(size, sizeof(size), ui->heavy_offer_script_bytes);
    int right = box.x + box.width - 14;
    psp_ui_draw_host_text(pixels, width, height, stride, box.x + 16,
                   box.y + 52, ui->heavy_offer_site, right, text, 2, false);
    snprintf(line, sizeof(line), "It needs about %s of script.", size);
    psp_ui_draw_text_with_font(pixels, width, height, stride, box.x + 16,
                        box.y + 78, line, 48, right, PSP_THEME_TEXT_BODY,
                        2, NULL, false);
    if (ui->heavy_offer_seconds >= 60u) {
        snprintf(line, sizeof(line),
                 "It may take about %u min to start.",
                 (unsigned) (ui->heavy_offer_seconds + 30u) / 60u);
    } else {
        snprintf(line, sizeof(line), "It may take about %u s to start.",
                 (unsigned) ui->heavy_offer_seconds);
    }
    psp_ui_draw_text_with_font(pixels, width, height, stride, box.x + 16,
                        box.y + 100, line, 48, right, PSP_THEME_TEXT_BODY,
                        2, NULL, false);
    psp_ui_draw_text_with_font(pixels, width, height, stride, box.x + 16,
                        box.y + 126, "Start it anyway?", 48, right,
                        PSP_THEME_TEXT_BODY, 2, NULL, false);
    psp_ui_draw_text_with_font(pixels, width, height, stride, box.x + 16,
                        box.y + 152,
                        "Large apps can run out of PSP memory.",
                        96, right, muted, 1, NULL, false);
    psp_ui_draw_text(pixels, width, height, stride, box.x + 16,
              box.y + box.height - 22,
              "X This session   Triangle Always   O Not now", 46, muted, 2);
}

static TILEFINCH_OUT_OF_LINE void draw_storage_offer(
    const PspUiState *ui, uint16_t *pixels, int width, int height,
    int stride, uint16_t text, uint16_t muted)
{
    UiRect box = {40, 34, width - 80, 204};
    ui_apply_overlay_motion(ui, &box);
    draw_panel_furniture(pixels, width, height, stride, box, 41, 22);
    psp_ui_draw_text_bold(pixels, width, height, stride,
                   box.x + 16, box.y + 14, "Site storage is full", 28,
                   text, 2);
    char current[16], needed[16], limit[16], line[80];
    psp_ui_format_bytes(current, sizeof(current), ui->storage_offer_current);
    psp_ui_format_bytes(needed, sizeof(needed), ui->storage_offer_needed);
    psp_ui_format_bytes(limit, sizeof(limit), ui->storage_offer_limit);
    int right = box.x + box.width - 14;
    psp_ui_draw_host_text(pixels, width, height, stride, box.x + 16,
                   box.y + 52, ui->storage_offer_origin, right, text, 2,
                   false);
    snprintf(line, sizeof(line), "Stored %s in memory; needs %s.",
             current, needed);
    psp_ui_draw_text_with_font(pixels, width, height, stride, box.x + 16,
                        box.y + 78, line, 48, right, PSP_THEME_TEXT_BODY,
                        2, NULL, false);
    snprintf(line, sizeof(line), "Keep it on the Memory Stick, up to %s?",
             limit);
    psp_ui_draw_text_with_font(pixels, width, height, stride, box.x + 16,
                        box.y + 100, line, 48, right, PSP_THEME_TEXT_BODY,
                        2, NULL, false);
    if (ui->storage_offer_free_known) {
        char free_text[16];
        psp_ui_format_bytes(free_text, sizeof(free_text),
                        (uint64_t) ui->storage_offer_free_kib * 1024u);
        snprintf(line, sizeof(line), "Memory Stick free: %s", free_text);
        psp_ui_draw_text_with_font(pixels, width, height, stride, box.x + 16,
                            box.y + 122, line, 48, right, muted, 2, NULL,
                            false);
    }
    psp_ui_draw_text_with_font(pixels, width, height, stride, box.x + 16,
                        box.y + 148,
                        "The write that ran out failed; reload the page "
                        "if it stops working.",
                        96, right, muted, 1, NULL, false);
    psp_ui_draw_text(pixels, width, height, stride, box.x + 16,
              box.y + box.height - 22,
              "X This session   Triangle Always   O No", 44, muted, 2);
}

static TILEFINCH_OUT_OF_LINE void draw_image_panel(
    const PspUiState *ui, uint16_t *pixels, int width, int height, int stride,
    uint16_t accent, uint16_t text, uint16_t muted)
{
    const PspImagePanel *panel = ui->image_panel;
    if (!panel || width != 480 || height != 272) return;
    if (panel->qr) {
        psp_ui_draw_share_qr(panel->qr, pixels, width, height, stride, accent, true);
        return;
    }
    if (panel->viewing) {
        if (!psp_image_view_paint(&panel->view, panel->rgba, panel->width,
                                  panel->height, pixels, stride)) return;
        if (!panel->menu) {
            psp_image_view_overlay(&panel->view, panel->index + 1, panel->count,
                                   pixels, stride);
            return;
        }
    }
    char dimensions[48];
    snprintf(dimensions, sizeof(dimensions), "%u/%u   %d x %d",
             panel->index + 1, panel->count, panel->view.width, panel->view.height);
    if (panel->info) {
        UiRect box = {58, 66, width - 116, 140};
        draw_panel_furniture(pixels, width, height, stride, box, 44, 24);
        psp_ui_draw_fitted_ui_text(pixels, width, height, stride, box.x + 16, box.y + 15,
            tilefinch_ui_text("Image info"), width - 76, text, 2, true);
        psp_ui_draw_fitted_ui_text(pixels, width, height, stride, box.x + 16, box.y + 70,
            dimensions, width - 76, accent, 2, false);
        psp_ui_draw_fitted_ui_text(pixels, width, height, stride, box.x + 16, box.y + 116,
            tilefinch_ui_text("O Back"), width - 76, muted, 1, false);
        return;
    }
    PspImageChoice items[6];
    const char *labels[6];
    unsigned count = psp_image_menu_items(panel, items);
    for (unsigned i = 0; i < count; ++i) labels[i] = psp_image_menu_label(items[i]);
    draw_routed_list(ui, pixels, width, height, stride,
        panel->message ? panel->message : "View image", dimensions,
        labels, NULL, count, panel->selected, accent, text, muted);
}

static TILEFINCH_OUT_OF_LINE void draw_find(
                      const PspUiState *ui, uint16_t *pixels, int width,
                      int height, int stride, uint16_t panel,
                      uint16_t accent, uint16_t text, uint16_t muted)
{
    const PspUiFindView *view = ui->find_view;
    if (view == NULL) return;
    UiRect box = {14, height - UI_BOTTOM_HEIGHT - 48, width - 28, 42};
    ui_apply_overlay_motion(ui, &box);
    (void) panel;
    psp_ui_draw_panel_shell(pixels, width, height, stride, box);
    psp_ui_draw_panel_hint_bar(pixels, width, height, stride, box, box.y + 26);
    psp_ui_fill_round_edge_bar(pixels, width, height, stride, box,
                        PSP_THEME_RADIUS_PANEL, 4, accent);
    char count[24];
    if (view->match_count == 0) {
        snprintf(count, sizeof(count), "NO MATCHES");
    } else {
        snprintf(count, sizeof(count), "%u / %u%s",
                 (unsigned) view->selected + 1u,
                 (unsigned) view->match_count,
                 view->truncated ? "+" : "");
    }
    psp_ui_draw_text(pixels, width, height, stride, box.x + 13, box.y + 8,
              "FIND", 6, accent, 1);
    psp_ui_draw_text(pixels, width, height, stride, box.x + 54, box.y + 8,
              view->query, 48, text, 1);
    psp_ui_draw_text(pixels, width, height, stride, box.x + box.width - 82,
              box.y + 8, count, 13, PSP_THEME_TEXT_BODY, 1);
    psp_ui_draw_text(pixels, width, height, stride, box.x + 13, box.y + 26,
              view->wrapped
                  ? "WRAPPED  UP/DOWN MATCH  L/R SCROLL"
                  : "UP/DOWN MATCH  L/R SCROLL  X EDIT",
              46, muted, 1);
}

/* Words that stay capitalised when a legacy all-caps status is presented in
   sentence case. Single letters other than the article "A" are button names
   (X, O, L/R) and are kept as well. */
static bool ui_status_word_keeps_case(const char *word, size_t length)
{
    static const char *const kept[] = {
        "ABI", "AP", "CPU", "CSS", "DNS", "GB", "HTML", "HTTP", "HTTPS",
        "ID", "IP", "JS", "KB", "MB", "OK", "OSK", "PSP", "QR", "RAM", "SSL",
        "TLS", "UI", "UMD", "URL", "URLS", "USB", "UTC", "WPA", "XMB"
    };
    if (length == 1) return word[0] != 'A';
    for (size_t at = 0; at < sizeof(kept) / sizeof(kept[0]); at++) {
        if (strlen(kept[at]) == length
            && memcmp(kept[at], word, length) == 0) return true;
    }
    return false;
}

/* Case of a Latin letter the Latin-script catalogs (Spanish, French,
   German, Portuguese) write in their all-caps status translations: ASCII,
   Latin-1 Supplement and Latin Extended-A. 1 is a capital, -1 a small
   letter, 0 anything else; other scripts keep their bytes untouched. */
static int ui_status_latin_case(unsigned codepoint)
{
    if (codepoint >= 'A' && codepoint <= 'Z') return 1;
    if (codepoint >= 'a' && codepoint <= 'z') return -1;
    if (codepoint < 0xc0u || codepoint > 0x17fu || codepoint == 0xd7u
        || codepoint == 0xf7u) return 0;
    if (codepoint < 0x100u) return codepoint < 0xdfu ? 1 : -1;
    if (codepoint == 0x130u || codepoint == 0x178u) return 1;
    if (codepoint == 0x131u || codepoint == 0x138u || codepoint == 0x149u
        || codepoint == 0x17fu) return -1;
    bool odd_capitals = (codepoint >= 0x139u && codepoint <= 0x148u)
        || codepoint >= 0x179u;
    return ((codepoint & 1u) != 0) == odd_capitals ? 1 : -1;
}

/* Lowercases one capital in place. Every Latin-1/Extended-A capital and its
   small letter are both two UTF-8 bytes, so the text keeps its length.
   U+0130 has no single-codepoint small form and stays as written. */
static void ui_status_lowercase_letter(char *letter, unsigned codepoint)
{
    if (codepoint < 0x80u) {
        *letter = (char) tolower((unsigned char) *letter);
        return;
    }
    unsigned lower = codepoint < 0x100u ? codepoint + 0x20u
        : codepoint == 0x178u ? 0xffu
        : codepoint == 0x130u ? codepoint : codepoint + 1u;
    letter[0] = (char) (0xc0u | (lower >> 6));
    letter[1] = (char) (0x80u | (lower & 0x3fu));
}

void psp_ui_status_sentence_case(char *text)
{
    if (text == NULL) return;
    size_t bytes = strlen(text);
    unsigned codepoint = 0;
    for (size_t at = 0; at < bytes;) {
        at += font_utf8_next(text + at, bytes - at, &codepoint);
        if (ui_status_latin_case(codepoint) < 0) return;
    }
    bool first_word = true;
    for (size_t at = 0; at < bytes;) {
        size_t used = font_utf8_next(text + at, bytes - at, &codepoint);
        if (ui_status_latin_case(codepoint) <= 0) {
            at += used;
            continue;
        }
        /* An accented capital continues its word ("TÉLÉCHARGEMENT"); it
           never splits it into separately cased pieces. */
        size_t start = at;
        size_t initial = used;
        while (at < bytes && ui_status_latin_case(codepoint) > 0) {
            at += used;
            if (at < bytes)
                used = font_utf8_next(text + at, bytes - at, &codepoint);
        }
        size_t length = at - start;
        /* "WI-FI" is a trademark spelling, "Wi-Fi": its second half keeps
           a capital initial like the start of a sentence. */
        bool capital_initial = first_word
            || (length == 2 && memcmp(text + start, "FI", 2) == 0
                && start >= 3 && text[start - 1] == '-'
                && toupper((unsigned char) text[start - 3]) == 'W'
                && toupper((unsigned char) text[start - 2]) == 'I');
        if (!ui_status_word_keeps_case(text + start, length)) {
            for (size_t letter = capital_initial ? start + initial : start;
                 letter < at;) {
                size_t letter_bytes = font_utf8_next(
                    text + letter, at - letter, &codepoint);
                ui_status_lowercase_letter(text + letter, codepoint);
                letter += letter_bytes;
            }
        }
        first_word = false;
    }
}

/* The language-pack offer: the toast's shape and motion with a third line
   for the question. Lines step down to scale 1 when the chosen chrome
   scale cannot fit the longest label ("Traditional Chinese"). */
/* The two offer toasts: the language-pack offer and the interface-language
   repair offer. Whole catalog lines, never a sentence built around a name. */
static TILEFINCH_OUT_OF_LINE void draw_offer_toast(
    const PspUiState *ui, uint16_t *pixels, int width, int height,
    int stride, uint16_t accent)
{
    const char *lines[3];
    if (ui->toast_kind == PSP_UI_TOAST_LANGUAGE_REPAIR) {
        const TilefinchUiLanguageSpec *language =
            tilefinch_ui_language_spec(ui->toast_payload);
        if (language == NULL) return;
        /* The English name: the native one may need the missing pack. */
        lines[0] = language->label;
        lines[1] = tilefinch_ui_text(ui->status);
        lines[2] = tilefinch_ui_text("X Open   O Back");
    } else {
        const TilefinchGlyphPackSpec *spec =
            tilefinch_glyph_pack_spec(
                (TilefinchGlyphPack) ui->toast_payload);
        if (spec == NULL) return;
        lines[0] = tilefinch_ui_text(spec->label);
        lines[1] = tilefinch_ui_text(
            "This page needs this language pack. Install it?");
        lines[2] = tilefinch_ui_text(
            "X Install...   Triangle Don't ask again");
    }
    int scale = psp_ui_browser_ui_scale(ui);
    int text_width = 0;
    for (int attempt = 0; attempt < 2; attempt++) {
        text_width = 0;
        for (size_t at = 0; at < 3u; at++) {
            int line = psp_ui_chrome_text_width_bytes(
                lines[at], strlen(lines[at]), scale, at == 0u);
            if (line > text_width) text_width = line;
        }
        if (scale == 1 || text_width <= width - 48) break;
        scale = 1;
    }
    int box_width = text_width + 24;
    if (box_width > width - 24) box_width = width - 24;
    int line_step = scale == 2 ? 22 : 16;
    int box_height = 3 * line_step + (scale == 2 ? 8 : 6);
    int reserved_bottom = psp_ui_bottom_bar_shown(ui) ? psp_ui_browser_bottom_height(ui) : 0;
    UiRect box = { (width - box_width) / 2,
                   height - reserved_bottom - box_height - 8,
                   box_width, box_height };
    unsigned toast_frames = ui->toast_entry_frames;
    if (toast_frames > PSP_THEME_MOTION_TOAST_FRAMES)
        toast_frames = PSP_THEME_MOTION_TOAST_FRAMES;
    box.y += (int) ui_toast_rise[toast_frames];
    psp_ui_fill_round_rect(
        pixels, width, height, stride,
        (UiRect) {box.x + 2, box.y + 3, box.width, box.height},
        PSP_THEME_RADIUS_PANEL, rgb565(0, 0, 0), 2);
    psp_ui_fill_round_rect(pixels, width, height, stride, box,
                    PSP_THEME_RADIUS_PANEL, PSP_THEME_PANEL, 4);
    psp_ui_fill_round_edge_bar(pixels, width, height, stride, box,
                        PSP_THEME_RADIUS_PANEL, 4, accent);
    /* A line that was measured to fit is drawn without a right bound: the
       ellipsis reserve would otherwise clip its last word. */
    int right = text_width <= box.width - 22
        ? 0x3fffffff : box.x + box.width - 10;
    const uint16_t colors[3] = {
        PSP_THEME_TEXT, PSP_THEME_TEXT_BODY, PSP_THEME_TEXT_MUTED
    };
    int y = box.y + (scale == 2 ? 5 : 4);
    for (size_t at = 0; at < 3u; at++) {
        psp_ui_draw_text_with_font(pixels, width, height, stride, box.x + 12,
                            y + (int) at * line_step, lines[at],
                            96, right, colors[at], scale,
                            NULL, at == 0u);
    }
}

/* Bytes of the first `characters` UTF-8 characters of text. */
static size_t ui_utf8_prefix_bytes(const char *text, size_t characters)
{
    size_t bytes = strlen(text), at = 0;
    for (size_t counted = 0; counted < characters && at < bytes; counted++) {
        unsigned codepoint = 0;
        at += font_utf8_next(text + at, bytes - at, &codepoint);
    }
    return at;
}

/* The space at which a toast too long for one line wraps: the last one
   that leaves the first line within `maximum` characters and `limit`
   pixels. Visual-order RTL text reads from its right end, so there it is
   the first space whose right part fits. Only single spaces break; NULL
   when the text fits or has no usable space. */
static char *ui_toast_wrap_space(char *text, size_t maximum, int limit,
                                 int scale, bool right_to_left)
{
    size_t bytes = strlen(text);
    size_t total = psp_ui_utf8_character_count(text, bytes);
    int total_width = psp_ui_chrome_text_width_bytes(text, bytes, scale, false);
    if (total <= maximum && total_width <= limit) return NULL;
    char *chosen = NULL;
    size_t characters = 0;
    int line_width = 0;
    for (size_t at = 0; at < bytes;) {
        unsigned codepoint = 0;
        size_t consumed = 0;
        size_t used = psp_ui_text_next_glyph(
            text + at, bytes - at, &codepoint, &consumed);
        if (used == 0) break;
        int advance = psp_ui_chrome_glyph_advance(codepoint, scale, false);
        bool breakable = codepoint == ' ' && at > 0 && at + 1u < bytes
            && text[at + 1u] != ' ' && text[at - 1u] != ' ';
        if (breakable && right_to_left) {
            if (total - characters - 1u <= maximum
                && total_width - line_width - advance <= limit)
                return text + at;
        } else if (breakable) {
            if (characters > maximum || line_width > limit) break;
            chosen = text + at;
        }
        characters += consumed;
        line_width += advance;
        at += used;
    }
    return chosen;
}

/* Appends one status line's display text at output + at: its catalog
   value, or for a line ending in a progress count (" 45%"), the value of
   the text before the count followed by the count as is. A line with no
   key stays English. Returns the new end. */
static size_t ui_toast_append_line(char *output, size_t capacity, size_t at,
                                   char *line, bool *translated)
{
    const char *value = tilefinch_ui_text(line);
    const char *count = "";
    char *space = strrchr(line, ' ');
    if (value == line && space != NULL && space != line
        && space[1] >= '0' && space[1] <= '9') {
        const char *digit = space + 1;
        while (*digit >= '0' && *digit <= '9') digit++;
        if (digit[0] == '%' && digit[1] == '\0') {
            *space = '\0';
            value = tilefinch_ui_text(line);
            *space = ' ';
            if (value != line) count = space;
            else value = line;
        }
    }
    if (translated != NULL) *translated = value != line;
    /* The count stays where the line reads to: on the left of a
       right-to-left value. */
    const char *pieces[] = {value, count[0] == ' ' ? " " : NULL,
                            count[0] == ' ' ? count + 1 : NULL};
    if (at >= capacity) return at;
    psp_ui_join_reading_order(output + at, capacity - at, pieces, 3u);
    return at + strlen(output + at);
}

/* The toast's display text: callers keep a stable English status for
   progress and expiry comparisons, so it is translated here, one line at a
   time (a catalog key holds no line break). True when its first line came
   from the catalog. */
static bool ui_toast_presentation(const char *status, char *output,
                                  size_t capacity)
{
    char english[PSP_UI_STATUS_CAPACITY];
    copy_string(english, sizeof(english), status);
    char *second = strchr(english, '\n');
    if (second != NULL) *second++ = '\0';
    bool translated = false;
    size_t at = ui_toast_append_line(output, capacity, 0, english,
                                     &translated);
    if (second != NULL && at + 1u < capacity) {
        output[at++] = '\n';
        output[at] = '\0';
        (void) ui_toast_append_line(output, capacity, at, second, NULL);
    }
    return translated;
}

static void draw_toast(const PspUiState *ui, uint16_t *pixels, int width,
                       int height, int stride, uint16_t panel,
                       uint16_t accent, uint16_t text)
{
    if (ui->toast_frames == 0 || ui->status[0] == '\0') return;
    /* A menu's own feedback shows over it; a page toast raised before the
       menu opened waits until the page is back. */
    if (ui->screen != PSP_UI_SCREEN_PAGE && ui->toast_on_page) return;
    if (ui->toast_kind == PSP_UI_TOAST_VIDEO_DETAILS) {
        /* Every progress presentation shows the same selected row. Use a
           fixed strip, not three text measurement passes and a blended
           shadow per frame. The existing native Circle route cancels it. */
        int scale = psp_ui_browser_ui_scale(ui), line = scale == 2 ? 22 : 16;
        int bottom = height - (psp_ui_bottom_bar_shown(ui) ? psp_ui_browser_bottom_height(ui) : 0);
        int top = bottom - 3 * line - 8;
        psp_ui_fill_rect(pixels, width, height, stride, (UiRect){0,top,width,bottom-top}, panel, 4);
        psp_ui_fill_rect(pixels, width, height, stride, (UiRect){0,top,width,1}, accent, 4);
        psp_ui_draw_page_text(pixels,width,height,stride,12,top+4,ui->video_details.title,
                            48,width-12,text,scale,NULL,true);
        psp_ui_draw_page_text(pixels,width,height,stride,12,top+4+line,ui->video_details.channel,
                            24,width-12,PSP_THEME_TEXT_BODY,scale,NULL,false);
        char controls[288];
        const char *cancel = tilefinch_ui_text("O Cancel");
        if (ui->cursor_visible) copy_string(controls, sizeof(controls), cancel);
        else snprintf(controls, sizeof(controls), "%s    %s", tilefinch_ui_text("X PLAY"), cancel);
        psp_ui_draw_text_with_font(pixels,width,height,stride,12,top+4+2*line,controls,
                            64,width-12,PSP_THEME_TEXT_MUTED,scale,NULL,false);
        return;
    }
    if (ui->toast_kind == PSP_UI_TOAST_GLYPH_OFFER
        || ui->toast_kind == PSP_UI_TOAST_LANGUAGE_REPAIR) {
        if (ui->screen == PSP_UI_SCREEN_PAGE
            || (ui->screen == PSP_UI_SCREEN_HOME
                && ui->toast_kind == PSP_UI_TOAST_LANGUAGE_REPAIR))
            draw_offer_toast(ui, pixels, width, height, stride, accent);
        return;
    }
    /* Two catalog values of at most 256 bytes, in practice far shorter. */
    char presented[384];
    bool translated = ui_toast_presentation(
        ui->status, presented, sizeof(presented));
    psp_ui_status_sentence_case(presented);
    char *embedded_second_line = strchr(presented, '\n');
    const char *second_line = embedded_second_line;
    if (embedded_second_line != NULL) {
        *embedded_second_line++ = '\0';
        second_line = embedded_second_line;
        /* Toasts intentionally support one explanatory continuation line.
           Flatten any later line break rather than letting an error grow an
           unbounded modal over the page. */
        char *extra_line = strchr(embedded_second_line, '\n');
        if (extra_line != NULL) *extra_line = ' ';
    }
    if (ui->toast_kind == PSP_UI_TOAST_TLS)
        second_line = ui_tls_guidance_text(ui->toast_payload);
    else if (ui->toast_kind == PSP_UI_TOAST_WIFI_SIGN_IN)
        second_line = tilefinch_ui_text("X Open Wi-Fi sign-in  O Cancel");
    else if (ui->toast_kind == PSP_UI_TOAST_HEAVY_SCRIPTS)
        second_line = tilefinch_ui_text("X Stop page scripts  O Keep reading");
    else if (ui->toast_kind == PSP_UI_TOAST_SCRIPTS_OFF_OFFER)
        second_line = tilefinch_ui_text("Load without scripts?  X Yes  O No");
    else if (ui->toast_kind == PSP_UI_TOAST_BASIC_DEFAULT)
        second_line = tilefinch_ui_text("X Try full page  O Keep Basic view");
    bool multiline = second_line != NULL && second_line[0] != '\0';
    int scale = psp_ui_browser_ui_scale(ui);
    size_t viewport_maximum = width > 48
        ? (size_t) (width - 48) / (size_t) (6 * scale)
        : 1u;
    const char *first_line = presented;
    if (!multiline) {
        /* A status longer than one line (a long key, or its translation)
           wraps at a space into the explanatory second line rather than
           losing its end, often the action, to the ellipsis. */
        size_t single_maximum = scale == 2
            ? PSP_UI_LARGE_TOAST_CHARACTER_LIMIT : 56u;
        if (single_maximum > viewport_maximum)
            single_maximum = viewport_maximum;
        bool right_to_left = translated && psp_ui_chrome_right_to_left();
        char *space = ui_toast_wrap_space(
            presented, single_maximum, width - 48, scale, right_to_left);
        if (space != NULL) {
            *space = '\0';
            /* Visual-order RTL text starts its sentence at the right. */
            first_line = right_to_left ? space + 1 : presented;
            second_line = right_to_left ? presented : space + 1;
            multiline = true;
        }
    }
    if (multiline && scale > 1) {
        size_t first_length = strlen(first_line);
        size_t second_length = strlen(second_line);
        int first_scaled = psp_ui_chrome_text_width_bytes(
            first_line, first_length, scale, false);
        int second_scaled = psp_ui_chrome_text_width_bytes(
            second_line, second_length, scale, false);
        if (first_scaled > width - 48 || second_scaled > width - 48)
            scale = 1;
    }
    /* Derive the final text capacity from the actual toast interior. Large
       single-line status remains conservatively cell-bounded. A multiline
       diagnostic gets a slightly longer bound when the proportional face's
       measured pixels fit, and falls back to the cell bound on a narrow
       surface. */
    size_t preferred_maximum = multiline
        ? PSP_UI_MULTILINE_TOAST_CHARACTER_LIMIT
        : (scale == 2 ? PSP_UI_LARGE_TOAST_CHARACTER_LIMIT : 56u);
    size_t maximum = preferred_maximum;
    if (!multiline && maximum > viewport_maximum)
        maximum = viewport_maximum;
    /* Limits count characters, as psp_ui_draw_text does; a translation's
       multibyte characters are measured whole. ASCII is unchanged. */
    size_t first_characters = psp_ui_utf8_character_count(
        first_line, strlen(first_line));
    size_t second_characters = second_line == NULL ? 0u
        : psp_ui_utf8_character_count(second_line, strlen(second_line));
    size_t characters = first_characters > second_characters
        ? first_characters : second_characters;
    if (characters > maximum) characters = maximum;
    int first_width = psp_ui_chrome_text_width_bytes(
        first_line, ui_utf8_prefix_bytes(first_line, maximum),
        scale, false);
    int second_width = second_line == NULL ? 0 : psp_ui_chrome_text_width_bytes(
        second_line, ui_utf8_prefix_bytes(second_line, maximum),
        scale, false);
    int text_width = first_width > second_width ? first_width : second_width;
    if (multiline && text_width > width - 48) {
        maximum = preferred_maximum < viewport_maximum
            ? preferred_maximum : viewport_maximum;
        first_width = psp_ui_chrome_text_width_bytes(
            first_line, ui_utf8_prefix_bytes(first_line, maximum),
            scale, false);
        second_width = second_line == NULL ? 0 : psp_ui_chrome_text_width_bytes(
            second_line, ui_utf8_prefix_bytes(second_line, maximum),
            scale, false);
        text_width = first_width > second_width ? first_width : second_width;
    }
    int box_width = multiline
        ? text_width + 24 : (int) characters * 6 * scale + 24;
    /* Translated text can be wider than its character cells: grow the
       panel only when the text would otherwise cross its right edge. */
    if (box_width < text_width + 12) box_width = text_width + 24;
    if (box_width > width - 24) box_width = width - 24;
    int reserved_bottom = ui->screen == PSP_UI_SCREEN_PAGE
                           && psp_ui_bottom_bar_shown(ui)
        ? psp_ui_browser_bottom_height(ui)
        : (psp_ui_screen_is_native_surface(ui->screen)
               ? UI_SURFACE_HINT_HEIGHT : 0);
    int box_height = multiline
        ? (scale == 2 ? 52 : 38) : (scale == 2 ? 32 : 23);
    UiRect box = { (width - box_width) / 2,
                   height - reserved_bottom - box_height - 8,
                   box_width, box_height };
    unsigned toast_frames = ui->toast_entry_frames;
    if (toast_frames > PSP_THEME_MOTION_TOAST_FRAMES)
        toast_frames = PSP_THEME_MOTION_TOAST_FRAMES;
    box.y += (int) ui_toast_rise[toast_frames];
    (void) panel;
    (void) text;
    psp_ui_fill_round_rect(
        pixels, width, height, stride,
        (UiRect) {box.x + 2, box.y + 3, box.width, box.height},
        PSP_THEME_RADIUS_PANEL, rgb565(0, 0, 0), 2);
    psp_ui_fill_round_rect(pixels, width, height, stride, box,
                    PSP_THEME_RADIUS_PANEL, PSP_THEME_PANEL, 4);
    psp_ui_fill_round_edge_bar(pixels, width, height, stride, box,
                        PSP_THEME_RADIUS_PANEL, 4, accent);
    int first_y = box.y + (multiline
        ? (scale == 2 ? 5 : 4) : (scale == 2 ? 9 : 8));
    psp_ui_draw_text(pixels, width, height, stride, box.x + 12, first_y,
              first_line, maximum, PSP_THEME_TEXT, scale);
    if (multiline) {
        psp_ui_draw_text(
            pixels, width, height, stride, box.x + 12,
            box.y + (scale == 2 ? 27 : 20), second_line, maximum,
            PSP_THEME_TEXT, scale);
    }
}

typedef struct {
    const PspUiState *ui;
    uint16_t *pixels;
    int width;
    int height;
    int stride;
    UiChromePalette palette;
} PspUiCompositeContext;

#if defined(TILEFINCH_PSP_UI_TIMING) && defined(__PSP__)
static PspUiCompositeTiming psp_ui_validation_timing;
#endif

/* Native surfaces are common during a session but absent from the steady
   browser frame. Keep their substantial painters out of the browser's
   instruction-cache footprint without mislabeling them as cold code. */
static TILEFINCH_OUT_OF_LINE void psp_ui_composite_native(
    const PspUiCompositeContext *context)
{
    const PspUiState *ui = context->ui;
    UiSurfaceAccent surface_accent = psp_ui_surface_accent(
        (BrowserChromeTheme) ui->chrome_theme);
    if (ui->screen == PSP_UI_SCREEN_HOME) {
        psp_ui_draw_home(ui, context->pixels, context->width, context->height,
                  context->stride, surface_accent);
    } else {
        psp_ui_draw_collections(ui, context->pixels, context->width,
                         context->height, context->stride, surface_accent);
    }
    psp_ui_draw_cursor(ui, context->pixels, context->width, context->height,
                context->stride, surface_accent.accent);
    draw_toast(ui, context->pixels, context->width, context->height,
               context->stride, PSP_THEME_PANEL, surface_accent.accent,
               PSP_THEME_TEXT);
}

/*
 * The panels that mirror for a right-to-left interface language: lists moved
 * through with Up and Down, and the questions asked in the same panel family.
 * The bars, HOME and Collections (pointer targets and a grid moved through
 * with Left and Right), the keyboard, find, a page's own dialog (which sets
 * itself by its text) and the player's tabs (L and R) keep their geometry.
 */
static bool ui_screen_mirrors(PspUiScreen screen)
{
    switch (screen) {
        case PSP_UI_SCREEN_MENU:
        case PSP_UI_SCREEN_TABS:
        case PSP_UI_SCREEN_OPTIONS:
        case PSP_UI_SCREEN_OPTION_ITEMS:
        case PSP_UI_SCREEN_EXPERIMENTAL_OPTIONS:
        case PSP_UI_SCREEN_THEME_OPTIONS:
        case PSP_UI_SCREEN_GLYPH_OPTIONS:
        case PSP_UI_SCREEN_VIDEO_LANGUAGE_OPTIONS:
        case PSP_UI_SCREEN_DATA_OPTIONS:
        case PSP_UI_SCREEN_STORAGE_SITE:
        case PSP_UI_SCREEN_STORAGE_OFFER:
        case PSP_UI_SCREEN_GLYPH_OFFER:
        case PSP_UI_SCREEN_HEAVY_OFFER:
        case PSP_UI_SCREEN_YOUTUBE_LOGIN:
        case PSP_UI_SCREEN_UPDATE:
        case PSP_UI_SCREEN_UPDATE_VERSIONS:
        case PSP_UI_SCREEN_PAGE_TOOLS:
        case PSP_UI_SCREEN_SHARE:
        case PSP_UI_SCREEN_SITE_CONTROLS:
        case PSP_UI_SCREEN_PAGE_INFORMATION:
        case PSP_UI_SCREEN_ZIP_INSTALL:
        case PSP_UI_SCREEN_MICROPHONE_PROMPT:
        case PSP_UI_SCREEN_FILE_DOWNLOAD:
        case PSP_UI_SCREEN_FAILURE_RECOVERY:
        case PSP_UI_SCREEN_HELP:
        case PSP_UI_SCREEN_HELP_DETAIL:
            return true;
        default:
            return false;
    }
}

static TILEFINCH_OUT_OF_LINE void draw_context_menu(
    const PspUiCompositeContext *context)
{
    const PspContextMenu *menu = context->ui->context_menu;
    if (!menu) return;
    if (psp_ui_chrome_right_to_left()) psp_ui_mirror_axis = context->width;
    draw_routed_list(context->ui, context->pixels, context->width,
                     context->height, context->stride, menu->title, menu->address,
                     menu->labels, NULL, menu->count, menu->selected,
                     context->palette.accent, context->palette.text,
                     context->palette.muted);
    psp_ui_mirror_axis = 0;
}

/* This is the resident browser-composition core. Mode-specific painters are
   deliberately out of line; their order here remains the visible z-order. */
static TILEFINCH_OUT_OF_LINE void psp_ui_composite_overlay_screen(
    const PspUiCompositeContext *context)
{
    const PspUiState *ui = context->ui;
    uint16_t *pixels = context->pixels;
    int width = context->width;
    int height = context->height;
    int stride = context->stride;
    uint16_t panel = context->palette.panel;
    uint16_t accent = context->palette.accent;
    uint16_t text = context->palette.text;
    uint16_t muted = context->palette.muted;

    /* The panels are centred, so the surface's own middle is their axis. */
    if (ui_screen_mirrors(ui->screen) && psp_ui_chrome_right_to_left())
        psp_ui_mirror_axis = width;
    if (ui->screen == PSP_UI_SCREEN_MENU) {
        draw_menu(ui, pixels, width, height, stride, panel, accent, text,
                  muted);
    }
    if (ui->screen == PSP_UI_SCREEN_UPDATE) {
        draw_update(
            ui, pixels, width, height, stride, panel, accent, text, muted);
    } else if (ui->screen == PSP_UI_SCREEN_UPDATE_VERSIONS) {
        draw_update_versions(
            ui, pixels, width, height, stride, accent, text, muted);
    } else if (ui->screen == PSP_UI_SCREEN_EXPERIMENTAL_OPTIONS) {
        draw_experimental_options(
            ui, pixels, width, height, stride, panel, accent, text, muted);
    } else if (ui->screen == PSP_UI_SCREEN_THEME_OPTIONS) {
        draw_theme_options(
            ui, pixels, width, height, stride, accent, text, muted);
    } else if (ui->screen == PSP_UI_SCREEN_GLYPH_OPTIONS) {
        draw_glyph_options(
            ui, pixels, width, height, stride, panel, accent, text, muted);
    } else if (ui->screen == PSP_UI_SCREEN_VIDEO_LANGUAGE_OPTIONS) {
        draw_video_language_options(
            ui, pixels, width, height, stride, panel, accent, text, muted);
    } else if (ui->screen == PSP_UI_SCREEN_DATA_OPTIONS) {
        draw_site_data(
            ui, pixels, width, height, stride, accent, text, muted);
    } else if (ui->screen == PSP_UI_SCREEN_STORAGE_SITE) {
        draw_storage_site(
            ui, pixels, width, height, stride, accent, text, muted);
    } else if (ui->screen == PSP_UI_SCREEN_STORAGE_OFFER) {
        draw_storage_offer(ui, pixels, width, height, stride, text, muted);
    } else if (ui->screen == PSP_UI_SCREEN_GLYPH_OFFER) {
        draw_glyph_confirm(ui, pixels, width, height, stride, text, muted);
    } else if (ui->screen == PSP_UI_SCREEN_HEAVY_OFFER) {
        draw_heavy_offer(ui, pixels, width, height, stride, text, muted);
    } else if (ui->screen == PSP_UI_SCREEN_YOUTUBE_LOGIN) {
        draw_youtube_login_offer(ui, pixels, width, height, stride, accent,
                                 text, muted);
    } else if (ui->screen == PSP_UI_SCREEN_OPTIONS) {
        draw_options(ui, pixels, width, height, stride, panel, accent, text,
                     muted);
    } else if (ui->screen == PSP_UI_SCREEN_OPTION_ITEMS) {
        draw_option_items(ui, pixels, width, height, stride, panel, accent,
                          text, muted);
    } else if (ui->screen == PSP_UI_SCREEN_PAGE_TOOLS) {
        draw_page_tools(
            ui, pixels, width, height, stride, accent, text, muted);
    } else if (ui->screen == PSP_UI_SCREEN_SHARE) {
        draw_share_menu(ui, pixels, width, height, stride, accent, text, muted);
    } else if (ui->screen == PSP_UI_SCREEN_SITE_CONTROLS) {
        draw_site_controls(
            ui, pixels, width, height, stride, accent, text, muted);
    } else if (ui->screen == PSP_UI_SCREEN_PAGE_INFORMATION) {
        draw_page_information(
            ui, pixels, width, height, stride, accent, text, muted);
    } else if (ui->screen == PSP_UI_SCREEN_ZIP_INSTALL) {
        draw_zip_install(ui, pixels, width, height, stride, accent, text, muted);
    } else if (ui->screen == PSP_UI_SCREEN_PAGE_DIALOG) {
        draw_page_dialog(ui, pixels, width, height, stride, text, muted);
    } else if (ui->screen == PSP_UI_SCREEN_MICROPHONE_PROMPT) {
        draw_microphone_prompt(ui, pixels, width, height, stride, accent,
                               text, muted);
    } else if (ui->screen == PSP_UI_SCREEN_FILE_DOWNLOAD) {
        draw_file_download(ui, pixels, width, height, stride, accent, text, muted);
    } else if (ui->screen == PSP_UI_SCREEN_OFFLINE_APP_PREVIEW) {
        draw_offline_app_preview(
            ui, pixels, width, height, stride, accent, text, muted);
    } else if (ui->screen == PSP_UI_SCREEN_FAILURE_RECOVERY) {
        draw_failure_recovery(
            ui, pixels, width, height, stride, accent, text, muted);
    } else if (ui->screen == PSP_UI_SCREEN_HELP) {
        draw_help(ui, pixels, width, height, stride, accent, text, muted);
    } else if (ui->screen == PSP_UI_SCREEN_HELP_DETAIL) {
        draw_help_detail(
            ui, pixels, width, height, stride, accent, text, muted);
    }
    if (ui->screen == PSP_UI_SCREEN_TABS) {
        draw_tabs(ui, pixels, width, height, stride, panel, accent, text,
                  muted);
    } else if (ui->screen == PSP_UI_SCREEN_TEXT_ENTRY) {
        psp_ui_draw_text_entry(
            ui, pixels, width, height, stride,
            panel, accent, text, muted);
    } else if (ui->screen == PSP_UI_SCREEN_FIND) {
        draw_find(ui, pixels, width, height, stride,
                  panel, accent, text, muted);
    }
    psp_ui_mirror_axis = 0;
}

static TILEFINCH_OUT_OF_LINE void psp_ui_composite_browser(
    const PspUiCompositeContext *context)
{
    const PspUiState *ui = context->ui;
    uint16_t *pixels = context->pixels;
    int width = context->width;
    int height = context->height;
    int stride = context->stride;
    uint16_t panel = context->palette.panel;
    uint16_t accent = context->palette.accent;
    uint16_t text = context->palette.text;
    uint16_t muted = context->palette.muted;
#if defined(TILEFINCH_PSP_UI_TIMING) && defined(__PSP__)
    uint64_t timing_started_us = (uint64_t) sceKernelGetSystemTimeWide();
    uint64_t timing_focus_us = timing_started_us;
    uint64_t timing_chrome_us = timing_started_us;
    uint64_t timing_cursor_us = timing_started_us;
    uint64_t timing_screen_us = timing_started_us;
    uint64_t timing_toast_us = timing_started_us;
#endif

    if (ui->screen == PSP_UI_SCREEN_SHARE_QR) {
        psp_ui_draw_share_qr(ui->share_qr, pixels, width, height, stride, accent, false);
        return;
    }
    if (ui->screen == PSP_UI_SCREEN_CONTEXT) {
        draw_context_menu(context);
        return;
    }
    if (ui->screen == PSP_UI_SCREEN_SELECT_TEXT) {
        psp_ui_draw_text_picker(ui->selection, pixels, width, height, stride, accent);
        return;
    }
    if (ui->screen == PSP_UI_SCREEN_IMAGE) {
        /* Mirror only native list geometry, not the picture, overview
           rectangle or machine-scannable QR. */
        if (ui->image_panel && ui->image_panel->menu
            && !ui->image_panel->qr && psp_ui_chrome_right_to_left())
            psp_ui_mirror_axis = width;
        draw_image_panel(ui, pixels, width, height, stride, accent, text, muted);
        psp_ui_mirror_axis = 0;
        return;
    }
    if (ui->screen == PSP_UI_SCREEN_DIAGNOSTIC_QR) {
        psp_ui_draw_diagnostic_qr(ui, pixels, width, height, stride, accent);
        return;
    }

    if (ui->screen != PSP_UI_SCREEN_FIND)
        psp_ui_draw_focus(ui, pixels, width, height, stride, accent);
    psp_ui_draw_scrollbar(ui, pixels, width, height, stride, accent);
#if defined(TILEFINCH_PSP_UI_TIMING) && defined(__PSP__)
    timing_focus_us = (uint64_t) sceKernelGetSystemTimeWide();
#endif
    if (ui->chrome_visible) {
        psp_ui_draw_cached_top_bar(ui, pixels, width, height, stride, panel, accent,
                            text, muted);
        if (ui->screen == PSP_UI_SCREEN_PAGE)
            psp_ui_draw_cached_bottom_bar(
                ui, pixels, width, height, stride, panel, accent, text);
    } else if (psp_ui_focus_hint_shown(ui)) {
        /* The same retained rows the full bars use: no new raster work. */
        psp_ui_draw_cached_bottom_bar(
            ui, pixels, width, height, stride, panel, accent, text);
    }
#if defined(TILEFINCH_PSP_UI_TIMING) && defined(__PSP__)
    timing_chrome_us = (uint64_t) sceKernelGetSystemTimeWide();
#endif
    if (ui->screen != PSP_UI_SCREEN_FIND)
        psp_ui_draw_cursor(ui, pixels, width, height, stride, accent);
#if defined(TILEFINCH_PSP_UI_TIMING) && defined(__PSP__)
    timing_cursor_us = (uint64_t) sceKernelGetSystemTimeWide();
#endif
    if (ui->screen != PSP_UI_SCREEN_PAGE)
        psp_ui_composite_overlay_screen(context);
#if defined(TILEFINCH_PSP_UI_TIMING) && defined(__PSP__)
    timing_screen_us = (uint64_t) sceKernelGetSystemTimeWide();
#endif
    if (ui->screen != PSP_UI_SCREEN_TEXT_ENTRY)
        draw_toast(ui, pixels, width, height, stride, panel, accent, text);
#if defined(TILEFINCH_PSP_UI_TIMING) && defined(__PSP__)
    timing_toast_us = (uint64_t) sceKernelGetSystemTimeWide();
#endif
    if (ui->screen == PSP_UI_SCREEN_PAGE)
        psp_ui_draw_loading(ui, pixels, width, height, stride, accent);
#if defined(TILEFINCH_PSP_UI_TIMING) && defined(__PSP__)
    uint64_t timing_finished_us = (uint64_t) sceKernelGetSystemTimeWide();
    uint32_t sequence = psp_ui_validation_timing.sequence + 1u;
    if (sequence == 0) sequence = 1u;
    psp_ui_validation_timing = (PspUiCompositeTiming) {
        .focus_scroll_us = timing_focus_us - timing_started_us,
        .chrome_us = timing_chrome_us - timing_focus_us,
        .cursor_us = timing_cursor_us - timing_chrome_us,
        .screen_us = timing_screen_us - timing_cursor_us,
        .toast_us = timing_toast_us - timing_screen_us,
        .loading_us = timing_finished_us - timing_toast_us,
        .sequence = sequence
    };
#endif
}

#if defined(TILEFINCH_PSP_UI_TIMING) && defined(__PSP__)
bool psp_ui_validation_last_timing(PspUiCompositeTiming *timing)
{
    if (timing == NULL || psp_ui_validation_timing.sequence == 0)
        return false;
    *timing = psp_ui_validation_timing;
    return true;
}
#endif

void psp_ui_composite(const PspUiState *ui, uint16_t *pixels,
                      int width, int height, int stride)
{
    if (ui == NULL || pixels == NULL || width <= 0 || height <= 0
        || stride < width) return;
    /* Settle a pack change before the cached bars compare their keys. */
    (void) psp_ui_chrome_unicode_cache_current();
    PspUiCompositeContext context = {
        .ui = ui,
        .pixels = pixels,
        .width = width,
        .height = height,
        .stride = stride,
        .palette = psp_ui_chrome_palette((BrowserChromeTheme) ui->chrome_theme)
    };
    /* A native surface owns the panel, so page chrome must never run below
       it. The dispatcher is intentionally small; the two child symbols are
       what the PSP hot-path ratchets measure. */
    if (psp_ui_screen_is_native_surface(ui->screen))
        psp_ui_composite_native(&context);
    else
        psp_ui_composite_browser(&context);
    /* Last, over every screen the page or a menu shows. */
    if (tilefinch_media_capture_indicator())
        psp_ui_draw_microphone_indicator(
            pixels, width, height, stride,
            ui->chrome_visible
                && !psp_ui_screen_is_native_surface(ui->screen));
}

void psp_ui_page_dialog_prepare(
    Budget *budget, PspUiPageDialogView *view,
    char message[PSP_UI_PAGE_DIALOG_SHOWN_MESSAGE_BYTES],
    char value[PSP_UI_PAGE_DIALOG_SHOWN_VALUE_BYTES])
{
    /* The dialog box's text width, at the chrome's small scale. */
    enum { WIDTH = 480 - 64 - 24, FIELD_WIDTH = WIDTH - 10, ROWS = 10 };
    if (budget == NULL || view == NULL) return;
    view->right_to_left = false;
    if (view->value != NULL
        && psp_ui_visual_text(budget, view->value, FIELD_WIDTH, 1, NULL, 1u,
                              value, PSP_UI_PAGE_DIALOG_SHOWN_VALUE_BYTES, NULL))
        view->value = value;
    const char *source = view->message;
    if (source == NULL || !text_bidi_maybe_needed(source, strlen(source))) return;
    size_t used = 0;
    unsigned rows = 0;
    bool any = false, right_to_left = false, first = true;
    char piece[PAGE_DIALOG_MESSAGE_BYTES];
    char shown[PSP_UI_PAGE_DIALOG_SHOWN_MESSAGE_BYTES];
    /* A line break the page wrote is a new paragraph. */
    while (rows < ROWS) {
        size_t length = strcspn(source, "\n");
        if (length >= sizeof(piece)) length = sizeof(piece) - 1u;
        memcpy(piece, source, length);
        piece[length] = '\0';
        bool leftward = false;
        size_t room = PSP_UI_PAGE_DIALOG_SHOWN_MESSAGE_BYTES - used;
        if (room < 16u) break;
        if (psp_ui_visual_text(budget, piece, WIDTH, 1, NULL, ROWS - rows,
                               shown, room - 2u, &leftward)) {
            any = true;
        } else {
            /* Plain text: keep it, and let the painter wrap it. */
            snprintf(shown, room - 2u, "%s", piece);
        }
        if (first) right_to_left = leftward;
        first = false;
        size_t added = strlen(shown);
        memcpy(message + used, shown, added);
        used += added;
        for (size_t at = 0; at < added; at++) rows += shown[at] == '\n';
        rows++;
        source += length;
        if (*source != '\n') break;
        source++;
        message[used++] = '\n';
    }
    message[used] = '\0';
    if (!any) return;
    view->message = message;
    view->right_to_left = right_to_left;
}

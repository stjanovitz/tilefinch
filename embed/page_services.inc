/* Native page services; included by view.c to keep the owning view private. */
#include "tilefinch/page_services.h"
#include "tilefinch/browser_services.h"
#include "tilefinch/browser_tab_flow.h"
#include "tilefinch/browser_policy.h"

TilefinchMediaAccess *tilefinch_view_media_access(TilefinchView *v)
{
    if (!active(v)) return NULL;
    v->media.access = (TilefinchMediaAccess) {
        .engine = v->engine,
        .budget = browser_engine_budget(v->engine),
        .session = browser_engine_session(v->engine)
    };
    return &v->media.access;
}

bool tilefinch_view_embed_active(TilefinchView *v)
{
    return active(v) && browser_engine_embed_hop_active(v->engine);
}

TilefinchEmbedTransition tilefinch_view_embed_step(TilefinchView *v, bool visible,
    const char *failure, TilefinchAction *action)
{
    if (!active(v) || !action) return TILEFINCH_EMBED_IDLE;
    switch (browser_engine_embed_hop_poll(v->engine, action)) {
    case BROWSER_EMBED_HOP_READY: return TILEFINCH_EMBED_PLAY;
    case BROWSER_EMBED_HOP_TIMED_OUT: return TILEFINCH_EMBED_TIMEOUT;
    case BROWSER_EMBED_HOP_PLAYING:
        if (!visible)
            return browser_engine_embed_hop_take_return(v->engine)
                ? TILEFINCH_EMBED_RETURN : TILEFINCH_EMBED_IDLE;
        if (failure && browser_engine_embed_hop_take_unavailable(v->engine, failure))
            return TILEFINCH_EMBED_OFFLINE;
        break;
    default: break;
    }
    return TILEFINCH_EMBED_IDLE;
}

bool tilefinch_view_commit_local_html(TilefinchView *v, const char *url,
                                       const char *html, size_t length,
                                       bool record_history, bool reset_style)
{
    if (!active(v) || draft_waiting(v) || !html || !url || length > v->load.document_limit)
        return false;
    if (reset_style) (void)browser_engine_set_user_css(v->engine, "", 0);
    if (!browser_engine_commit_html(v->engine, url, html, length, record_history)) return false;
    invalidate_page_handles(v);
    return true;
}

bool tilefinch_view_start_empty(TilefinchView *v, const char *url)
{
    return active(v) && browser_engine_commit_empty_document(v->engine, url, true)
        && browser_engine_refresh_shell(v->engine);
}

bool tilefinch_view_refresh_page(TilefinchView *v, bool paint_now)
{
    return active(v) && browser_engine_refresh_shell(v->engine)
        && (!paint_now || browser_engine_render_frame(v->engine, NULL));
}

bool tilefinch_view_restore_selection_frame(TilefinchView *v)
{
    return active(v) && v->input.selection && browser_engine_render_frame(v->engine, NULL);
}

TilefinchImageLimits tilefinch_view_image_limits(TilefinchView *v)
{
    const BrowserConfig *config = active(v) ? browser_engine_config(v->engine) : NULL;
    if (!config) return (TilefinchImageLimits){0};
    return (TilefinchImageLimits){config->resources.maximum_image_file_bytes,
                                  config->resources.maximum_decoded_image_bytes};
}

bool tilefinch_view_image_gallery(TilefinchView *v, const TilefinchContextTarget *image,
                                   TilefinchImageGallery *gallery)
{
    return active(v) && image && image->kind == TILEFINCH_IMAGE && gallery &&
           browser_engine_image_gallery(v->engine, image, gallery);
}

bool tilefinch_view_image_preview(TilefinchView *v, const TilefinchImageGallery *gallery,
                                   unsigned index, TilefinchImagePreview *preview)
{
    if (!preview) return false;
    *preview = (TilefinchImagePreview){0};
    if (!active(v) || !gallery || index >= gallery->count ||
        gallery->count > sizeof(gallery->indices) / sizeof(*gallery->indices)) return false;
    const ImageResource *src = browser_engine_gallery_preview(v->engine, gallery, index,
                                                             &preview->target);
    if (!src) return false;
    preview->rgba = src->pixels;
    preview->width = src->width;
    preview->height = src->height;
    preview->source_width = image_resource_intrinsic_width(src);
    preview->source_height = image_resource_intrinsic_height(src);
    if (src->encoded && src->encoded_length <= tilefinch_view_image_limits(v).encoded) {
        preview->encoded = src->encoded;
        preview->encoded_length = src->encoded_length;
        preview->refine_bytes = browser_engine_image_headroom(v->engine);
    }
    return true;
}

bool tilefinch_view_focused_media(TilefinchView *v)
{
    return active(v) && !draft_waiting(v) && browser_engine_focus_on_page_media(v->engine);
}

bool tilefinch_view_entry_text(TilefinchView *v, TilefinchEntryText *entry)
{
    if (!entry) return false;
    entry->url[0] = entry->title[0] = 0;
    return active(v) && browser_engine_current_entry_text(v->engine, entry, NULL);
}

uint64_t tilefinch_view_document_entry(TilefinchView *v, char *url, size_t capacity)
{
    if (!url || !capacity) return 0;
    url[0] = 0;
    return active(v) ? browser_engine_document_entry(v->engine, url, capacity) : 0;
}

bool tilefinch_view_document_matches(TilefinchView *v, const char *url)
{
    char document[TILEFINCH_URL_CAPACITY];
    return active(v) && url && browser_engine_page_document_url(v->engine, document, sizeof(document))
        && !strcmp(document, url);
}

bool tilefinch_view_sync_blocker_exceptions(TilefinchView *v)
{
    if (!active(v) || !v->storage.records) return false;
    const char *sites[CONTENT_BLOCKER_ALLOW_SITE_LIMIT];
    size_t count = tilefinch_settings_content_blocker_allowed_site_count(v->storage.records);
    if (count > CONTENT_BLOCKER_ALLOW_SITE_LIMIT) return false;
    for (size_t i = 0; i < count; i++) {
        sites[i] = tilefinch_settings_content_blocker_allowed_site(v->storage.records, i);
        if (!sites[i]) return false;
    }
    return browser_engine_content_blocker_set_allowed_sites(v->engine, count ? sites : NULL, count);
}

uint64_t tilefinch_view_document_id(TilefinchView *v)
{
    return active(v) ? browser_engine_document_id(v->engine) : 0;
}

bool tilefinch_view_context_target(TilefinchView *v, TilefinchHit hit, int x, int y,
                                   TilefinchContextTarget *out)
{
    BrowserPageTarget t;
    if (!active(v) || !out || (hit != TILEFINCH_AT_FOCUS && hit != TILEFINCH_AT_POINT)
        || !browser_engine_context_target(v->engine, hit == TILEFINCH_AT_POINT, x, y, &t))
        return false;
    *out = t;
    return true;
}

bool tilefinch_view_address_target(TilefinchView *v, TilefinchTargetKind kind,
                                   bool pointing, int x, int y, TilefinchContextTarget *out)
{
    BrowserPageTarget t;
    if (!active(v) || !out || (unsigned)kind > TILEFINCH_IMAGE ||
        !browser_engine_target(v->engine, (BrowserTargetKind)kind, pointing, x, y, &t))
        return false;
    *out = t;
    return true;
}

unsigned tilefinch_view_context_url(TilefinchView *v, const TilefinchContextTarget *target,
                                    char *url, size_t capacity, PageHeading *label)
{
    if (label) *label = (PageHeading){0};
    if (!url || !capacity) return 0;
    url[0] = 0;
    if (!active(v) || !target) return 0;
    BrowserPageTarget t = *target;
    unsigned actions = browser_engine_target_url(v->engine, &t, url, capacity);
    if (actions && label) (void)browser_engine_link_label(v->engine, &t, label);
    return actions;
}

bool tilefinch_view_queue_link(TilefinchView *v, const TilefinchContextTarget *target,
                               size_t *index)
{
    if (!active(v) || !target || !v->tabs.model || v->tabs.temporary) return false;
    BrowserPageTarget t = *target;
    if (!browser_tabs_queue_link(v->tabs.model, v->engine, &v->tabs.transition, &t, index)) return false;
    v->tabs.changed = true;
    return true;
}

bool tilefinch_view_page_snapshot(TilefinchView *v, TilefinchPageSnapshot *page,
                                  TilefinchInteraction *interaction)
{
    if (!active(v) || !page || !browser_engine_view_snapshot(v->engine, page)) return false;
    if (interaction) {
        *interaction = (TilefinchInteraction){
            .document = browser_engine_document_id(v->engine),
            .cursor = (TilefinchCursor)browser_engine_pointer_cursor(v->engine),
            .scrollbar_width = (unsigned)browser_engine_root_scrollbar_width(v->engine),
            .can_jump_back = browser_engine_outline_can_back(v->engine),
            .images_manual = !page->loading && browser_engine_images_on_demand(v->engine)
        };
    }
    return true;
}

TilefinchSiteSummary tilefinch_view_site_summary(TilefinchView *v, const char *url,
                                                 bool usage)
{
    if (!active(v) || !url) return (TilefinchSiteSummary){0};
    BrowserSitePolicy policy = browser_engine_site_policy(v->engine, url);
    TilefinchSiteSummary result = {.mixed_content = policy.mixed_content,
        .storage_tier = policy.storage_tier, .insecure_audio = policy.insecure_audio};
    ContentBlockerMetrics blocker;
    if (browser_engine_content_blocker_metrics(v->engine, &blocker)) {
        result.blocker_available = true;
        result.blocker_mode = blocker.mode;
        result.allowed_sites = blocker.allowed_site_count;
    }
    BrowserSiteDataUsage data;
    if (usage && browser_engine_site_data_usage(v->engine, url, &data)) {
        result.cookie_count = data.cookie_count;
        result.storage_count = data.local_storage_count + data.session_storage_count;
        result.data_bytes = data.cookie_bytes + data.storage_bytes;
    }
    return result;
}

const PageToolsView *tilefinch_view_tools(TilefinchView *v, bool feeds, unsigned *resume)
{
    if (resume) *resume = 0;
    if (!active(v)) return NULL;
    bool ready = !browser_engine_navigation_pending(v->engine);
    const PageToolsView *tools = browser_engine_page_tools(v->engine, ready && feeds);
    if (resume && ready && v->storage.records && tilefinch_settings_reading_enabled(v->storage.records)) {
        ReadingPosition now = browser_engine_reading_position(v->engine);
        ReadingPosition saved = tilefinch_settings_reading(v->storage.records, now.key);
        if (saved.maximum && (!now.maximum ||
            (int64_t)saved.y * now.maximum != (int64_t)now.y * saved.maximum)) {
            unsigned percent = (unsigned)((int64_t)saved.y * 100 / saved.maximum);
            *resume = percent ? percent : 1;
        }
    }
    return tools;
}

void tilefinch_view_dismiss_tools(TilefinchView *v)
{
    if (!active(v)) return;
    v->load.history_ticket = 0;
    browser_engine_release_outline(v->engine);
}

int tilefinch_view_pick_history(TilefinchView *v, unsigned row, char *url, size_t capacity)
{
    if (!active(v) || !url || !capacity) return 0;
    int delta = browser_engine_history_pick(v->engine, row, url, capacity, NULL);
    tilefinch_view_dismiss_tools(v);
    return delta;
}

bool tilefinch_view_feed_active(TilefinchView *v)
{
    return active(v) && browser_engine_feed_active(v->engine);
}

unsigned tilefinch_view_feed_count(TilefinchView *v)
{
    const FeedChoices *feeds = active(v) ? browser_engine_feed_choices(v->engine) : NULL;
    return feeds ? (unsigned)feeds->count : 0;
}

bool tilefinch_view_feed_source(TilefinchView *v, char *url, size_t capacity)
{
    const char *source = active(v) ? browser_engine_feed_original(v->engine) : NULL;
    if (url) {
        if (!capacity) return false;
        url[0] = 0;
        if (!source || strlen(source) >= capacity) return false;
        strcpy(url, source);
    }
    return source != NULL;
}

bool tilefinch_view_start_feed(TilefinchView *v, unsigned row, size_t limit, long timeout_ms)
{
    if (!active(v) || draft_waiting(v) || v->tabs.transition.pending ||
        limit > v->load.document_limit || timeout_ms < 0 || timeout_ms > v->load.timeout_ms ||
        !browser_engine_open_feed(v->engine, row, limit, timeout_ms)) return false;
    invalidate_page_handles(v);
    forget_request(v);
    clear_operation_error(v);
    v->load.retry_url[0] = 0;
    return true;
}

TilefinchPressResult tilefinch_view_prepare_press(TilefinchView *v)
{
    ControllerFocusKind kind;
    if (!active(v) || draft_waiting(v) || !browser_engine_focus_kind(v->engine, &kind))
        return TILEFINCH_PRESS_UNAVAILABLE;
    if (kind != CONTROLLER_FOCUS_NONE) return TILEFINCH_PRESS_READY;
    /* Optional resource relayout may unresolve an authored autofocus
     * target. Only in that case should a press both focus and activate. */
    if (browser_engine_restore_autofocus(v->engine)) return TILEFINCH_PRESS_RESTORED;
    return browser_engine_focus_move(v->engine, true)
        ? TILEFINCH_PRESS_FOCUSED : TILEFINCH_PRESS_UNFOCUSED;
}

bool tilefinch_view_field(TilefinchView *v, TilefinchFieldSource source,
                          TilefinchField *field)
{
    if (field) *field = (TilefinchField){0};
    if (!active(v) || draft_waiting(v)) return false;
    switch (source) {
    case TILEFINCH_FIELD_CURRENT: break;
    case TILEFINCH_FIELD_POINTER:
        if (!browser_engine_pointer_commit_click(v->engine)) return false;
        break;
    case TILEFINCH_FIELD_SCRIPT:
        (void)browser_engine_adopt_script_focus(v->engine);
        break;
    case TILEFINCH_FIELD_LATE:
        if (!browser_engine_adopt_script_text_focus(v->engine)) return false;
        break;
    default: return false;
    }
    ControllerTextInputInfo info;
    if (!browser_engine_text_input_info(v->engine, &info) || !info.editable) return false;
    if (field) {
        const BrowserController *c = browser_engine_controller_view(v->engine);
        if (!c) return false;
        *field = (TilefinchField){
            .owner = v, .serial = c->focus_serial,
            .document = browser_engine_document_id(v->engine),
            .voice_allowed = info.voice_allowed, .keyboard_url_mode = info.keyboard_url_mode,
            .multiline = info.multiline
        };
    }
    return true;
}

static bool field_current(TilefinchView *v, const TilefinchField *field)
{
    const BrowserController *c = browser_engine_controller_view(v->engine);
    return c && field->owner == v && field->serial == c->focus_serial &&
           field->document == browser_engine_document_id(v->engine);
}

bool tilefinch_view_field_value(TilefinchView *v, const TilefinchField *field,
                                char *value, size_t capacity)
{
    if (!value || !capacity) return false;
    value[0] = 0;
    return active(v) && !draft_waiting(v) && field && field_current(v, field) &&
           browser_engine_text_value(v->engine, value, capacity, NULL);
}

bool tilefinch_view_commit_field(TilefinchView *v, TilefinchField *field,
                                 const char *value, size_t length,
                                 bool enter, bool *submit)
{
    if (submit) *submit = false;
    if (!field) return false;
    TilefinchField ticket = *field;
    field->owner = NULL;
    if (!active(v) || draft_waiting(v) || v->input.composing || !value ||
        !field_current(v, &ticket) || !browser_engine_replace_text(v->engine, value, length))
        return false;
    v->input.editing = false;
    /* Input/change handlers may have changed the form or moved focus. */
    if (submit && !ticket.multiline && field_current(v, &ticket))
        *submit = enter || browser_engine_keyboard_done_submits(v->engine);
    return true;
}

bool tilefinch_view_request_scroll(TilefinchView *v, TilefinchScrollKind kind,
                                   int amount, bool *changed)
{
    if (!changed) return false;
    *changed = false;
    if (!active(v) || draft_waiting(v)) return false;
    BrowserScrollRequest request;
    switch (kind) {
    case TILEFINCH_SCROLL_PIXELS: request = BROWSER_SCROLL_BY; break;
    case TILEFINCH_SCROLL_PAGE: request = BROWSER_SCROLL_PAGE; break;
    case TILEFINCH_SCROLL_EDGE: request = BROWSER_SCROLL_EDGE; break;
    case TILEFINCH_SCROLL_SETTLE:
        *changed = browser_engine_scroll_settle(v->engine);
        return true;
    default: return false;
    }
    return browser_engine_scroll(v->engine, request, amount, changed);
}

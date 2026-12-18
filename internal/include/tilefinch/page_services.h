#ifndef TILEFINCH_PAGE_SERVICES_H
#define TILEFINCH_PAGE_SERVICES_H

#include "tilefinch/page_snapshot.h"
#include "tilefinch/action_types.h"
#include "tilefinch/advanced.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Split activation for native frontends. Inspect and consume an action
   immediately, before another engine call. Never retain a borrowed form
   body. Selecting a preview link requires stopping the old load first. */
TilefinchPreviewAction tilefinch_view_activate_preview(TilefinchView *, bool at_point,
                                                      int x, int y, TilefinchAction *);
bool tilefinch_view_take_activation(TilefinchView *);
bool tilefinch_view_take_press_frame(TilefinchView *);
bool tilefinch_view_activate_action(TilefinchView *, TilefinchAction *);
TilefinchDeferredKind tilefinch_view_take_deferred(TilefinchView *, TilefinchDeferred *);
/* For a navigation, success means accepted; pump for the terminal result.
   For other actions this returns the synchronous result. */
bool tilefinch_view_run_action(TilefinchView *, const TilefinchAction *);

typedef struct {
    uint64_t document;
    TilefinchCursor cursor;
    unsigned scrollbar_width;
    bool can_jump_back, images_manual;
} TilefinchInteraction;
bool tilefinch_view_page_snapshot(TilefinchView *view, TilefinchPageSnapshot *page,
                                  TilefinchInteraction *interaction);
typedef struct {
    unsigned storage_tier, insecure_audio, blocker_mode;
    bool mixed_content, blocker_available;
    size_t cookie_count, storage_count, data_bytes, allowed_sites;
} TilefinchSiteSummary;
/* Request usage only on demand: enumerating cookies and storage isn't
 * part of the per-frame page snapshot. */
TilefinchSiteSummary tilefinch_view_site_summary(TilefinchView *view, const char *url,
                                                 bool usage);

/* The menu owns no page objects. Rows expire on dismissal, navigation
 * or another tools request; don't retain them after any page change. */
const PageToolsView *tilefinch_view_tools(TilefinchView *view, bool feeds,
                                          unsigned *resume_percent);
void tilefinch_view_dismiss_tools(TilefinchView *view);
int tilefinch_view_pick_history(TilefinchView *view, unsigned row, char *url, size_t capacity);
bool tilefinch_view_feed_active(TilefinchView *view);
unsigned tilefinch_view_feed_count(TilefinchView *view);
bool tilefinch_view_feed_source(TilefinchView *view, char *url, size_t capacity);
bool tilefinch_view_start_feed(TilefinchView *view, unsigned row, size_t limit, long timeout_ms);

/* Stable comparison token. A context action re-resolves the live target;
 * identity and source are opaque, never addresses to dereference. */

bool tilefinch_view_context_target(TilefinchView *, TilefinchHit hit, int x, int y,
                                   TilefinchContextTarget *out);
bool tilefinch_view_address_target(TilefinchView *, TilefinchTargetKind kind,
                                   bool pointing, int x, int y, TilefinchContextTarget *out);
unsigned tilefinch_view_context_url(TilefinchView *, const TilefinchContextTarget *,
                                    char *url, size_t capacity, PageHeading *label);
bool tilefinch_view_queue_link(TilefinchView *, const TilefinchContextTarget *, size_t *index);
uint64_t tilefinch_view_document_id(TilefinchView *);
/* Current history text may describe an overlay. Document entry requires
 * a matching live page, so late media actions cannot use another entry. */
bool tilefinch_view_entry_text(TilefinchView *, TilefinchEntryText *entry);
uint64_t tilefinch_view_document_entry(TilefinchView *, char *url, size_t capacity);
bool tilefinch_view_document_matches(TilefinchView *, const char *url);
bool tilefinch_view_sync_blocker_exceptions(TilefinchView *view);
bool tilefinch_view_focused_media(TilefinchView *);

/* The preview borrows read-only bytes until the next page mutation.
 * No file or network I/O; encoded may be null when refinement isn't
 * available. The local file limits do not enlarge the page budget. */
typedef struct {
    const uint8_t *rgba, *encoded;
    size_t encoded_length, refine_bytes;
    int width, height, source_width, source_height;
    TilefinchContextTarget target;
} TilefinchImagePreview;
typedef struct { size_t encoded, decoded; } TilefinchImageLimits;
TilefinchImageLimits tilefinch_view_image_limits(TilefinchView *view);
bool tilefinch_view_image_gallery(TilefinchView *view, const TilefinchContextTarget *image,
                                   TilefinchImageGallery *gallery);
bool tilefinch_view_image_preview(TilefinchView *view, const TilefinchImageGallery *gallery,
                                   unsigned index, TilefinchImagePreview *preview);

/* Supply local HTML for a native surface whose caller already selected
 * the style and owns navigation completion. Release source storage before
 * refreshing the page to avoid retaining it across painting. */
bool tilefinch_view_commit_local_html(TilefinchView *view, const char *url,
                                       const char *html, size_t length,
                                       bool record_history, bool reset_style);
bool tilefinch_view_start_empty(TilefinchView *view, const char *url);
bool tilefinch_view_refresh_page(TilefinchView *view, bool paint_now);
/* Return the unhighlighted page before closing an active selection modal,
 * preserving its focus and shell. */
bool tilefinch_view_restore_selection_frame(TilefinchView *view);

/* Embedded-player transitions. Poll while an embedded route is active;
 * PLAY fills action. Only RETURN, OFFLINE and TIMEOUT request Back. */
typedef enum {
    TILEFINCH_EMBED_IDLE, TILEFINCH_EMBED_PLAY, TILEFINCH_EMBED_RETURN,
    TILEFINCH_EMBED_OFFLINE, TILEFINCH_EMBED_TIMEOUT
} TilefinchEmbedTransition;
bool tilefinch_view_embed_active(TilefinchView *);
TilefinchEmbedTransition tilefinch_view_embed_step(TilefinchView *, bool visible,
    const char *failure, TilefinchAction *action);


/* For frontends with separate focus and activation. Only READY and
 * RESTORED permit activating with the same press. FOCUSED and RESTORED
 * request repaint. */
typedef enum {
    TILEFINCH_PRESS_UNAVAILABLE, TILEFINCH_PRESS_UNFOCUSED,
    TILEFINCH_PRESS_FOCUSED, TILEFINCH_PRESS_RESTORED, TILEFINCH_PRESS_READY
} TilefinchPressResult;
TilefinchPressResult tilefinch_view_prepare_press(TilefinchView *view);

typedef enum {
    TILEFINCH_SCROLL_PIXELS, TILEFINCH_SCROLL_PAGE, TILEFINCH_SCROLL_EDGE,
    TILEFINCH_SCROLL_SETTLE
} TilefinchScrollKind;
/* Signed pixel delta, page direction, bottom flag or unused, respectively.
 * At a boundary the request succeeds without requiring a repaint. */
bool tilefinch_view_request_scroll(TilefinchView *view, TilefinchScrollKind kind,
                                   int amount, bool *changed);

#ifdef __cplusplus
}
#endif
#endif

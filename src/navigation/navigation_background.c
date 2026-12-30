/* Background page work after commit: image retargeting, web-font
   memory fallback, bytecode stores, network cancellation, deferred
   images and background resources. Part of the navigation owner
   (src/navigation/navigation_internal.h). */

#include "navigation/navigation_internal.h"

/* Background page work: image retargeting, web-font memory fallback,
   pending bytecode stores, network cancellation, deferred images and
   background resources. */

#define navigation_image_trigger_note(session, trigger) ((void) 0)
#define NAVIGATION_VISUAL_REASON(reason) ((void) 0)
#define NAVIGATION_FIXED_REFUSED(reason) false
#define navigation_image_event(session, event, a, b) ((void) 0)

/* How far the reader, and the scroll containers inside the page, have
   moved since a look at top and the layout's scroll_travel. */
static int64_t navigation_image_reader_distance(
    const NavigationSession *session, int judged_top, uint32_t judged_travel)
{
    const NavigationEntry *entry = navigation_current(session);
    int64_t moved = (int64_t) (entry == NULL ? 0 : entry->scroll_y)
        - judged_top;
    if (moved < 0) moved = -moved;
    return moved + (int64_t) (uint32_t) (session->page.layout.scroll_travel
                                         - judged_travel);
}

/* Whether the reader has moved half a viewport from where the settled
   retarget step judged a table whose large SVG rasters depend on it. */
static bool navigation_image_reader_moved(const NavigationSession *session,
                                          int judged_top,
                                          uint32_t judged_travel)
{
    return navigation_image_reader_distance(session, judged_top,
                                            judged_travel)
        >= session->viewport.css_height / 2;
}

/* Identifies the committed layout and image table a retarget step judged. */
static bool navigation_image_retarget_current(const NavigationSession *session)
{
    const NavigationPage *page = &session->page;
    return page->image_retarget.settled
        && (!page->image_retarget.distance_candidates
            || !navigation_image_reader_moved(
                   session, page->image_retarget.reader_top,
                   page->image_retarget.scroll_travel))
        && page->image_retarget.commands == page->layout.commands
        && page->image_retarget.count == page->layout.count
        && page->image_retarget.images == page->images.count
        && page->image_retarget.relayouts
               == session->incremental_relayouts
                  + session->performance.fast_relayouts
                  + session->performance.full_relayouts
        && page->image_retarget.loads == session->loads_committed;
}

static void navigation_image_retarget_settle(NavigationSession *session)
{
    NavigationPage *page = &session->page;
    images_retarget_plan_discard(&page->images);
    page->image_retarget.commands = page->layout.commands;
    page->image_retarget.count = page->layout.count;
    page->image_retarget.images = page->images.count;
    page->image_retarget.relayouts = session->incremental_relayouts
        + session->performance.fast_relayouts
        + session->performance.full_relayouts;
    page->image_retarget.loads = session->loads_committed;
    const NavigationEntry *entry = navigation_current(session);
    page->image_retarget.reader_top = entry == NULL ? 0 : entry->scroll_y;
    page->image_retarget.scroll_travel = page->layout.scroll_travel;
    page->image_retarget.distance_candidates =
        images_retarget_distance_candidates(&page->images);
    page->image_retarget.settled = true;
    page->image_retarget.retries = 0;
}

/* Whether any decoded raster could change at all: canvas pages repaint
   (and publish layout generations) every frame, and must not pay a command
   scan per frame for nothing. */
static bool navigation_image_retarget_candidates(
    const NavigationSession *session)
{
    const ImageResources *images = &session->page.images;
    for (size_t i = 0; i < images->count; i++) {
        const ImageResource *item = &images->items[i];
        if (!item->is_canvas && item->owns_encoded
            && item->encoded != NULL
            && (item->pixels != NULL
                || (item->retarget_flags & IMAGE_RETARGET_DROPPED) != 0)
            && (item->retarget_flags
                & (IMAGE_RETARGET_PINNED | IMAGE_RETARGET_REFUSED)) == 0)
            return true;
    }
    return false;
}

static uint64_t navigation_deferred_image_distance(
    const NavigationSession *session, const ImagePriorityTarget *target,
    int scroll_y, uint16_t *display_width, uint16_t *display_height);

static bool navigation_deferred_images_only_far(
    const NavigationSession *session)
{
    if (session == NULL) return false;
    const NavigationPage *page = &session->page;
    if (page->deferred_image_job != NULL || page->deferred_image_targets == NULL
        || page->deferred_image_cursor >= page->deferred_image_count)
        return false;
    const NavigationEntry *entry = navigation_current(session);
    int scroll_y = entry == NULL ? 0 : entry->scroll_y;
    uint64_t near_distance = (uint64_t) session->viewport.css_height * 2u;
    const ImagePriorityTarget *target =
        &page->deferred_image_targets[page->deferred_image_cursor];
    return navigation_deferred_image_distance(
        session, target, scroll_y, NULL, NULL) > near_distance;
}

bool navigation_image_retarget_pending(const NavigationSession *session)
{
    return session != NULL && session->page.loaded
        && (!session->page.image_continuation_pending
            || navigation_deferred_images_only_far(session))
        && !session->page.visual_image_publication_pending
        && session->page.visual_batch_targets == NULL
        && session->page.images.count != 0
        && session->page.layout.count != 0
        && !navigation_image_retarget_current(session)
        && navigation_image_retarget_candidates(session);
}

size_t navigation_web_font_reserve(const NavigationSession *session)
{
    size_t reserve = session->budget->limit / 8u;
    if (reserve < 512u * 1024u) reserve = 512u * 1024u;
    return reserve > 3u * 1024u * 1024u ? 3u * 1024u * 1024u : reserve;
}

static bool navigation_web_font_fallback_pending(const NavigationSession *session)
{
    return session->web_fonts_enabled && !session->page.web_font_fallback_attempted
        && (session->web_font_mode == WEB_FONTS_OFF
            || (session->web_font_mode == WEB_FONTS_SMART
                && (session->page.web_font_pressure_fallback
                    || budget_remaining(session->budget) < navigation_web_font_reserve(session))));
}

bool navigation_set_web_font_mode(NavigationSession *session, WebFontMode mode)
{
    if (session == NULL || mode < WEB_FONTS_ON || mode >= WEB_FONTS_MODE_COUNT) return false;
    if (session->web_font_mode == mode) return true;
    session->web_font_mode = mode;
    session->page.web_font_fallback_attempted = false;
    session->page.web_font_pressure_fallback = false;
    if (mode == WEB_FONTS_OFF) {
        fonts_external_loader_cancel(&session->page.external_font_loader,
            session->page.resource_scheduler, &session->page.external_fonts);
    } else if (session->page.loaded && session->web_fonts_enabled) {
        (void) navigation_load_web_fonts(session, session->page.document_url);
        navigation_attach_layout(session);
    }
    return true;
}

/* Retire page fonts only after a complete fallback layout can replace the
   incumbent. Refusal/cancellation restores faces and leaves the page intact.
   A pressure episode gets one attempt, not a retry on every idle frame. */
static TILEFINCH_OUT_OF_LINE bool navigation_fallback_web_fonts(NavigationSession *session)
{
    if (script_runtime_has_pending_mutations(session->page.runtime)) return true;
    session->page.web_font_fallback_attempted = true;
    /* Smart substitutes built-in text faces, but private-use icon runs have
       no portable built-in replacement. Keep their already-admitted families;
       explicit Off still drops every face. No new font is loaded here. */
    uint8_t icon_families = 0;
    if (session->web_font_mode == WEB_FONTS_SMART) {
        for (size_t i = 0; i < session->page.layout.count; i++) {
            const DrawCommand *command = layout_drawn_command(
                &session->page.layout, &session->page.layout.commands[i]);
            if (command->type != DRAW_TEXT || command->text == NULL
                || command->text_length > 4) continue;
            FontFamily family = draw_command_font_family(command);
            if (family < TILEFINCH_WEB_FONT_BASE) continue;
            unsigned slot = (family - TILEFINCH_WEB_FONT_BASE)
                / TILEFINCH_WEB_FONT_FAMILY_STRIDE;
            if (slot >= TILEFINCH_WEB_FONT_FAMILY_LIMIT) continue;
            unsigned codepoint = 0;
            if (font_utf8_next(command->text, command->text_length, &codepoint)
                    == command->text_length
                && ((codepoint >= 0xe000u && codepoint <= 0xf8ffu)
                    || (codepoint >= 0xf0000u && codepoint <= 0xffffdu)
                    || (codepoint >= 0x100000u && codepoint <= 0x10fffdu)))
                icon_families |= (uint8_t) (1u << slot);
        }
    }
    FontFace retained[TILEFINCH_WEB_FONT_FAMILY_LIMIT][TILEFINCH_WEB_FONT_WEIGHT_LIMIT] = {{{0}}};
    bool any = false;
    for (unsigned family = 0; family < TILEFINCH_WEB_FONT_FAMILY_LIMIT; family++) {
        for (unsigned slot = 0; slot < TILEFINCH_WEB_FONT_WEIGHT_LIMIT; slot++) {
            FontFace *face = stylesheet_web_font_face_at(&session->page.stylesheet, family, slot);
            if (face == NULL) continue;
            retained[family][slot] = *face;
            if ((icon_families & (1u << family)) != 0) continue;
            any |= face->loaded;
            memset(face, 0, sizeof(*face));
        }
    }
    if (!any) return true;
    int offset = 0;
    NavigationEntry *entry = session->history_count == 0 ? NULL : &session->history[session->history_index];
    const DrawCommand *anchor = navigation_scroll_text_anchor(&session->page.layout,
        entry == NULL ? 0 : entry->scroll_y, &offset);
    LayoutDocument next = {0};
    uint64_t started = navigation_now_us();
    layout_reuse_cache_begin_font_publication(session->page.layout_reuse);
    bool built = navigation_build_layout(session, &next, session->fonts, session->images);
    layout_reuse_cache_end_font_publication(session->page.layout_reuse);
    if (!built) {
        layout_destroy(&next);
        for (unsigned family = 0; family < TILEFINCH_WEB_FONT_FAMILY_LIMIT; family++) {
            for (unsigned slot = 0; slot < TILEFINCH_WEB_FONT_WEIGHT_LIMIT; slot++) {
                FontFace *face = stylesheet_web_font_face_at(&session->page.stylesheet, family, slot);
                if (face != NULL) *face = retained[family][slot];
            }
        }
        layout_reuse_cache_reset(session->page.layout_reuse);
        /* Input interruption is temporary. Retry at a later idle turn;
           allocation refusal is latched to avoid pressure thrashing. */
        session->page.web_font_fallback_attempted = !session->layout_build_cancelled;
        return false;
    }
    layout_transfer_scroll_state(&session->page.layout, &next);
    int scroll = navigation_scroll_for_text_anchor(&next, anchor, offset,
        entry == NULL ? 0 : entry->scroll_y);
    /* Equal advances do not imply equal glyph pixels. Both display lists
       borrow the same now-empty font set, so command equality cannot detect
       the old face. Invalidate every retained tile once on successful drop. */
    int width = session->page.layout.scroll_width > next.scroll_width
        ? session->page.layout.scroll_width : next.scroll_width;
    navigation_set_damage(session, 0, 0, width < next.width ? next.width : width,
        session->page.layout.height > next.height ? session->page.layout.height : next.height);
    layout_destroy(&session->page.layout);
    session->page.layout = next;
    session->page.external_fonts.retained_encoded_bytes = 0;
    for (unsigned family = 0; family < TILEFINCH_WEB_FONT_FAMILY_LIMIT; family++)
        for (unsigned slot = 0; slot < TILEFINCH_WEB_FONT_WEIGHT_LIMIT; slot++) {
            FontFace *face = &retained[family][slot];
            if ((icon_families & (1u << family)) == 0)
                font_face_destroy(face);
            else if (face->loaded)
                session->page.external_fonts.retained_encoded_bytes += face->data_length;
        }
    navigation_publish_layout(session);
    session->performance.fast_relayouts++;
    uint64_t elapsed = navigation_record_layout_slices(session, started, &next);
    session->performance.layout_us += elapsed;
    session->performance.relayout_us += elapsed;
    if (entry != NULL) entry->scroll_y = scroll;
    navigation_attach_layout(session);
    navigation_clamp_scroll_to_layout(session);
    return true;
}

NavigationBackgroundWorkOutcome navigation_run_web_font_memory_work(
    NavigationSession *session)
{
    if (session == NULL || !session->page.loaded)
        return NAVIGATION_BACKGROUND_WORK_HARD_FAILURE;
    if (session->web_font_mode == WEB_FONTS_SMART
        && fonts_external_loader_pending(&session->page.external_font_loader)) {
        size_t free = budget_remaining(session->budget);
        size_t reserve = navigation_web_font_reserve(session);
        size_t workspace = font_face_load_workspace_limit(session->maximum_font_face_backend_bytes);
        if (free < reserve || workspace > free - reserve
            || session->maximum_font_file_bytes > free - reserve - workspace)
            session->page.web_font_pressure_fallback = true;
    }
    if (!navigation_web_font_fallback_pending(session))
        return NAVIGATION_BACKGROUND_WORK_SUCCESS;
    session->page.web_font_pressure_fallback = session->web_font_mode == WEB_FONTS_SMART;
    fonts_external_loader_cancel(&session->page.external_font_loader,
        session->page.resource_scheduler, &session->page.external_fonts);
    return navigation_fallback_web_fonts(session)
        ? NAVIGATION_BACKGROUND_WORK_SUCCESS : NAVIGATION_BACKGROUND_WORK_SOFT_REFUSAL;
}

static size_t navigation_layout_generation(const NavigationSession *session)
{
    return session->incremental_relayouts + session->performance.fast_relayouts
        + session->performance.full_relayouts;
}

/* A layout generation that changes no pixel: the display list stays, and
   only what the render shell keeps by an image's address goes. No tile is
   damaged, and the fixed layer stays when its images prove unchanged. */
static void navigation_publish_undamaged_generation(NavigationSession *session)
{
    navigation_set_damage(session, 0, 0, 0, 0);
    navigation_publish_layout(session);
    session->fixed_paint_relayout_generation = session->incremental_relayouts;
}

/* Records the inputs of a look (valid) or forgets them. */
static void navigation_viewport_look_note(NavigationSession *session,
                                          int scroll_y, bool valid)
{
    NavigationPage *page = &session->page;
    page->viewport_look_witness.valid = valid;
    if (!valid) return;
    page->viewport_look_witness.scroll_y = scroll_y;
    page->viewport_look_witness.css_height = session->viewport.css_height;
    page->viewport_look_witness.generation = navigation_layout_generation(session);
    page->viewport_look_witness.node_boxes = page->layout.node_box_count;
    page->viewport_look_witness.images = page->images.count;
    page->viewport_look_witness.attempted = page->images.stats.attempted;
    page->viewport_look_witness.loaded = page->images.stats.loaded;
    page->viewport_look_witness.evictions =
        session->performance.viewport_image_evictions;
    page->viewport_look_witness.queue = page->deferred_image_targets;
    page->viewport_look_witness.queue_count = page->deferred_image_count;
    page->viewport_look_witness.queue_cursor = page->deferred_image_cursor;
}

/* Whether the last look found only the resting queue's own targets and
   nothing it reads has changed since: the same look would find the same. */
static bool navigation_viewport_look_repeats(const NavigationSession *session)
{
    const NavigationPage *page = &session->page;
    const NavigationEntry *entry = navigation_current(session);
    int scroll_y = entry == NULL ? 0 : entry->scroll_y;
    return page->viewport_look_witness.valid
        && page->viewport_look_witness.scroll_y == scroll_y
        && page->viewport_look_witness.css_height == session->viewport.css_height
        && page->viewport_look_witness.generation
               == navigation_layout_generation(session)
        && page->viewport_look_witness.node_boxes == page->layout.node_box_count
        && page->viewport_look_witness.images == page->images.count
        && page->viewport_look_witness.attempted == page->images.stats.attempted
        && page->viewport_look_witness.loaded == page->images.stats.loaded
        && page->viewport_look_witness.evictions
               == session->performance.viewport_image_evictions
        && page->viewport_look_witness.queue == page->deferred_image_targets
        && page->viewport_look_witness.queue_count == page->deferred_image_count
        && page->viewport_look_witness.queue_cursor == page->deferred_image_cursor;
}

/* Whether images around the reader are to be looked for now. An active job
   borrows the table; a queue being worked through for this position, and work
   that is about to replace the layout, go first. */
static bool navigation_viewport_images_due(const NavigationSession *session)
{
    const NavigationPage *page = &session->page;
    const BrowserSession *browser = session->browser_session;
    return page->viewport_images_pending && session->external_resources_enabled
        && (page->images.load_requested || !browser || !browser->automatic_images
            || browser->automatic_images(browser->image_policy_context, page->document_url))
        && !page->layout_provisional && page->layout.count != 0
        && page->deferred_image_job == NULL
        && page->visual_batch_targets == NULL
        && !page->visual_image_publication_pending
        && (page->deferred_image_targets == NULL
            || (page->deferred_images_from_viewport
                && page->viewport_images_moved)
            /* A queue at rest, holding what has no box yet or what the
               bounds refused, can wait for the reader for as long as the
               page is open. */
            || !page->image_continuation_pending)
        && !script_runtime_has_pending_mutations(page->runtime)
        && (page->image_reveal_look || page->noscript_look
            || images_admission_scarce(&page->images, session->maximum_images,
                                       session->maximum_image_bytes,
                                       session->maximum_decoded_image_bytes))
        && !navigation_viewport_look_repeats(session);
}

/* A reader who moved past a queued band gets a fresh viewport look before
   admitting more images for the old position. A live decoder goes first. */
static NavigationResourceWork navigation_next_image(
    const NavigationSession *session, bool images_only)
{
    const NavigationPage *page = &session->page;
    if (page->viewport_images_moved && page->deferred_images_from_viewport
        && navigation_viewport_images_due(session)) return RESOURCE_VIEWPORT;
    if (page->image_continuation_pending && page->deferred_image_targets
        && (images_only || !page->visual_batch_targets)) return RESOURCE_DEFERRED_IMAGE;
    if (page->visual_batch_targets) return RESOURCE_VISUAL_BATCH;
    if (!images_only && page->image_continuation_pending) return RESOURCE_IMAGE_SCAN;
    return navigation_viewport_images_due(session) ? RESOURCE_VIEWPORT : RESOURCE_NONE;
}

/* Whether images near the reader are still loading or not yet shown. */
static bool navigation_near_images_settling(const NavigationSession *session)
{
    const NavigationPage *page = &session->page;
    if (page->visual_image_publication_pending
        || page->visual_batch_targets != NULL
        || page->deferred_image_job != NULL) return true;
    if (fetch_scheduler_held(page->resource_scheduler)) return false;
    NavigationResourceWork next = navigation_next_image(session, false);
    if (next == RESOURCE_NONE) return false;
    return !(next == RESOURCE_DEFERRED_IMAGE
             && navigation_deferred_images_only_far(session));
}

bool navigation_load_event_waits(const NavigationSession *session)
{
    const NavigationPage *page = &session->page;
    if ((!page->stylesheet_events_swept && session->external_resources_enabled)
        || navigation_near_images_settling(session)) return true;
    for (size_t i = 0; i < page->frame_count; i++) {
        const NavigationFrame *frame = page->frames[i];
        if (!frame->retired && !frame->loaded
            && (frame->fetch_pending
                || (frame->local && frame->request != NULL))) return true;
    }
    return false;
}

bool navigation_image_retarget_resources_settling(
    const NavigationSession *session)
{
    if (!session || !session->page.loaded) return false;
    const NavigationPage *page = &session->page;
    return page->static_layout_retry_pending
        || navigation_web_font_fallback_pending(session)
        || page->web_font_publication_pending
        || (!fetch_scheduler_held(page->resource_scheduler)
            && fonts_external_loader_pending(&page->external_font_loader))
        || navigation_near_images_settling(session);
}

bool navigation_background_resources_pending(
    const NavigationSession *session)
{
    if (!session || !session->page.loaded) return false;
    const NavigationPage *page = &session->page;
    return page->static_layout_retry_pending || navigation_web_font_fallback_pending(session)
        || page->web_font_publication_pending
        || page->visual_image_publication_pending
        || (!fetch_scheduler_held(page->resource_scheduler)
            && (fonts_external_loader_pending(&page->external_font_loader)
                || navigation_next_image(session, false) != RESOURCE_NONE));
}

/* A retarget changed a surface: the render shell drops what it keeps by the
   old surface's address on the next frame, and every painted tile stays. */
static void navigation_publish_retargeted_images(NavigationSession *session)
{
    NavigationPage *page = &session->page;
    session->images = &page->images;
    navigation_ensure_layout_reuse(session);
    layout_reuse_cache_update_images(page->layout_reuse, &page->images);
    navigation_publish_undamaged_generation(session);
    page->image_retarget.settled = false;
}

bool navigation_prepare_near_vector_images(NavigationSession *session)
{
    if (session == NULL || !session->page.loaded
        || session->page.layout.count == 0
        || session->page.images.count == 0) return false;
    NavigationPage *page = &session->page;
    const NavigationEntry *entry = navigation_current(session);
    int top = entry == NULL ? 0 : entry->scroll_y;
    size_t generation = navigation_layout_generation(session);
    /* A press that moves the page and its scroll containers less than a
       quarter viewport on the same layout cannot bring a paint a viewport
       away into the frame. */
    if (page->vector_input_look.valid
        && page->vector_input_look.generation == generation
        && page->vector_input_look.images == page->images.count
        && navigation_image_reader_distance(
               session, page->vector_input_look.top,
               page->vector_input_look.scroll_travel)
               < session->viewport.css_height / 4) return false;
    page->vector_input_look.valid = true;
    page->vector_input_look.top = top;
    page->vector_input_look.scroll_travel = page->layout.scroll_travel;
    page->vector_input_look.generation = generation;
    page->vector_input_look.images = page->images.count;
    /* One viewport on either side: what this frame's tiles can cover. Keep
       synchronous scroll-input restore bounded to one surface; idle retargeting
       handles any remaining surfaces without stalling scroll frames. */
    ImageRetargetReader reader = navigation_image_reader(session, 1, 1);
    if (images_retarget_restore_near(&page->images, &page->layout,
            session->browser_session, &reader, 1) == 0) return false;
    navigation_publish_retargeted_images(session);
    page->vector_input_look.generation = navigation_layout_generation(session);
    return true;
}

/* The tiles that show a surface just enlarged, or averaged down, were painted
   from worse pixels: they are the generation's damage. */
static void navigation_damage_retargeted_image(NavigationSession *session)
{
    const NavigationPage *page = &session->page;
    const unsigned char *pixels = page->images.retarget.repaint;
    int left = INT_MAX, top = INT_MAX, right = INT_MIN, bottom = INT_MIN;
    for (size_t i = 0; pixels != NULL && i < page->layout.count; i++) {
        const DrawCommand *command = &page->layout.commands[i];
        if (command->type != DRAW_IMAGE || command->image == NULL
            || command->image->pixels != pixels
            || command->width <= 0 || command->height <= 0
            || command->x > INT_MAX - command->width
            || command->y > INT_MAX - command->height) continue;
        if (command->x < left) left = command->x;
        if (command->y < top) top = command->y;
        if (command->x + command->width > right)
            right = command->x + command->width;
        if (command->y + command->height > bottom)
            bottom = command->y + command->height;
    }
    if (right <= left || bottom <= top) return;
    navigation_set_damage(session, left, top, right, bottom);
    navigation_owe_damage(session);
}

/* One bounded display-retarget step once the page's image loading is done.
   A changed surface publishes an empty-damage layout generation, so the
   render shell drops scaled and decoded copies keyed by the old surface
   while painted tiles stay valid, but for those that would look better. */
bool navigation_run_image_retarget_work(NavigationSession *session)
{
    if (!navigation_image_retarget_pending(session)) return false;
    NavigationPage *page = &session->page;
    ImageRetargetReader reader = navigation_image_reader(
        session, NAVIGATION_IMAGE_READER_NEAR, NAVIGATION_IMAGE_READER_FAR);
    /* Without a surface the distance rule can change, the plan need not
       be judged again each time the reader moves. */
    bool distance = images_retarget_distance_candidates(&page->images);
    ImageRetargetOutcome step = images_retarget_display_step(
        &page->images, &page->layout, session->browser_session,
        session->incremental_relayouts + session->performance.fast_relayouts
            + session->performance.full_relayouts,
        distance ? &reader : NULL);
    switch (step) {
    case IMAGE_RETARGET_CHANGED:
        navigation_publish_retargeted_images(session);
        navigation_damage_retargeted_image(session);
        images_retarget_plan_rebase(&page->images,
            session->incremental_relayouts + session->performance.fast_relayouts
                + session->performance.full_relayouts);
        break;
    case IMAGE_RETARGET_RETRY:
        if (++page->image_retarget.retries >= 8u) {
            navigation_image_retarget_settle(session);
        } else {
            page->image_retarget.settled = false;
        }
        break;
    case IMAGE_RETARGET_IDLE:
    case IMAGE_RETARGET_STALE:
    default:
        navigation_image_retarget_settle(session);
        break;
    }
    return step == IMAGE_RETARGET_CHANGED;
}

/* One deferred classic bytecode store (js_module_loader.c), for the page
   realm first and then its frames. */
static bool navigation_store_one_pending_bytecode(ScriptRuntime *runtime,
                                                  ScriptResult *result)
{
    return runtime != NULL
        && script_runtime_store_pending_bytecode(runtime, result);
}

bool navigation_store_pending_script_bytecode(NavigationSession *session)
{
    if (session == NULL || !session->page.loaded) return false;
    if (navigation_store_one_pending_bytecode(session->page.runtime,
                                              &session->page.script_result))
        return true;
    for (size_t i = 0; i < session->page.frame_count; i++) {
        NavigationFrame *frame = session->page.frames[i];
        if (navigation_store_one_pending_bytecode(frame->runtime,
                                                  &frame->script_result))
            return true;
    }
    return false;
}

bool navigation_script_bytecode_pending(const NavigationSession *session)
{
    if (session == NULL || !session->page.loaded) return false;
    if (script_runtime_pending_bytecode_count(session->page.runtime) != 0)
        return true;
    for (size_t i = 0; i < session->page.frame_count; i++)
        if (script_runtime_pending_bytecode_count(
                session->page.frames[i]->runtime) != 0) return true;
    return false;
}

size_t navigation_cancel_network_work(
    NavigationSession *session, const char *reason)
{
    if (session == NULL) return 0;
    size_t cancelled = fetch_scheduler_cancel_all(
        session->page.resource_scheduler, reason);
    cancelled += script_runtime_cancel_network(
        session->page.runtime, reason);
    for (size_t i = 0; i < session->page.frame_count; i++) {
        cancelled += script_runtime_cancel_network(
            session->page.frames[i]->runtime, reason);
    }
    navigation_end_page_jobs(session, &session->page, PAGE_JOBS_STOP, reason);
    return cancelled;
}

size_t navigation_hold_network_work(
    NavigationSession *session, const char *reason)
{
    if (session == NULL) return 0;
    /* Requeue before cancelling: the cancel would settle those script
       requests as load failures. */
    size_t stopped = script_runtime_requeue_dynamic_scripts(
        session->page.runtime);
    for (size_t i = 0; i < session->page.frame_count; i++) {
        stopped += script_runtime_requeue_dynamic_scripts(
            session->page.frames[i]->runtime);
    }
    stopped += navigation_cancel_network_work(session, reason);
    fetch_scheduler_domain_set_held(session->page.fetch_domain, true);
    return stopped;
}

/* Batches with no new picture publish nothing, but their failures still owe
   the page its error events. */
static void navigation_queue_image_failures(NavigationPage *page)
{
    if (page->runtime != NULL && page->images.failure_count != 0)
        script_runtime_set_images(page->runtime, &page->images);
}

/* The job may end while one of its decoded images is still waiting for
   the queue's shared relayout. Consume that debt exactly once. */
static void navigation_flush_deferred_batch(NavigationPage *page, const char *reason)
{
    navigation_queue_image_failures(page);
    if (!page->deferred_image_publication_age) return;
    page->deferred_image_publication_age = 0;
    page->visual_image_publication_pending = true;
    (void) reason;
    NAVIGATION_VISUAL_REASON(reason);
}

/* The queued backgrounds and masks name their elements by raw pointer: those
   inside a subtree about to be freed leave the batch, the rest still load. */
void navigation_retire_visual_batch_targets(Budget *budget,
                                            NavigationPage *page,
                                            const lxb_dom_node_t *root)
{
    size_t kept = 0;
    for (size_t i = 0; i < page->visual_batch_count; i++) {
        const lxb_dom_node_t *at = page->visual_batch_targets[i].node;
        size_t depth = 0;
        while (at != NULL && at != root && depth < 4096u) {
            at = at->parent;
            depth++;
        }
        if (at == NULL && depth < 4096u)
            page->visual_batch_targets[kept++] = page->visual_batch_targets[i];
    }
    if (kept == 0) navigation_clear_visual_batch_targets(budget, page);
    else page->visual_batch_count = kept;
}

void navigation_clear_visual_batch_targets(Budget *budget,
                                           NavigationPage *page)
{
    if (page == NULL) return;
    if (budget != NULL) budget_free(budget, page->visual_batch_targets);
    page->visual_batch_targets = NULL;
    page->visual_batch_count = 0;
    page->visual_batch_sheet_generation = 0;
}

void navigation_look_again(NavigationPage *page)
{
    page->viewport_images_pending = true;
    page->image_reveal_look = true;
    page->viewport_look_witness.valid = false;
}

/* The page's image table grew elsewhere: its entries keep their indices. */
static void navigation_page_images_moved_cb(void *opaque,
                                            uintptr_t previous_base,
                                            size_t previous_count)
{
    NavigationSession *session = opaque;
    (void) layout_rebind_image_resources(&session->page.layout,
        previous_base, previous_count, &session->page.images);
    if (session->image_table_moved != NULL)
        session->image_table_moved(session->image_table_moved_opaque,
            session, previous_base, previous_count, NULL);
}

static void navigation_frame_images_moved_cb(void *opaque,
                                             uintptr_t previous_base,
                                             size_t previous_count)
{
    NavigationFrame *frame = opaque;
    if (frame == NULL || frame->presentation == NULL) return;
    (void) layout_rebind_image_resources(
        &frame->presentation->layout, previous_base, previous_count,
        &frame->images);
}

void navigation_bind_page_images_moved(NavigationSession *session)
{
    if (session == NULL) return;
    session->page.images.items_moved = navigation_page_images_moved_cb;
    session->page.images.items_moved_opaque = session;
}

void navigation_bind_frame_images_moved(NavigationFrame *frame)
{
    if (frame == NULL) return;
    frame->images.items_moved = navigation_frame_images_moved_cb;
    frame->images.items_moved_opaque = frame;
}

/* Stop leaves a readable page. Retirement may be disposing an old page
   after a swap: use only its own scheduler and never publish into the new one. */
void navigation_end_page_jobs(NavigationSession *session, NavigationPage *page,
                              NavigationPageJobEnd mode, const char *reason)
{
    if (mode == PAGE_JOBS_RETIRE) {
        fonts_external_loader_cancel(&page->external_font_loader,
            page->resource_scheduler, &page->external_fonts);
        navigation_clear_visual_batch_targets(session->budget, page);
    } else if (page->external_font_loader.request_id) {
        /* Preserve untried faces and the original deadline. */
        fetch_scheduler_release_request(page->resource_scheduler,
            &page->external_font_loader.request_id, reason);
        page->external_fonts.failed++;
    }
    navigation_release_image_job(page, IMAGE_JOB_RETIRE);
    navigation_destroy_linked_video_preview(session, page);
    if (mode == PAGE_JOBS_STOP) {
        page->linked_video_preview_attempts = LINKED_VIDEO_PREVIEW_ATTEMPTS;
        navigation_clear_visual_batch_targets(session->budget, page);
        (void) fetch_scheduler_release_parked(page->resource_scheduler, true);
        navigation_flush_deferred_batch(page, "finish");
    }
    navigation_clear_image_targets(session->budget, page);
}

static void navigation_deferred_images_finish(NavigationSession *session)
{
    if (session == NULL) return;
    navigation_flush_deferred_batch(&session->page, "finish");
    navigation_release_image_job(&session->page, IMAGE_JOB_FINISHED);
    navigation_clear_image_targets(session->budget, &session->page);
}

static void navigation_deferred_image_failed(
    NavigationSession *session, ImagePriorityTarget *target)
{
    NavigationPage *page = &session->page;
    session->performance.background_image_failures++;
    if (target != NULL && target->retry_count == 0) {
        /* Eight owner-idle slices are long enough for a just-retired worker
           descriptor or short CDN hiccup to clear, yet do not hold input,
           layout, or the rest of the browser loop. The target stays current
           and is retried exactly once. */
        target->retry_count = 1;
        target->retry_delay = 8;
        return;
    }
    if (target != NULL) {
        target->retry_count = 0;
        target->retry_delay = 0;
    }
    page->deferred_image_cursor++;
}

static size_t navigation_deferred_image_available_prefix(
    const NavigationPage *page, size_t maximum)
{
    if (page == NULL || page->deferred_image_targets == NULL) return 0;
    size_t available = 0;
    while (available < maximum
           && page->deferred_image_cursor + available
                  < page->deferred_image_count) {
        const ImagePriorityTarget *target =
            &page->deferred_image_targets[
                page->deferred_image_cursor + available];
        if (!image_resource_available(
                images_find_node(&page->images, target->node))) break;
        available++;
    }
    return available;
}

bool navigation_prioritize_deferred_image(
    NavigationSession *session, lxb_dom_node_t *node)
{
    if (session == NULL || node == NULL) return false;
    NavigationPage *page = &session->page;
    size_t found = page->deferred_image_count;
    for (size_t at = page->deferred_image_cursor;
         at < page->deferred_image_count; at++) {
        if (page->deferred_image_targets[at].node == node) {
            found = at;
            break;
        }
    }
    if (found == page->deferred_image_count) return false;
    if (page->deferred_image_rank_valid
        && found >= page->deferred_image_eligible_end) return false;
    if (page->deferred_image_job != NULL
        && images_priority_load_contains_node(
               page->deferred_image_job, node)) {
        return true;
    }
    if (page->deferred_image_job != NULL) {
        /* Focus changes are latency-sensitive. Do not cancel the current
           transport/decode batch merely to prioritize a different row: job
           destruction synchronously cancels and takes its descriptors, rolls
           back optional image state, and throws away useful network progress.
           Preserve that admitted prefix and rotate the focused target to the
           first position after it instead. It will start as soon as the
           bounded one-or-two-image batch retires, while the input path remains
           allocation-free and transport-free. */
        size_t active_count = images_priority_load_target_count(
            page->deferred_image_job);
        if (active_count == 0) active_count = 1u;
        size_t promote_at = page->deferred_image_cursor;
        if (active_count <= page->deferred_image_count - promote_at) {
            promote_at += active_count;
        } else {
            promote_at = page->deferred_image_count;
        }
        if (found < promote_at) return true;
        if (found != promote_at) {
            ImagePriorityTarget focused = page->deferred_image_targets[found];
            size_t shifted = found - promote_at;
            memmove(
                &page->deferred_image_targets[promote_at + 1u],
                &page->deferred_image_targets[promote_at],
                shifted * sizeof(*page->deferred_image_targets));
            page->deferred_image_targets[promote_at] = focused;
        }
        const NavigationEntry *entry = navigation_current(session);
        page->deferred_image_rank_scroll_y = entry == NULL ? 0 : entry->scroll_y;
        return true;
    }
    if (found != page->deferred_image_cursor) {
        /* Focus is a temporary priority, not permission to shuffle every
           bystander. Rotate the focused target to the cursor so the natural
           viewport order of all remaining thumbnails stays stable. A swap
           teleported the old head to the focused row's former position and
           repeated d-pad moves could therefore strand the first card near
           the end of the queue. */
        ImagePriorityTarget focused = page->deferred_image_targets[found];
        size_t shifted = found - page->deferred_image_cursor;
        memmove(
            &page->deferred_image_targets[
                page->deferred_image_cursor + 1u],
            &page->deferred_image_targets[page->deferred_image_cursor],
            shifted * sizeof(*page->deferred_image_targets));
        page->deferred_image_targets[page->deferred_image_cursor] = focused;
    }
    /* Keep the explicit focus order until scrolling changes. Otherwise an
       all-visible result list can immediately swap the old first row back. */
    const NavigationEntry *entry = navigation_current(session);
    page->deferred_image_rank_scroll_y = entry == NULL ? 0 : entry->scroll_y;
    return true;
}

/* Commands of a box-less image looked at inside its nearest boxed ancestor;
   past this, the ancestor's own box places the image. */
#define NAVIGATION_DEFERRED_ALT_SCAN_LIMIT 512u

/* Where an <img> without a node box of its own lies. Before its pixels
   arrive, an image with no declared or intrinsic size flows its alt text
   as ordinary text (or nothing) and records no box, yet it can sit at the
   top of the screen: a masthead logo, a product capsule. Its alt-text
   commands, within its nearest boxed ancestor, place it; without them that
   ancestor's box does, as long as the box says which screen the image is
   on (no taller than the viewport, or wholly off it). */
static bool navigation_deferred_image_estimate(
    const LayoutDocument *layout, lxb_dom_node_t *node, int viewport_top,
    int viewport_bottom, int64_t *top, int64_t *bottom)
{
    const LayoutNodeBox *box = NULL;
    unsigned depth = 0;
    for (lxb_dom_node_t *parent = node->parent;
         parent != NULL && box == NULL && depth < 64u;
         parent = parent->parent, depth++) {
        if (parent->type == LXB_DOM_NODE_TYPE_ELEMENT)
            box = layout_box_for_node(layout, parent);
    }
    if (box == NULL) return false;
    size_t alt_length = 0;
    const char *alt = document_attribute(node, "alt", &alt_length);
    if (alt_length == 0) alt = NULL;
    size_t end = box->command_end < layout->count
        ? box->command_end : layout->count;
    size_t start = box->command_start < end ? box->command_start : end;
    if (end - start > NAVIGATION_DEFERRED_ALT_SCAN_LIMIT)
        end = start + NAVIGATION_DEFERRED_ALT_SCAN_LIMIT;
    bool found = false;
    for (size_t i = start; i < end; i++) {
        const DrawCommand *command = &layout->commands[i];
        if (command->type != DRAW_TEXT || command->text == NULL) continue;
        bool boxed_alt = (command->radius & LAYOUT_TEXT_IMAGE_ALT) != 0
            && (const void *) command->image == (const void *) node;
        bool flowed_alt = alt != NULL && command->text >= alt
            && command->text < alt + alt_length;
        if (!boxed_alt && !flowed_alt) continue;
        int64_t command_top = command->y;
        int64_t command_bottom = command_top + command->height;
        if (!found || command_top < *top) *top = command_top;
        if (!found || command_bottom > *bottom) *bottom = command_bottom;
        found = true;
    }
    if (found) return true;
    *top = box->y;
    *bottom = (int64_t) box->y + box->height;
    return box->height <= viewport_bottom - viewport_top
        || *bottom < viewport_top || *top > viewport_bottom;
}

static uint64_t navigation_deferred_image_distance(
    const NavigationSession *session, const ImagePriorityTarget *target,
    int scroll_y, uint16_t *display_width, uint16_t *display_height)
{
    if (display_width != NULL) *display_width = target->display_width;
    if (display_height != NULL) *display_height = target->display_height;
    int64_t top = scroll_y;
    int64_t bottom = top + session->viewport.css_height;
    const LayoutDocument *layout = &session->page.layout;
    const LayoutNodeBox *box = layout_box_for_node(layout, target->node);
    int64_t box_top = 0, box_bottom = 0;
    if (box != NULL && box->width > 0 && box->height > 0) {
        int width = layout_css_to_visual(layout, box->width);
        int height = layout_css_to_visual(layout, box->height);
        if (display_width != NULL && width > 0 && width <= UINT16_MAX) {
            *display_width = (uint16_t) width;
        }
        if (display_height != NULL && height > 0 && height <= UINT16_MAX) {
            *display_height = (uint16_t) height;
        }
        box_top = box->y;
        box_bottom = box_top + box->height;
    } else if (box != NULL) {
        /* An empty box still says where the image will appear. */
        box_top = box->y;
        box_bottom = box_top + (box->height > 0 ? box->height : 0);
    } else if (!navigation_deferred_image_estimate(
                   layout, target->node, scroll_y,
                   scroll_y + session->viewport.css_height,
                   &box_top, &box_bottom)) {
        return UINT64_MAX;
    }
    if (box_bottom < top) return (uint64_t) (top - box_bottom);
    if (box_top > bottom) return (uint64_t) (box_top - bottom);
    return 0;
}

/* A missing node box is not a visibility test (inline replaced elements
   need not have one). Resolve the bounded ancestor chain using the layout
   style cache instead, and never inspect a retired weak target. */
bool navigation_image_target_visible(
    NavigationSession *session, const ImagePriorityTarget *target,
    bool painted_only)
{
    if (session == NULL || target == NULL || target->node == NULL) return false;
    if (!navigation_deferred_target_live(&session->page, target)) return false;
    lxb_dom_node_t *ancestors[64];
    size_t count = 0;
    for (lxb_dom_node_t *node = target->node; node != NULL; node = node->parent) {
        if (node->type != LXB_DOM_NODE_TYPE_ELEMENT) continue;
        if (count == sizeof(ancestors) / sizeof(ancestors[0])) return false;
        ancestors[count++] = node;
    }
    ComputedStyle style = layout_initial_root_style();
    while (count != 0) {
        ComputedStyle next;
        layout_reuse_cache_resolve_style(session->page.layout_reuse,
            &session->page.stylesheet, session->fonts, ancestors[--count],
            &style, &next);
        if (next.display == DISPLAY_NONE || next.hidden
            || (painted_only && next.opacity == 0)
            || ((painted_only || count != 0)
                && computed_style_skips_content(&next))) return false;
        style = next;
    }
    return !painted_only || !style.visibility_hidden;
}

/* Reader retains raw resource ownership while presenting a native extracted
   copy. Match only inside the engine-owned root, never a public DOM marker.
   The original source/weak handle remains the fetch authority. */
static lxb_dom_node_t *navigation_deferred_reader_image(
    NavigationPage *page, const ImagePriorityTarget *target)
{
    lxb_dom_node_t *root = page->reader_root;
    if (root == NULL || (page->reader_root_handle != 0
        && (page->runtime == NULL || script_runtime_node_handle_resolve_connected(
            page->runtime, page->reader_root_handle) != root))) return NULL;
    if (!navigation_deferred_target_live(page, target)) return NULL;
    size_t length = 0;
    const char *source = image_select_source(&page->stylesheet, target->node, &length);
    if (source == NULL || length == 0) return NULL;
    size_t visited = 0;
    for (lxb_dom_node_t *node = root; node != NULL && visited++ < 8192u;) {
        if (node_name_is(node, "img")) {
            size_t candidate_length = 0;
            const char *candidate = image_select_source(&page->stylesheet, node, &candidate_length);
            if (candidate != NULL && length == candidate_length
                && memcmp(source, candidate, length) == 0) return node;
        }
        if (node->first_child != NULL) { node = node->first_child; continue; }
        while (node != root && node->next == NULL) node = node->parent;
        if (node == root) break;
        node = node->next;
    }
    return NULL;
}

static void navigation_rank_deferred_images(NavigationSession *session, int scroll_y)
{
    NavigationPage *page = &session->page;
    uint64_t distances[NAVIGATION_VISIBLE_IMAGE_PRIORITY_LIMIT];
    size_t start = page->deferred_image_cursor;
    /* Every producer keeps what is left of the queue within the table; were
       one not to, the targets past it would wait unranked behind it. */
    size_t pending = page->deferred_image_count > start
        ? page->deferred_image_count - start : 0;
    if (pending > NAVIGATION_VISIBLE_IMAGE_PRIORITY_LIMIT)
        pending = NAVIGATION_VISIBLE_IMAGE_PRIORITY_LIMIT;
    size_t end = start + pending;
    for (size_t i = start; i < end; i++) {
        ImagePriorityTarget *target = &page->deferred_image_targets[i];
        ImagePriorityTarget presentation = *target;
        bool visible = navigation_image_target_visible(session, target, false);
        if (!visible) {
            lxb_dom_node_t *reader = navigation_deferred_reader_image(page, target);
            if (reader != NULL) {
                presentation.node = reader;
                presentation.weak_handle = 0;
                visible = navigation_image_target_visible(session, &presentation, false);
            }
        }
        uint64_t distance = UINT64_MAX;
        if (visible) {
            distance = navigation_deferred_image_distance(session, &presentation,
                scroll_y, &target->display_width, &target->display_height);
            /* Once scripts stop the page can no longer warm the next
               screen. Admit that band behind visible images, never an
               unknown distance or a speculative eviction. */
            if (navigation_attribute_equals(target->node, "loading", "lazy")) {
                if (distance != 0 && (page->runtime != NULL
                    || !page->script_stop.reason
                    || page->deferred_images_from_viewport
                    || distance > (uint64_t) session->viewport.css_height))
                    distance = UINT64_MAX;
            } else if (distance == UINT64_MAX) distance--;
        }
        distances[i - start] = distance;
    }
    /* Stable bounded insertion sort: compute geometry/styles once per
       target, not once per comparison or once per downloaded image. */
    for (size_t i = start + 1; i < end; i++) {
        ImagePriorityTarget target = page->deferred_image_targets[i];
        uint64_t distance = distances[i - start];
        size_t at = i;
        while (at > start && distance < distances[at - 1 - start]) {
            page->deferred_image_targets[at] = page->deferred_image_targets[at - 1];
            distances[at - start] = distances[at - 1 - start];
            at--;
        }
        page->deferred_image_targets[at] = target;
        distances[at - start] = distance;
    }
    page->deferred_image_rank_scroll_y = scroll_y;
    page->deferred_image_rank_valid = true;
    page->deferred_image_eligible_end = start;
    while (page->deferred_image_eligible_end < end
           && distances[page->deferred_image_eligible_end - start] != UINT64_MAX)
        page->deferred_image_eligible_end++;
    if (end == start || distances[0] == UINT64_MAX)
        page->image_continuation_pending = false;
}

/* One publication-local index for document images. Draw commands and
   priority targets both reference them by node. Keep first-match order
   (including unloaded entries) like images_find_node. One byte per slot
   is enough for all resource indices plus the empty sentinel. */
#define NAVIGATION_PAINT_IMAGE_SLOTS 256u
_Static_assert(IMAGE_TRACKED_NODE_LIMIT < NAVIGATION_PAINT_IMAGE_SLOTS,
               "paint image index must have room for every tracked image");

static uint8_t *navigation_paint_image_slot(
    uint8_t *slots, const ImageResources *images, const lxb_dom_node_t *node)
{
    uintptr_t bits = (uintptr_t) node >> 3;
    size_t at = ((bits ^ (bits >> 8)) * UINT32_C(0x7feb352d)
                 >> 24) & (NAVIGATION_PAINT_IMAGE_SLOTS - 1u);
    for (size_t n = 0; n < NAVIGATION_PAINT_IMAGE_SLOTS; n++) {
        uint8_t entry = slots[at];
        if (entry == 0 || images->items[entry - 1u].node == node)
            return &slots[at];
        at = (at + 1u) & (NAVIGATION_PAINT_IMAGE_SLOTS - 1u);
    }
    return NULL;
}

static const ImageResource *navigation_paint_document_image(
    uint8_t *slots, const ImageResources *images, const lxb_dom_node_t *node)
{
    if (node == NULL || images->count == 0) return NULL;
    const uint8_t *slot = navigation_paint_image_slot(slots, images, node);
    return slot == NULL || *slot == 0 ? NULL : &images->items[*slot - 1u];
}

/* Only an exact, newly appended layer may fill a reserved inline sprite.
   Its visual target borrows the same stylesheet source as the original
   layer. A table move preserves indices, not ImageResource pointers. */
static const ImageResource *navigation_paint_background(
    const LayoutDocument *layout, const ImageResources *images,
    const DrawCommand *command)
{
    for (size_t i = 0; i < layout->visual_priority_count; i++) {
        const ImagePriorityTarget *target = &layout->visual_priority_targets[i];
        if (target->kind != IMAGE_PRIORITY_KIND_BACKGROUND
            || target->pseudo != PSEUDO_NONE
            || (const char *) target->node != command->text) continue;
        const ImageResource *image = images_find_background_source(
            images, target->node, target->source, PSEUDO_NONE);
        return image != NULL && image->source_hash != 0
            && image >= images->items + layout->image_resource_count
            ? image : NULL;
    }
    return NULL;
}

static bool navigation_publish_fixed_image_paint(NavigationSession *session)
{
    NavigationPage *page = &session->page;
    LayoutDocument *layout = &page->layout;
    /* A live realm is safe too when its journal is clean and the exact
       committed generations still match. Queued author tasks run later;
       any mutation they make must go through ordinary replacement flow. */
    if (page->runtime != NULL
        && script_runtime_has_pending_mutations(page->runtime))
        return NAVIGATION_FIXED_REFUSED("mutations");
    if (page->layout_provisional || session->style_rebuild_required
        || layout->count == 0)
        return NAVIGATION_FIXED_REFUSED("provisional");
    if (layout->image_content_generation != page->document.content_generation)
        return NAVIGATION_FIXED_REFUSED("content-gen");
    if (layout->image_style_generation != document_style_generation()
        || layout->image_sheet_generation != page->stylesheet.build_generation)
        return NAVIGATION_FIXED_REFUSED("style-gen");
    if (layout->image_resource_count > page->images.count)
        return NAVIGATION_FIXED_REFUSED("table-shrunk");
    ImageResources *images = &page->images;
    if (images->count > IMAGE_TRACKED_NODE_LIMIT)
        return NAVIGATION_FIXED_REFUSED("image-index-limit");
    uint8_t slots[NAVIGATION_PAINT_IMAGE_SLOTS] = {0};
    for (size_t i = 0; i < images->count; i++) {
        const ImageResource *image = &images->items[i];
        if (image->node == NULL || image->is_background || image->is_mask)
            continue;
        uint8_t *slot = navigation_paint_image_slot(slots, images, image->node);
        if (slot == NULL) return NAVIGATION_FIXED_REFUSED("image-index-full");
        if (*slot == 0) *slot = (uint8_t) (i + 1u);
    }
    /* Resource-table growth can move every ImageResource, not just the new
       images. Preflight the entire list without dereferencing old pointers.
       Unknown paint/intrinsic forms retain the transactional full rebuild.
       A filter code is a colour transform of the command's own pixels
       (grayscale, invert, ...), painted with it, so an arriving image changes
       nothing outside its box and needs no flow for it. A backdrop blur
       samples what lies under it.
       A ratio slot's box is the loaded box only at exactly its attribute
       size. Every one about to bind is checked here, before the binding
       below mutates anything: its image may have been in the table,
       unloaded, when the layout was built, so it is not only the suffix. */
    struct { int64_t l, t, r, b; } blur_rects[64];
    size_t blur_count = 0;
    bool blur_overflow = false;
    /* Match every new background in this existing command pass, avoiding
       another scan of the whole page per icon. No binding until all pass. */
    uint8_t covered[(IMAGE_TRACKED_NODE_LIMIT + 7u) / 8u] = {0};
    for (size_t i = 0; i < layout->count; i++) {
        const DrawCommand *command = &layout->commands[i];
        unsigned blur = draw_command_backdrop_blur(command);
        if (blur != 0) {
            if (blur_count < sizeof(blur_rects) / sizeof(blur_rects[0])) {
                blur_rects[blur_count].l = (int64_t) command->x - (int64_t) blur;
                blur_rects[blur_count].t = (int64_t) command->y - (int64_t) blur;
                blur_rects[blur_count].r = (int64_t) command->x + command->width
                                           + (int64_t) blur;
                blur_rects[blur_count].b = (int64_t) command->y + command->height
                                           + (int64_t) blur;
                blur_count++;
            } else {
                blur_overflow = true;
            }
        }
        if (command->type == DRAW_IMAGE && command->image == NULL
            && (command->font_family & LAYOUT_IMAGE_SLOT_BACKGROUND) != 0) {
            const ImageResource *next =
                navigation_paint_background(layout, images, command);
            if (next == NULL) continue;
            if (command->image_fit != LAYOUT_IMAGE_FIT_SPRITE
                || !image_resource_available(next)
                || image_resource_intrinsic_width(next) <= 0
                || image_resource_intrinsic_width(next)
                    != image_resource_intrinsic_height(next))
                return NAVIGATION_FIXED_REFUSED("background-geometry");
            size_t index = (size_t) (next - images->items);
            covered[index / 8u] |= (uint8_t) (1u << (index % 8u));
        }
        if (command->type == DRAW_IMAGE && command->image == NULL
            && (command->font_family & LAYOUT_IMAGE_SLOT_RATIO) != 0) {
            lxb_dom_node_t *node = (lxb_dom_node_t *) command->text;
            const ImageResource *next = navigation_paint_document_image(
                slots, images, node);
            if (image_resource_available(next)
                && !layout_ratio_image_matches(&page->stylesheet, node, next))
                return NAVIGATION_FIXED_REFUSED("ratio-size");
        }
    }
    /* Already-laid-out intrinsic images and SVGs need no new proof. Only the
       newly appended suffix can change geometry. Table moves were rebound as
       they happened (ImageResources.items_moved). */
    for (size_t i = layout->image_resource_count; i < page->images.count; i++) {
        const ImageResource *image = &page->images.items[i];
        if (image->is_background) {
            if (blur_count != 0 || blur_overflow
                || !(covered[i / 8u] & (1u << (i % 8u))))
                return NAVIGATION_FIXED_REFUSED("background");
            continue;
        }
        if (image->is_canvas) return NAVIGATION_FIXED_REFUSED("canvas");
        if (image->is_mask && (image->pseudo != PSEUDO_NONE
            || image != images_find_mask_node(&page->images, image->node)))
            return NAVIGATION_FIXED_REFUSED("mask");
        bool found = false;
        for (size_t j = 0; j < layout->count; j++) {
            const DrawCommand *command = &layout->commands[j];
            if (command->type == DRAW_IMAGE
                && command->text == (const char *) image->node
                && (image->is_mask
                    ? (command->font_family & LAYOUT_IMAGE_SLOT_MASK) != 0
                    : command->text_length == 0
                      && (command->font_family & LAYOUT_IMAGE_SLOT_MASK) == 0)
                && command->width > 0 && command->height > 0) {
                if (image->is_mask && command->image == NULL) {
                    DrawCommand probe = *command;
                    if (!layout_bind_fixed_mask_image(&page->stylesheet, &probe, image))
                        return NAVIGATION_FIXED_REFUSED("mask-bind");
                }
                found = true;
                break;
            }
        }
        if (!found) return NAVIGATION_FIXED_REFUSED("no-box");
    }
    if (blur_count != 0 || blur_overflow) {
        for (size_t i = 0; i < layout->count; i++) {
            const DrawCommand *command = &layout->commands[i];
            if (command->type != DRAW_IMAGE || command->text == NULL
                || command->image != NULL) continue;
            bool mask_slot =
                (command->font_family & LAYOUT_IMAGE_SLOT_MASK) != 0;
            if (!mask_slot && command->text_length != 0) continue;
            const ImageResource *next = mask_slot
                ? images_find_mask_node(&page->images,
                                        (lxb_dom_node_t *) command->text)
                : navigation_paint_document_image(
                    slots, images, (lxb_dom_node_t *) command->text);
            if (!image_resource_available(next)) continue;
            if (blur_overflow) return NAVIGATION_FIXED_REFUSED("backdrop");
            int64_t il = command->x;
            int64_t it = command->y;
            int64_t ir = il + command->width;
            int64_t ib = it + command->height;
            for (size_t k = 0; k < blur_count; k++) {
                if (il < blur_rects[k].r && ir > blur_rects[k].l
                    && it < blur_rects[k].b && ib > blur_rects[k].t) {
                    return NAVIGATION_FIXED_REFUSED("backdrop");
                }
            }
        }
    }
    bool unresolved = false;
    int alt_margin = 0;
    int left = INT_MAX, top = INT_MAX, right = INT_MIN, bottom = INT_MIN;
    for (size_t i = 0; i < layout->count; i++) {
        DrawCommand *command = &layout->commands[i];
        if (command->type == DRAW_TEXT && command->opacity_scale != 0
            && (command->radius & LAYOUT_TEXT_IMAGE_ALT) != 0
            && image_resource_available(navigation_paint_document_image(slots, images,
                (lxb_dom_node_t *) command->image))) {
            command->opacity_scale = 0;
            command->radius |= LAYOUT_TEXT_FIND_EXCLUDED;
            int margin = command->font_size > 0 ? command->font_size : command->height;
            if (margin > alt_margin) alt_margin = margin;
        }
        if (command->type != DRAW_IMAGE || command->text == NULL) continue;
        bool mask_slot = (command->font_family & LAYOUT_IMAGE_SLOT_MASK) != 0;
        bool background =
            (command->font_family & LAYOUT_IMAGE_SLOT_BACKGROUND) != 0;
        if (!mask_slot && !background && command->text_length != 0) continue;
        const ImageResource *next = background
            ? navigation_paint_background(layout, images, command)
            : mask_slot
            ? images_find_mask_node(&page->images, (lxb_dom_node_t *) command->text)
            : navigation_paint_document_image(
                slots, images, (lxb_dom_node_t *) command->text);
        bool available = image_resource_available(next);
        if (command->image == NULL && available) {
            int r = command->x > INT_MAX - command->width
                ? INT_MAX : command->x + command->width;
            int b = command->y > INT_MAX - command->height
                ? INT_MAX : command->y + command->height;
            if (command->x < left) left = command->x;
            if (command->y < top) top = command->y;
            if (r > right) right = r;
            if (b > bottom) bottom = b;
        }
        if (mask_slot && command->image == NULL && available) {
            /* Preflight above proved the stable layer ID. Its decoded
               intrinsic dimensions only affect paint, never this box. */
            (void) layout_bind_fixed_mask_image(&page->stylesheet, command, next);
        } else command->image = available ? next : NULL;
        if (background && available) {
            command->text = NULL;
            command->font_family &= (uint8_t) ~LAYOUT_IMAGE_SLOT_BACKGROUND;
        }
        if (!available) unresolved = true;
    }
    for (size_t i = 0; i < layout->visual_priority_count; i++) {
        const ImagePriorityTarget *target = &layout->visual_priority_targets[i];
        const ImageResource *image = target->kind == IMAGE_PRIORITY_KIND_BACKGROUND
            ? images_find_background_source(&page->images, target->node,
                target->source, target->pseudo)
            : target->kind == IMAGE_PRIORITY_KIND_MASK
            ? images_find_mask_source(&page->images, target->node,
                target->source, target->pseudo)
            : target->kind == IMAGE_PRIORITY_KIND_DOCUMENT
                ? navigation_paint_document_image(slots, images, target->node)
                : NULL;
        if (!image_resource_available(image))
            unresolved = true;
    }
    if (!layout->visual_priority_overflow)
        layout->unresolved_external_visuals = unresolved;
    /* The retained command boxes already include layout translations and
       transforms. Fixed/sticky images keep those boxes; the renderer rebinds
       their resources and retires any fixed-image raster it previously built.
       Expanding filters declined above.
       Keep unrelated tiles and the active frame job, not just flow geometry. */
    /* Fallback glyph ink may overhang its advance box. Retire neighboring
       tiles conservatively too, including large/italic authored alt fonts. */
    if (alt_margin > 0 && right > left && bottom > top) {
        left = left < INT_MIN + alt_margin ? INT_MIN : left - alt_margin;
        top = top < INT_MIN + alt_margin ? INT_MIN : top - alt_margin;
        right = right > INT_MAX - alt_margin ? INT_MAX : right + alt_margin;
        bottom = bottom > INT_MAX - alt_margin ? INT_MAX : bottom + alt_margin;
    }
    navigation_set_damage(session, left, top, right, bottom);
    session->canvas_paint_damage_pending = true;
    layout->image_resource_count = page->images.count;
    navigation_publish_layout(session);
    /* Publish availability to DOM image consumers too. This queues load
       tasks for a later runtime turn; it must not invoke onload in the
       middle of the retained-paint transaction. */
    if (page->runtime != NULL) {
        /* A CSSOM snapshot may borrow the former image table or contain
           empty slots. Keep it from being adopted over these new pixels. */
        script_runtime_set_layout(page->runtime, layout, session->viewport.css_height);
        script_runtime_set_images(page->runtime, &page->images);
    }
    return true;
}

static bool navigation_publish_deferred_images(NavigationSession *session)
{
    NavigationPage *page = &session->page;
    if (page->deferred_image_publication_age == 0) return true;
    page->deferred_image_publication_age = 0;
    if (session->deferred_image_ready != NULL)
        session->deferred_image_ready(session->deferred_image_ready_opaque, session);
    /* A pending visual batch owns the next replacement flow. Let its short
       coalescing window include this completed document-image batch. */
    if (page->visual_image_publication_pending) return true;
    if (navigation_publish_fixed_image_paint(session)) return true;
    /* The images around one position share a flow: on a page whose relayout
       takes seconds, one per pair would hold them all back further. Off-screen
       initial-queue batches also coalesce until a visible batch or the queue
       drains. */
    size_t queue_end = page->deferred_image_rank_valid
        ? page->deferred_image_eligible_end : page->deferred_image_count;
    bool batch_offscreen = false;
    if (page->deferred_image_cursor < page->deferred_image_count) {
        const NavigationEntry *entry = navigation_current(session);
        int scroll_y = entry == NULL ? 0 : entry->scroll_y;
        batch_offscreen = navigation_deferred_image_distance(
            session, &page->deferred_image_targets[page->deferred_image_cursor],
            scroll_y, NULL, NULL) > 0;
    }
    if ((page->deferred_images_from_viewport || batch_offscreen)
        && page->deferred_image_cursor + page->deferred_image_batch_count
               < queue_end) {
        page->deferred_image_publication_age = 1;
        navigation_image_event(session, "deferred-hold", 0, 0);
        return true;
    }
    /* Pages that relayout provisionally show each batch in a fraction of a
       second. Otherwise a batch the paint above could not show needs a full
       relayout costing about what the committed layout cost: on a page this
       large, seconds of blocked input per pair of images. Its images wait
       for the page's next flow, and the queue ends here. */
    if (!navigation_image_publication_allowed(session)) {
#ifdef TILEFINCH_PSP_VALIDATION_LOG
        char message[160];
        snprintf(message, sizeof(message),
                 "tilefinch-deferred-images: skipped targets=%zu work=%zu limit=%zu",
                 page->deferred_image_count - page->deferred_image_cursor,
                 page->layout.layout_work_units,
                 session->maximum_publication_work_units);
        tilefinch_platform_log_message(message);
#endif
        navigation_deferred_images_finish(session);
        return false;
    }
    navigation_image_trigger_note(session, "deferred");
    session->page.relayout_dom_unchanged = true;
    bool relaid = navigation_relayout(session);
    session->page.relayout_dom_unchanged = false;
    if (!relaid) {
        session->performance.background_image_failures++;
        navigation_deferred_images_finish(session);
        return false;
    }
    session->performance.background_image_relayouts++;
    return true;
}

/* An optional image publication also yields to page input queued during
   the decode before it. */
#define NAVIGATION_IMAGE_PUBLICATION \
    (TILEFINCH_COOPERATE_OPTIONAL_PUBLICATION \
     | TILEFINCH_COOPERATE_IMAGE_PUBLICATION)

static NavigationBackgroundWorkOutcome navigation_publish_visual_images(
    NavigationSession *session)
{
    NavigationPage *page = &session->page;
    if (!page->visual_image_publication_pending)
        return NAVIGATION_BACKGROUND_WORK_SUCCESS;
    /* No author mutation is part of this static resource publication. New
       input can abandon its replacement layout, keeping both the incumbent
       and decoded resources for the next idle turn. Intrinsic masks and
       backgrounds still require full flow. */
    bool optional = page->runtime == NULL && !session->style_rebuild_required;
    bool coalesce_visual = !session->style_rebuild_required
        && (page->runtime == NULL
            || !script_runtime_has_pending_mutations(page->runtime));
    bool allowed = !optional
        || tilefinch_platform_cooperate_at(
            "optional-image-publication", 1, NAVIGATION_IMAGE_PUBLICATION);
    bool painted = allowed && navigation_publish_fixed_image_paint(session);
    /* Masks and intrinsic images genuinely need flow. Give the existing
       bounded document-image job at most two owner pumps to join that flow,
       rather than laying the whole page out separately for adjacent arrivals.
       A slow response never extends this window to its network deadline. */
    if (allowed && !painted && coalesce_visual && page->image_continuation_pending
        && page->deferred_image_targets != NULL
        && !fetch_scheduler_held(page->resource_scheduler)
        && page->visual_image_publication_age++ < 2u) {
        (void) navigation_run_deferred_image_work(session);
        if (page->image_continuation_pending) {
            if (optional) {
                (void) tilefinch_platform_cooperate_at(
                    "optional-image-publication", 0, NAVIGATION_IMAGE_PUBLICATION);
            }
            return page->loaded ? NAVIGATION_BACKGROUND_WORK_SUCCESS
                : NAVIGATION_BACKGROUND_WORK_HARD_FAILURE;
        }
    }
    if (allowed && !painted) navigation_image_trigger_note(session, "visual");
    bool adopted = painted;
    if (!adopted && allowed) {
        session->page.relayout_dom_unchanged = true;
        adopted = navigation_relayout(session);
        session->page.relayout_dom_unchanged = false;
    }
    if (optional)
        (void) tilefinch_platform_cooperate_at(
                "optional-image-publication", 0, NAVIGATION_IMAGE_PUBLICATION);
    if (!page->loaded) return NAVIGATION_BACKGROUND_WORK_HARD_FAILURE;
    if (!allowed || (!adopted && page->loaded && session->layout_build_cancelled))
        return NAVIGATION_BACKGROUND_WORK_SUCCESS;
    page->visual_image_publication_pending = false;
    page->visual_image_publication_age = 0;
    if (!adopted) {
        session->performance.background_image_failures++;
        return NAVIGATION_BACKGROUND_WORK_SOFT_REFUSAL;
    }
    if (!painted) session->performance.background_image_relayouts++;
    return NAVIGATION_BACKGROUND_WORK_SUCCESS;
}

/* The realm that owned the queue's weak node handles was retired (memory,
   a stop, Basic view) and the page kept its DOM. No author script can move a
   node now, so the document's <img> elements are planned again the way a
   script-free page's are, without handles: the ones not yet loaded or failed,
   in document order and within the queue's bound (a viewport look finds any
   past it). The Reader/Basic copy is left out; ranking maps author images to
   it. The walk reads the DOM as it now stands, so a body a memory rescue put
   back is planned as well. */
static void navigation_replan_retired_document_images(
    NavigationSession *session)
{
    NavigationPage *page = &session->page;
    page->deferred_images_replan = false;
    ImagePriorityTarget *targets = page->document.html == NULL ? NULL
        : budget_calloc_category(
              session->budget, BUDGET_CATEGORY_RESOURCE,
              NAVIGATION_VISIBLE_IMAGE_PRIORITY_LIMIT, sizeof(*targets));
    size_t count = 0;
    if (targets != NULL) {
        lxb_dom_node_t *root = lxb_dom_interface_node(page->document.html);
        size_t visited = 0;
        for (lxb_dom_node_t *node = root;
             node != NULL && count < NAVIGATION_VISIBLE_IMAGE_PRIORITY_LIMIT
             && ++visited <= NAVIGATION_DOM_TRAVERSAL_NODE_LIMIT;) {
            bool descend = node != page->reader_root;
            if (descend && node_name_is(node, "img")
                && images_find_node(&page->images, node) == NULL
                && !images_node_failed(&page->images, node)) {
                targets[count++] = (ImagePriorityTarget) {
                    .node = node, .kind = IMAGE_PRIORITY_KIND_DOCUMENT
                };
            }
            if (descend && node->first_child != NULL) {
                node = node->first_child;
                continue;
            }
            while (node != root && node->next == NULL) node = node->parent;
            if (node == root) break;
            node = node->next;
        }
    }
    navigation_release_image_job(page, IMAGE_JOB_FINISHED);
    navigation_clear_image_targets(session->budget, page);
    if (count == 0) {
        budget_free(session->budget, targets);
        navigation_deferred_images_finish(session);
        return;
    }
    page->deferred_image_targets = targets;
    page->deferred_image_count = count;
    page->deferred_image_sheet_generation = page->stylesheet.build_generation;
    page->image_continuation_pending = true;
}

/* Whether an element got a picture since the counts were taken. A further
   element of a picture the page already holds joins the table as an alias
   and loads nothing. */
static bool navigation_images_arrived(const ImageResources *images,
                                      size_t loaded_before,
                                      size_t count_before)
{
    return images->stats.loaded > loaded_before
        || images->count > count_before;
}

static bool navigation_run_deferred_image(NavigationSession *session)
{
    NavigationPage *page = &session->page;
    if (page->deferred_images_replan && page->runtime == NULL
        && page->deferred_image_job == NULL) {
        navigation_replan_retired_document_images(session);
        return true;
    }
    if (page->deferred_image_targets == NULL
        || page->deferred_image_cursor >= page->deferred_image_count) {
        navigation_deferred_images_finish(session);
        return true;
    }
    if (page->deferred_image_job != NULL) {
        size_t count = images_priority_load_target_count(page->deferred_image_job);
        bool current = count <= page->deferred_image_count - page->deferred_image_cursor;
        for (size_t at = 0; current && at < count; at++)
            current = navigation_deferred_target_live(page,
                &page->deferred_image_targets[page->deferred_image_cursor + at]);
        /* Resolve weak identities before the source check can inspect DOM.
           Already-published resources belong to the page, including any
           table changes made by author script between idle pumps. */
        if (!current || !images_priority_load_sources_current(page->deferred_image_job)) {
            navigation_release_image_job(page, IMAGE_JOB_RETIRE);
            page->deferred_image_rank_valid = false;
            (void) navigation_publish_deferred_images(session);
            return true;
        }
    }
    if (page->deferred_image_job == NULL) {
        ImagePriorityTarget *current =
            &page->deferred_image_targets[page->deferred_image_cursor];
        /* Memory refused its raster: no retry until memory frees up. */
        if (!navigation_deferred_target_live(page, current)
            || images_node_memory_refused(&page->images, current->node,
                                          budget_remaining(session->budget))) {
            current->retry_count = 0;
            current->retry_delay = 0;
            page->deferred_image_cursor++;
            return true;
        }
        if (current->retry_delay != 0) {
            current->retry_delay--;
            return true;
        }
        const NavigationEntry *entry = navigation_current(session);
        int scroll_y = entry == NULL ? 0 : entry->scroll_y;
        /* Both static and mutable plans need a complete stable ranking.
           Recompute after scrolling or layout changes, not per request. */
        if (current->retry_count == 0
            && (!page->deferred_image_rank_valid
                || page->deferred_image_rank_scroll_y != scroll_y)) {
            session->performance.background_image_rank_scans++;
            navigation_rank_deferred_images(session, scroll_y);
            current = &page->deferred_image_targets[
                page->deferred_image_cursor];
        }
        if (page->deferred_image_rank_valid
            && page->deferred_image_cursor >= page->deferred_image_eligible_end) {
            navigation_flush_deferred_batch(page, "eligible-end");
            page->image_continuation_pending = false;
            return true;
        }
        ImagePriorityTarget *target = current;
        /* An inline image can be represented by display commands without
           its own node-box entry. Missing geometry lowers priority; it is
           not proof that the image is hidden or should be dropped. */
        if (!navigation_deferred_target_live(page, target)) {
            page->deferred_image_cursor++;
            return true;
        }
        /* The ordinary image count remains the successful-page budget. Add
           back only attempts already lost to failure, so a failed visible
           prefix does not crowd an offscreen thumbnail out while a large
           document still cannot turn the retry rule into extra successes.
           The loader also clamps this value to the view's attempt limit. */
        const ExternalImageStats *stats = &page->images.stats;
        size_t maximum_attempts = image_attempt_window(
            session->budget, session->maximum_images, stats->failed);
        size_t spent = image_attempts_spent(stats);
        /* Past a spent count, the queue a commit planned would only start
           refused batches, each with its retry, while the looks at the
           reader's position it holds back wait. Nearest first, its head
           off screen means nothing on screen is left in it: it gives way
           to those looks, which find the rest as the reader reaches it. */
        bool spent_plan = !page->deferred_images_from_viewport
            && spent >= maximum_attempts;
        if (spent_plan && navigation_deferred_image_distance(
                              session, target, scroll_y, NULL, NULL) != 0) {
            navigation_deferred_images_finish(session);
            page->viewport_images_pending = true;
            return true;
        }
        /* The reader's position bounds this queue, and what is on screen of
           a spent plan, not the image count. */
        if (page->deferred_images_from_viewport || spent_plan) {
            size_t pair = image_attempt_window(session->budget, spent, 2);
            if (pair > maximum_attempts) maximum_attempts = pair;
        }
        size_t batch_count = 1u;
        uint64_t near_distance = (uint64_t) session->viewport.css_height * 2u;
        uint64_t current_distance = navigation_deferred_image_distance(
            session, target, scroll_y, NULL, NULL);
        if (target->retry_count == 0
            && page->deferred_image_cursor + 1u
                   < page->deferred_image_eligible_end) {
            ImagePriorityTarget *next = &page->deferred_image_targets[
                page->deferred_image_cursor + 1u];
            uint16_t next_width = next->display_width;
            uint16_t next_height = next->display_height;
            uint64_t next_distance = navigation_deferred_image_distance(
                session, next, scroll_y, &next_width, &next_height);
            /* Pair within the visible/near/far priority class. Offscreen
               eager images otherwise force a separate page flow each, even
               though the existing two-response transaction can publish them
               together. Never hold a visible image for an offscreen peer, or
               mix near eager decodes with far encoded-only fetches. */
            if ((current_distance == 0) == (next_distance == 0)
                && (current_distance <= near_distance)
                       == (next_distance <= near_distance)
                && navigation_deferred_target_live(page, next)
                && next->retry_count == 0) {
                next->display_width = next_width;
                next->display_height = next_height;
                batch_count = 2u;
            }
        }
        page->deferred_image_job = images_priority_load_begin_batch(
            &page->document, &page->stylesheet, &page->images, target,
            batch_count,
            session->budget, page->resource_base_url, page->document_url,
            page->referrer_policy, maximum_attempts,
            session->maximum_image_bytes,
            session->maximum_image_file_bytes,
            session->maximum_decoded_image_bytes,
            session->resource_timeout_ms, page->resource_scheduler,
            session->browser_session);
        if (page->deferred_image_job == NULL) {
            navigation_deferred_image_failed(session, target);
            return true;
        }
        /* Far off-screen rasters keep their encoded bytes and intrinsic size
           without decoding persistent RGBA buffers until scrolled near. */
        if (current_distance > near_distance) {
            images_priority_load_set_eager_decode(
                page->deferred_image_job, false);
        }
        page->deferred_image_batch_count = (uint8_t) batch_count;
    }

    size_t loaded_before = page->images.stats.loaded;
    size_t image_count = page->images.count;
    navigation_bind_page_images_moved(session);
    session->performance.background_image_batches++;
    ImagePriorityLoadStatus status = images_priority_load_pump(
        page->deferred_image_job);
    size_t admitted_batch = images_priority_load_target_count(
        page->deferred_image_job);
    if (admitted_batch != 0
        && admitted_batch < page->deferred_image_batch_count) {
        page->deferred_image_batch_count = (uint8_t) admitted_batch;
    }
    size_t added = page->images.stats.loaded >= loaded_before
        ? page->images.stats.loaded - loaded_before : 0;
    if (added <= SIZE_MAX
                 - session->performance.background_images_loaded) {
        session->performance.background_images_loaded += added;
    } else {
        session->performance.background_images_loaded = SIZE_MAX;
    }
    session->images = &page->images;
    navigation_ensure_layout_reuse(session);
    layout_reuse_cache_update_images(page->layout_reuse, &page->images);
    if (navigation_images_arrived(&page->images, loaded_before,
                                  image_count)) {
        navigation_image_event(session, "deferred-added", added,
                               (size_t) status);
        if (page->deferred_image_publication_age == 0)
            page->deferred_image_publication_age = 1;
        /* Decoded resources are page-owned even while layout publication
           waits briefly for the other member of this two-image batch. */
        images_priority_load_commit_progress(page->deferred_image_job);
    }
    if (page->deferred_image_publication_age != 0) {
        /* At most three further owner pumps spent waiting on the network: a
           slow second response cannot hold the first image until its
           network timeout. A pump that took a response or decoded does not
           count: a second image already here joins the first one's flow
           instead of costing a flow of its own a moment later. No bigger
           queue, retained DOM cursor, or unbounded settle delay. */
        if (status == IMAGE_PRIORITY_LOAD_PENDING
            && (images_priority_load_progressed(page->deferred_image_job)
                || page->deferred_image_publication_age++ < 4)) return true;
        if (!navigation_publish_deferred_images(session)) return true;
    }
    if (status == IMAGE_PRIORITY_LOAD_PENDING) return true;
    ImagePriorityTarget *target =
        &page->deferred_image_targets[page->deferred_image_cursor];
    size_t batch_count = page->deferred_image_batch_count == 0
        ? 1u : page->deferred_image_batch_count;
    navigation_release_image_job(page, IMAGE_JOB_FINISHED);
    size_t available = navigation_deferred_image_available_prefix(
        page, batch_count);
    if (status == IMAGE_PRIORITY_LOAD_FAILED || available < batch_count) {
        /* Individual image failures are intentionally soft inside the image
           loader, so a completed batch can still contain a missing suffix.
           Attribute either shape to the first still-missing target rather
           than re-fetching a thumbnail that is already visible. If
           completions arrived out of order, the prefix remains zero and the
           ordinary retry path safely revisits target 0; a retained target 1
           resource is reused later without another transport request. */
        page->deferred_image_cursor += available;
        target = page->deferred_image_cursor < page->deferred_image_count
            ? &page->deferred_image_targets[page->deferred_image_cursor]
            : NULL;
        if (target != NULL) navigation_deferred_image_failed(session, target);
    } else {
        for (size_t at = 0; at < batch_count; at++) {
            ImagePriorityTarget *completed = &page->deferred_image_targets[
                page->deferred_image_cursor + at];
            completed->retry_count = 0;
            completed->retry_delay = 0;
        }
        page->deferred_image_cursor += batch_count;
    }
    if (page->deferred_image_cursor >= page->deferred_image_count) {
        navigation_deferred_images_finish(session);
    }
    return true;
}

/* The images looked for at one position, nearest first. More are found by
   the next pass; this bounds the work between two looks at the input. */
#define NAVIGATION_VIEWPORT_IMAGE_BATCH 16u

/* A quota that refused an image can still be some way from full, so eviction
   works toward leaving a quarter of it free rather than toward the limit. */
static size_t navigation_image_quota_room(size_t maximum)
{
    return maximum - maximum / 4u;
}

/* How far below its place in the document the reader sees paint [start, end)
   of `layout`: a fixed layer shows at its place on the screen, however far
   down the document it was laid out, and a sticky one at its offset. */
static int64_t navigation_shown_shift(const NavigationSession *session,
                                      const LayoutDocument *layout,
                                      size_t start, size_t end)
{
    if (layout->fixed_count == 0 && layout->sticky_count == 0) return 0;
    const NavigationEntry *entry = navigation_current(session);
    int scroll_y = entry == NULL ? 0 : entry->scroll_y;
    for (size_t r = 0; r < layout->fixed_count; r++) {
        const FixedRange *range = &layout->fixed_ranges[r];
        if (start < range->command_start || end > range->command_end) continue;
        int64_t top = range->from_bottom
            ? (int64_t) session->viewport.css_height - range->inset
                - range->height
            : range->inset;
        return scroll_y + top - range->origin_y;
    }
    int shift = 0;
    for (size_t r = 0; r < layout->sticky_count; r++) {
        const StickyRange *range = &layout->sticky_ranges[r];
        if (start < range->command_start || end > range->command_end) continue;
        int offset = layout_sticky_offset(layout, range, scroll_y,
                                          session->viewport.css_height);
        if (offset > shift || (shift <= 0 && offset < shift)) shift = offset;
    }
    return shift;
}

/* Removes tracked images far from the reader to make room for `slots` entries
   and for bytes. Only an image whose box does not depend on its resource is
   removed (a slot naming its node), so the page cannot shift under the reader,
   and none of a fixed layer, which paints at any scroll; a sticky layer's
   count where the reader sees them. Entries of retired elements have no use
   at all and go first. */
void navigation_evict_far_images(
    NavigationSession *session, int64_t band_top, int64_t band_bottom,
    size_t slots)
{
    NavigationPage *page = &session->page;
    ImageResources *images = &page->images;
    LayoutDocument *layout = &page->layout;
    size_t previous_count = images->count;
    if (previous_count == 0 || previous_count > IMAGE_TRACKED_NODE_LIMIT)
        return;
    uint32_t distances[IMAGE_TRACKED_NODE_LIMIT];
    uint8_t remap[IMAGE_TRACKED_NODE_LIMIT];
    bool kept[IMAGE_TRACKED_NODE_LIMIT] = {false};
    for (size_t i = 0; i < previous_count; i++)
        distances[i] = images->items[i].node == NULL
            && image_resource_evictable(&images->items[i]) ? UINT32_MAX : 0;
    for (size_t i = 0; i < layout->count; i++) {
        const DrawCommand *command = &layout->commands[i];
        if (command->type != DRAW_IMAGE || command->image == NULL
            || command->image < images->items
            || command->image >= images->items + previous_count) continue;
        size_t at = (size_t) (command->image - images->items);
        int64_t top = command->y + navigation_shown_shift(
            session, layout, i, i + 1u);
        int64_t bottom = top + command->height;
        bool fixed = false;
        for (size_t r = 0; !fixed && r < layout->fixed_count; r++)
            fixed = i >= layout->fixed_ranges[r].command_start
                && i < layout->fixed_ranges[r].command_end;
        if (kept[at] || fixed || command->text == NULL
            || command->text != (const char *) command->image->node
            || !image_resource_evictable(command->image)
            || (bottom > band_top && top < band_bottom)) {
            kept[at] = true;
            distances[at] = 0;
            continue;
        }
        int64_t distance = bottom <= band_top
            ? band_top - bottom + 1 : top - band_bottom + 1;
        if (distance >= UINT32_MAX) distance = UINT32_MAX - 1;
        if (distance > distances[at]) distances[at] = (uint32_t) distance;
    }
    bool released = false;
    if (images_evict_farthest(images, distances, slots,
            navigation_image_quota_room(session->maximum_image_bytes),
            navigation_image_quota_room(session->maximum_decoded_image_bytes),
            remap, &released) == 0) return;
    images_retarget_plan_discard(images);
    (void) layout_remap_image_resources(layout, remap, previous_count, images);
    layout->image_resource_count = images->count;
    if (session->image_table_moved != NULL)
        session->image_table_moved(session->image_table_moved_opaque, session,
            (uintptr_t) images->items, previous_count, remap);
    /* A freed surface's address can return under another image. A new layout
       generation with no damage drops what the render shell keeps by address;
       the painted tiles stay valid. */
    if (released) navigation_publish_undamaged_generation(session);
    session->performance.viewport_image_evictions +=
        previous_count - images->count;
}

/* Backgrounds and masks the laid-out page wanted around the reader and has
   no entry for. Layout resolved their styles anyway and kept the list, so this
   costs no style work. One that failed stays failed until its source changes,
   and none of them can be evicted, so they cannot come and go. They are few
   distinct icons: one batch, loaded in the next idle turn. */
static void navigation_queue_revealed_visuals(
    NavigationSession *session, int64_t band_top, int64_t band_bottom,
    bool *more)
{
    NavigationPage *page = &session->page;
    const LayoutDocument *layout = &page->layout;
    ImagePriorityTarget found[NAVIGATION_VIEWPORT_IMAGE_BATCH];
    size_t count = 0;
    for (size_t i = 0; i < layout->visual_priority_count; i++) {
        const ImagePriorityTarget *target = &layout->visual_priority_targets[i];
        if (target->kind == IMAGE_PRIORITY_KIND_DOCUMENT
            || images_node_failed(&page->images, target->node)) continue;
        const ImageResource *held = target->kind == IMAGE_PRIORITY_KIND_MASK
            ? images_find_mask_source(&page->images, target->node,
                                      target->source, target->pseudo)
            : images_find_background_source(&page->images, target->node,
                                            target->source, target->pseudo);
        if (held != NULL) continue;
        const LayoutNodeBox *box = layout_box_for_node(layout, target->node);
        if (box == NULL) continue;
        int64_t top = box->y + navigation_shown_shift(
            session, layout, box->command_start, box->command_end);
        if (top + box->height <= band_top || top >= band_bottom) continue;
        if (count == NAVIGATION_VIEWPORT_IMAGE_BATCH) {
            *more = true;
            break;
        }
        found[count++] = *target;
    }
    if (count == 0) return;
    size_t room = page->images.count < IMAGE_TRACKED_NODE_LIMIT
        ? IMAGE_TRACKED_NODE_LIMIT - page->images.count : 0;
    if (count > room)
        navigation_evict_far_images(session, band_top, band_bottom, count - room);
    ImagePriorityTarget *targets = budget_alloc_array(
        session->budget, count, sizeof(*targets));
    if (targets == NULL) return;
    memcpy(targets, found, count * sizeof(*targets));
    page->visual_batch_targets = targets;
    page->visual_batch_count = count;
    page->visual_batch_sheet_generation = page->stylesheet.build_generation;
}

typedef struct {
    struct {
        lxb_dom_node_t *node;
        int64_t distance;
    } items[NAVIGATION_VIEWPORT_IMAGE_BATCH];
    size_t count;
    bool more; /* one was left out */
} NavigationNearest;

static void navigation_nearest_add(NavigationNearest *nearest,
                                   lxb_dom_node_t *node, int64_t distance)
{
    size_t at = nearest->count;
    while (at != 0 && distance < nearest->items[at - 1u].distance) at--;
    if (nearest->count == NAVIGATION_VIEWPORT_IMAGE_BATCH) nearest->more = true;
    else nearest->count++;
    if (at == NAVIGATION_VIEWPORT_IMAGE_BATCH) return;
    memmove(&nearest->items[at + 1u], &nearest->items[at],
            (nearest->count - 1u - at) * sizeof(nearest->items[0]));
    nearest->items[at].node = node;
    nearest->items[at].distance = distance;
}

/* Admission refuses what the page's bounds cannot hold and never comes back
   to it, so whatever the reader reaches after the bound is spent stays blank.
   Find the unresolved images in and around the viewport from the laid-out page
   and make room for them. The image count limits what a page starts on its
   own; these are bounded by the reader's position instead, a batch per half
   viewport moved, so they do not spend it, and the byte quotas still hold.
   Inline SVG is rasterized here; it needs no network. An <img> goes through
   the deferred queue, which fetches without blocking input. Everything is
   proportional to the page's boxes and commands and to one batch of images:
   no document walk and no style reset. */
static void navigation_admit_viewport_images(NavigationSession *session)
{
    NavigationPage *page = &session->page;
    const NavigationEntry *entry = navigation_current(session);
    int scroll_y = entry == NULL ? 0 : entry->scroll_y;
    bool moved = page->viewport_images_moved;
    bool reveal = page->image_reveal_look;
    /* A look owed only to the <noscript> fallback takes nothing else: the
       rest was looked for when it was last owed. */
    bool fallbacks_only = page->noscript_look_only && !reveal && !moved;
    page->noscript_look = false;
    page->noscript_look_only = false;
    page->viewport_images_pending = false;
    page->viewport_images_moved = false;
    page->image_reveal_look = false;
    page->viewport_images_scroll_y = scroll_y;
    session->performance.viewport_image_looks++;
    size_t evictions = session->performance.viewport_image_evictions;
    /* Targets queued for a position the reader has left. */
    if (moved && page->deferred_images_from_viewport)
        navigation_deferred_images_finish(session);
    int64_t view_top = scroll_y;
    int64_t view_bottom = view_top + session->viewport.css_height;
    int64_t band_top = view_top - session->viewport.css_height;
    int64_t band_bottom = view_bottom + session->viewport.css_height;
    /* Inline SVGs have places of their own: one that cannot be drawn is
       found by every look, and must not keep out an <img>. */
    NavigationNearest found = {0}, svgs = {0};
    size_t documents = 0;
    size_t queued = page->deferred_image_targets == NULL ? 0
        : page->deferred_image_count - page->deferred_image_cursor;
    bool more = false, queue_reached = false;
    if (!fallbacks_only)
        navigation_queue_revealed_visuals(session, band_top, band_bottom, &more);
    /* The boxes, and the <img>s that have none, only a place on their line
       (an inline fragment): an empty one, or their alternative text. */
    size_t boxes = page->layout.node_box_count;
    size_t fragments = layout_inline_fragment_count(&page->layout);
    for (size_t i = 0; i < boxes + fragments; i++) {
        LayoutNodeBox place;
        const LayoutNodeBox *box = &place;
        if (i < boxes) {
            box = &page->layout.node_boxes[i];
        } else {
            const LayoutInlineFragment *fragment = layout_inline_fragment_at(
                &page->layout, i - boxes);
            if (!document_node_is_tag(fragment->node, LXB_TAG_IMG)
                || layout_inline_fragment_first(&page->layout, fragment->node)
                       != fragment
                || layout_box_for_node(&page->layout, fragment->node) != NULL)
                continue;
            memset(&place, 0, sizeof(place));
            place.node = fragment->node;
            place.x = fragment->x;
            place.y = fragment->y;
        }
        if (box->node == NULL
            || box->node->type != LXB_DOM_NODE_TYPE_ELEMENT) continue;
        bool document_image = document_node_is_tag(box->node, LXB_TAG_IMG);
        int64_t top = box->y;
        if (i < boxes && (document_image
                || document_node_is_tag(box->node, LXB_TAG_SVG)))
            top += navigation_shown_shift(session, &page->layout,
                                          box->command_start, box->command_end);
        int64_t bottom = top + box->height;
        if (bottom <= band_top || top >= band_bottom) continue;
        /* An unfilled placeholder's <noscript> image, an <img> taking one
           or an empty box painting one, only once the reader has settled
           (navigation_noscript_images_advance). */
        size_t fallback_length = 0;
        bool placeholder = !document_image
            && image_noscript_placeholder_source(
                   &page->stylesheet, box->node, &fallback_length) != NULL;
        bool fallback = placeholder || (document_image
            && image_noscript_fallback_shown(&page->stylesheet, box->node));
        if (fallback ? !page->noscript_ready : fallbacks_only) continue;
        /* An <img> the page gives no size has none until it loads. */
        if ((box->width <= 0 || box->height <= 0) && !document_image) continue;
        bool is_inline_svg = !document_image && !placeholder
            && document_node_is_tag(box->node, LXB_TAG_SVG);
        if ((!document_image && !placeholder && !is_inline_svg)
            || images_find_node(&page->images, box->node) != NULL
            || (!(fallback && document_image)
                && images_node_failed(&page->images, box->node))
            || images_node_memory_refused(&page->images, box->node,
                                          budget_remaining(session->budget)))
            continue;
        if (document_image) {
            size_t length = 0;
            const char *source = image_select_source(&page->stylesheet,
                                                     box->node, &length);
            /* Its failure with no source came before the fallback. */
            if (source == NULL || length == 0
                || (fallback && images_node_source_failed(
                        &page->images, box->node, source, length))) continue;
        }
        int64_t distance = bottom <= view_top ? view_top - bottom
            : top >= view_bottom ? top - view_bottom : 0;
        navigation_nearest_add(is_inline_svg ? &svgs : &found, box->node,
                               distance);
    }
    more = more || found.more;
    page->viewport_images_pending = more;
    page->image_reveal_look = more && reveal;
    navigation_viewport_look_note(session, scroll_y, false);
    navigation_image_event(session, moved ? "look-moved" : "look",
                           found.count + svgs.count, (size_t) scroll_y);
    if (found.count + svgs.count == 0) return;
    /* A refresh replaces every entry of its nodes, which would renumber the
       table under the layout: an SVG with a background or mask entry is
       only appended to. */
    lxb_dom_node_t *inline_svgs[NAVIGATION_VIEWPORT_IMAGE_BATCH];
    ImagePriorityTarget painted_svgs[NAVIGATION_VIEWPORT_IMAGE_BATCH];
    size_t painted_count = 0;
    ImagePriorityTarget targets[NAVIGATION_VIEWPORT_IMAGE_BATCH];
    /* Offsets past the cursor of the resting queue's targets this look
       reached; they outrank the rest of it when the queue must shrink. */
    size_t reached[NAVIGATION_VIEWPORT_IMAGE_BATCH];
    size_t inline_count = 0, reached_count = 0;
    for (size_t i = 0; i < svgs.count; i++) {
        lxb_dom_node_t *node = svgs.items[i].node;
        bool painted = false;
        for (size_t e = 0; !painted && e < page->images.count; e++)
            painted = page->images.items[e].node == node;
        if (painted)
            painted_svgs[painted_count++] = (ImagePriorityTarget) {
                .node = node, .kind = IMAGE_PRIORITY_KIND_DOCUMENT};
        else inline_svgs[inline_count++] = node;
    }
    for (size_t i = 0; i < found.count; i++) {
        lxb_dom_node_t *node = found.items[i].node;
        /* The resting queue's own target: its rank now finds it a box. */
        bool in_queue = false;
        for (size_t at = 0; !in_queue && at < queued; at++) {
            in_queue = page->deferred_image_targets[
                page->deferred_image_cursor + at].node == node;
            if (in_queue) reached[reached_count++] = at;
        }
        if (in_queue) {
            queue_reached = true;
            continue;
        }
        long handle = page->runtime == NULL ? 0
            : script_runtime_node_weak_handle(page->runtime, node);
        if (page->runtime != NULL && handle == 0) continue;
        targets[documents++] = (ImagePriorityTarget) {
            .node = node, .weak_handle = handle,
            .kind = IMAGE_PRIORITY_KIND_DOCUMENT
        };
    }
    const ExternalImageStats *stats = &page->images.stats;
    size_t room = page->images.count < IMAGE_TRACKED_NODE_LIMIT
        ? IMAGE_TRACKED_NODE_LIMIT - page->images.count : 0;
    size_t wanted = inline_count + painted_count + documents;
    size_t slots = wanted > room ? wanted - room : 0;
    /* A look on a page with bounds to spare makes room only if it must. */
    if (slots != 0 || (images_admission_scarce(&page->images,
                           session->maximum_images, session->maximum_image_bytes,
                           session->maximum_decoded_image_bytes)
            && (stats->encoded_bytes
                    >= navigation_image_quota_room(session->maximum_image_bytes)
                || stats->decoded_bytes >= navigation_image_quota_room(
                       session->maximum_decoded_image_bytes))))
        navigation_evict_far_images(session, band_top, band_bottom, slots);
    size_t entries_before = page->images.count;
    size_t failures_before = page->images.failure_count;
    if (inline_count != 0) {
        size_t loaded_before = page->images.stats.loaded;
        size_t duplicate_before = page->images.stats.duplicate;
        navigation_bind_page_images_moved(session);
        navigation_ensure_layout_reuse(session);
        bool loaded = images_refresh_external_nodes_reusing_layout_styles(
            &page->document, &page->stylesheet, &page->images, inline_svgs,
            inline_count, session->budget, page->resource_base_url,
            page->document_url, page->referrer_policy,
            image_attempt_window(session->budget, image_attempts_spent(stats),
                                 inline_count), session->maximum_image_bytes,
            session->maximum_image_file_bytes,
            session->maximum_decoded_image_bytes,
            session->resource_timeout_ms, page->resource_scheduler,
            session->browser_session, page->layout_reuse, session->fonts,
            session->viewport.css_width);
        /* Input cancelled the walk: the next idle turn looks again. */
        if (!loaded && page->images.stats.load_cancelled) {
            page->viewport_images_pending = true;
            page->image_reveal_look = reveal;
        }
        session->images = &page->images;
        layout_reuse_cache_update_images(page->layout_reuse, &page->images);
        if (loaded && (page->images.stats.loaded != loaded_before
                       || page->images.stats.duplicate != duplicate_before)) {
            page->visual_image_publication_pending = true;
            NAVIGATION_VISUAL_REASON(page->images.stats.loaded != loaded_before
                ? "inline-svg" : "inline-dup");
        }
    }
    if (painted_count != 0) {
        size_t painted_before = page->images.count;
        navigation_bind_page_images_moved(session);
        bool loaded = images_load_external_priority_targets(
            &page->document, &page->stylesheet, &page->images, painted_svgs,
            painted_count, session->budget, page->resource_base_url,
            page->document_url, page->referrer_policy,
            image_attempt_window(session->budget, image_attempts_spent(stats),
                                 painted_count), session->maximum_image_bytes,
            session->maximum_image_file_bytes,
            session->maximum_decoded_image_bytes,
            session->resource_timeout_ms, page->resource_scheduler,
            session->browser_session);
        if (!loaded && page->images.stats.load_cancelled) {
            page->viewport_images_pending = true;
            page->image_reveal_look = reveal;
        }
        session->images = &page->images;
        layout_reuse_cache_update_images(page->layout_reuse, &page->images);
        if (page->images.count != painted_before) {
            page->visual_image_publication_pending = true;
            NAVIGATION_VISUAL_REASON("inline-svg");
        }
    }
    /* Those left out get the next look once some of these are drawn or
       recorded as failed so they are skipped on the next scan. */
    if (svgs.more
        && (page->images.count != entries_before
            || page->images.failure_count != failures_before)) {
        page->viewport_images_pending = true;
        page->image_reveal_look = page->image_reveal_look || reveal;
    }
    /* Whatever else the queue holds has no box and is found again by a later
       look when it gets one, so the reader's position can bound it all. */
    if (queue_reached || documents != 0) {
        page->deferred_images_from_viewport = true;
        page->deferred_image_rank_valid = false;
        page->image_continuation_pending = true;
    }
    /* Everything this look found already waits in the queue, and what lies
       past the batch is farther than all of it. */
    if (queue_reached && documents == 0 && inline_count + painted_count == 0
        && page->visual_batch_targets == NULL
        && evictions == session->performance.viewport_image_evictions)
        navigation_viewport_look_note(session, scroll_y, true);
    if (documents == 0) return;
    /* The rank holds NAVIGATION_VISIBLE_IMAGE_PRIORITY_LIMIT targets. A
       resting queue grows by a batch per look, so past that this batch and
       what the look reached stay and the longest resting of the rest, at
       the queue's front, give way. None of those is near the reader now; a
       later look finds each again once it is. */
    size_t kept = queued;
    if (kept > NAVIGATION_VISIBLE_IMAGE_PRIORITY_LIMIT - documents)
        kept = NAVIGATION_VISIBLE_IMAGE_PRIORITY_LIMIT - documents;
    ImagePriorityTarget *queue = budget_malloc_category(
        session->budget, BUDGET_CATEGORY_RESOURCE,
        (kept + documents) * sizeof(*queue));
    if (queue == NULL) return;
    if (kept == queued) {
        if (queued != 0)
            memcpy(queue,
                   page->deferred_image_targets + page->deferred_image_cursor,
                   queued * sizeof(*queue));
    } else {
        size_t dropped = queued - kept, at_queue = 0;
        for (size_t at = 0; at < queued; at++) {
            bool was_reached = false;
            for (size_t r = 0; !was_reached && r < reached_count; r++)
                was_reached = reached[r] == at;
            if (!was_reached && dropped != 0) {
                dropped--;
                continue;
            }
            queue[at_queue++] = page->deferred_image_targets[
                page->deferred_image_cursor + at];
        }
    }
    memcpy(queue + kept, targets, documents * sizeof(*queue));
    budget_free(session->budget, page->deferred_image_targets);
    page->deferred_image_targets = queue;
    page->deferred_image_count = kept + documents;
    page->deferred_image_cursor = 0;
    page->deferred_image_sheet_generation = page->stylesheet.build_generation;
}

bool navigation_image_publication_allowed(const NavigationSession *session)
{
    return session != NULL && (session->maximum_publication_work_units == 0
        || navigation_relayout_preview_eligible(session)
        || session->page.layout.layout_work_units <= session->maximum_publication_work_units);
}

/* Requests that ended, with a picture or with a recorded failure. */
static size_t navigation_settled_images(const ImageResources *images)
{
    const ExternalImageStats *stats = &images->stats;
    return stats->loaded + stats->duplicate + stats->failed
        + stats->unsupported;
}

/* Loads the backgrounds and masks a look queued
   (navigation_queue_revealed_visuals) and publishes what arrived. */
static NavigationBackgroundWorkOutcome navigation_load_visual_batch(
    NavigationSession *session, NavigationBackgroundWorkOutcome outcome)
{
    NavigationPage *page = &session->page;
    ImagePriorityTarget *targets = page->visual_batch_targets;
    size_t count = page->visual_batch_count;
    uint64_t batch_sheet_generation = page->visual_batch_sheet_generation;
    page->visual_batch_targets = NULL;
    page->visual_batch_count = 0;
    page->visual_batch_sheet_generation = 0;
    if (targets == NULL || count == 0
        || batch_sheet_generation != page->stylesheet.build_generation) {
        budget_free(session->budget, targets);
        if (count != 0) navigation_look_again(page);
        return outcome;
    }
    size_t loaded_before = page->images.stats.loaded;
    size_t settled_before = navigation_settled_images(&page->images);
    size_t image_count = page->images.count;
    navigation_bind_page_images_moved(session);
    ImageLayoutBoxes image_scale;
    navigation_lend_image_scale(session, &image_scale);
    bool loaded = images_load_external_priority_targets(
        &page->document, &page->stylesheet, &page->images, targets,
        count, session->budget, page->resource_base_url,
        page->document_url, page->referrer_policy,
        image_attempt_window(session->budget,
                             image_attempts_spent(&page->images.stats), count),
        session->maximum_image_bytes, session->maximum_image_file_bytes,
        session->maximum_decoded_image_bytes,
        session->resource_timeout_ms, page->resource_scheduler,
        session->browser_session);
    navigation_return_image_boxes(session, &image_scale);
    budget_free(session->budget, targets);
    /* Limits refused the whole batch: another look now would find and refuse
       it again, so the next one waits for the reader to move. */
    if (loaded && page->images.count == image_count
        && navigation_settled_images(&page->images) == settled_before) {
        page->viewport_images_pending = false;
        page->image_reveal_look = false;
    }
    session->images = &page->images;
    navigation_ensure_layout_reuse(session);
    layout_reuse_cache_update_images(page->layout_reuse, &page->images);
    if (loaded && navigation_images_arrived(&page->images, loaded_before,
                                            image_count)) {
        session->performance.background_images_loaded +=
            page->images.stats.loaded - loaded_before;
        page->visual_image_publication_pending = true;
        NAVIGATION_VISUAL_REASON("visual-batch");
        return navigation_publish_visual_images(session);
    } else if (!loaded) {
        session->performance.background_image_failures++;
        if (page->images.stats.load_cancelled) {
            page->viewport_images_pending = true;
            page->image_reveal_look = page->image_reveal_armed;
        }
    }
    return outcome;
}

#ifdef TILEFINCH_TEST_FAULTS

void navigation_test_refuse_next_background_font_relayout(void)
{
    tilefinch_test_faults()->refuse_next_background_font_relayout = true;
}
#endif

static NavigationBackgroundWorkOutcome navigation_web_font_turn(NavigationSession *session)
{
    NavigationBackgroundWorkOutcome outcome = NAVIGATION_BACKGROUND_WORK_SUCCESS;
    size_t faces_loaded = 0;
    size_t failures_before = session->page.external_fonts.failed;
    uint64_t shown_faces = web_font_set_shown_faces(
        stylesheet_web_font_set(&session->page.stylesheet));
    uint64_t started = navigation_now_us();
    bool held = fetch_scheduler_held(session->page.resource_scheduler);
    /* Coalesce back-to-back ready/cached font faces within a short slice so
       multiple faces arriving together share a single replacement relayout
       instead of paying one full layout per face. */
    for (unsigned step = 0;
         !held && fonts_external_loader_pending(&session->page.external_font_loader)
         && step < 4u;
         step++) {
        bool step_loaded = false;
        session->performance.background_font_slices++;
        if (!fonts_external_loader_step(
                &session->page.external_font_loader,
                &session->page.stylesheet, session->budget,
                session->page.resource_base_url,
                session->page.document_url,
                session->page.referrer_policy,
                session->maximum_font_attempts,
                session->maximum_font_bytes,
                session->maximum_font_file_bytes,
                session->maximum_font_face_backend_bytes,
                session->page.resource_scheduler,
                session->browser_session,
                &session->page.document.content_security_policy,
                &session->page.external_fonts, 0, &step_loaded)) {
            fonts_external_loader_cancel(
                &session->page.external_font_loader,
                session->page.resource_scheduler,
                &session->page.external_fonts);
            session->performance.background_font_failures++;
            break;
        }
        if (!step_loaded) break;
        faces_loaded++;
        if (!fonts_external_loader_pending(&session->page.external_font_loader))
            break;
        if (navigation_now_us() - started >= 8000u) break;
        if (!tilefinch_platform_cooperate("web-fonts", 1)) break;
    }
    if (session->page.external_fonts.failed > failures_before) {
        size_t added_failures =
            session->page.external_fonts.failed - failures_before;
        if (added_failures <= SIZE_MAX
                - session->performance.background_font_failures) {
            session->performance.background_font_failures +=
                added_failures;
        } else {
            session->performance.background_font_failures = SIZE_MAX;
        }
    }
    uint64_t elapsed = navigation_record_slice(
        session, NAVIGATION_SLICE_RESOURCE, started, 1);
    session->performance.resource_us += elapsed;
    session->performance.font_resource_us += elapsed;
    if (faces_loaded != 0) {
        session->performance.background_fonts_loaded += faces_loaded;
        /* The publication relayout below shows them. */
        web_font_set_show_faces(stylesheet_owned_web_font_set(&session->page.stylesheet),
                                shown_faces);
        if (!session->page.web_font_publication_pending) {
            session->page.web_font_publication_pending = true;
            session->page.web_font_publication_started_us = navigation_now_us();
        }
    }
    /* Coalesce background web-font relayouts across consecutive faces until
       all pending faces finish or the bounded coalesce window expires so a
       page loading several @font-face files pays one replacement layout. */
    bool loader_pending =
        fonts_external_loader_pending(&session->page.external_font_loader);
    bool publish_due = session->page.web_font_publication_pending
        && (!loader_pending || held
            || navigation_now_us()
                   - session->page.web_font_publication_started_us >= 200000u);
    if (publish_due) {
        bool relaid_out = false;
#ifdef TILEFINCH_TEST_FAULTS
        if (tilefinch_test_faults()->refuse_next_background_font_relayout) {
            tilefinch_test_faults()->refuse_next_background_font_relayout = false;
            session->page.web_font_publication_pending = false;
            session->page.web_font_publication_started_us = 0;
        } else
#endif
        {
            session->page.relayout_dom_unchanged = true;
            relaid_out = navigation_relayout(session);
            session->page.relayout_dom_unchanged = false;
        }
        if (!relaid_out) {
            session->page.web_font_publication_pending = false;
            session->page.web_font_publication_started_us = 0;
            fonts_external_loader_cancel(
                &session->page.external_font_loader,
                session->page.resource_scheduler,
                &session->page.external_fonts);
            session->performance.background_font_failures++;
            /* The fast relayout path constructs a replacement before
               retiring the current display list. Preserve that valid
               committed page, classify the optional face as refused,
               and continue image/tile idle work without manufacturing a
               page-network error. */
            outcome = NAVIGATION_BACKGROUND_WORK_SOFT_REFUSAL;
        }
    }
    return outcome;
}

static NavigationBackgroundWorkOutcome navigation_image_scan_turn(NavigationSession *session)
{
    NavigationBackgroundWorkOutcome outcome = NAVIGATION_BACKGROUND_WORK_SUCCESS;
    ImageResources *images = &session->page.images;
    size_t loaded_before = images->stats.loaded;
    size_t image_count = images->count;
    navigation_bind_page_images_moved(session);
    session->performance.background_image_batches++;
    navigation_ensure_layout_reuse(session);
    ImageLayoutBoxes image_boxes;
    navigation_lend_image_boxes(session, &image_boxes);
    bool loaded = images_load_external_reusing_layout_styles(
        &session->page.document, &session->page.stylesheet, images,
        session->budget, session->page.resource_base_url,
        session->page.document_url, session->page.referrer_policy,
        session->maximum_images, session->maximum_image_bytes,
        session->maximum_image_file_bytes,
        session->maximum_decoded_image_bytes,
        session->resource_timeout_ms, session->page.resource_scheduler,
        session->browser_session, session->page.layout_reuse,
        session->fonts, session->viewport.css_width);
    navigation_return_image_boxes(session, &image_boxes);
    if (!loaded) {
        session->page.image_continuation_pending = false;
        session->performance.background_image_failures++;
        /* The loader transactionally removes only the optional suffix it
           appended during this pass.  Priority resources referenced by the
           committed layout remain owned, so pressure cannot blank or close
           an already usable page. */
        session->images = images;
        layout_reuse_cache_update_images(session->page.layout_reuse, images);
        return outcome;
    }
    session->images = images;
    layout_reuse_cache_update_images(session->page.layout_reuse, images);
    size_t added = images->stats.loaded >= loaded_before
        ? images->stats.loaded - loaded_before : 0;
    if (added <= SIZE_MAX
                 - session->performance.background_images_loaded) {
        session->performance.background_images_loaded += added;
    } else {
        session->performance.background_images_loaded = SIZE_MAX;
    }
    if (navigation_images_arrived(images, loaded_before, image_count)) {
        navigation_image_trigger_note(session, "scan");
        session->page.relayout_dom_unchanged = true;
        bool relaid = navigation_relayout(session);
        session->page.relayout_dom_unchanged = false;
        if (!relaid) {
            session->page.image_continuation_pending = false;
            session->performance.background_image_failures++;
            /* A fast replacement refusal leaves the incumbent layout valid:
               no author DOM was changed. Do not retire that usable page for
               an optional image. Destructive/full-rebuild failures already
               retire the page in navigation_relayout_failed. */
            return session->page.loaded
                ? NAVIGATION_BACKGROUND_WORK_SOFT_REFUSAL
                : NAVIGATION_BACKGROUND_WORK_HARD_FAILURE;
        }
        session->performance.background_image_relayouts++;
    }
    /* The complete authoritative traversal ran once from the currently
       committed DOM. Retrying it in small stateless attempt batches would
       change semantics because corrupt early resources are intentionally not
       retained in the successful-image table and could consume quota again. */
    session->page.image_continuation_pending = false;
    return outcome;
}

/* Recovery precedes new downloads. Otherwise rotate among runnable classes
   only, including reads of the engine's installed fonts. No task nodes or
   retained callbacks: all readiness comes from the page's existing owners.
   A denied checkpoint leaves the cursor, retries and deadlines untouched. */
NavigationResourceWork navigation_choose_resource(NavigationSession *session,
    bool local_font, bool images_only)
{
    NavigationPage *page = &session->page;
    if (!page->loaded) return RESOURCE_NONE;
    if (!images_only && page->static_layout_retry_pending) return RESOURCE_REPAIR;
    bool held = fetch_scheduler_held(page->resource_scheduler);
    NavigationResourceWork image = held ? RESOURCE_NONE : navigation_next_image(session, images_only);
    NavigationResourceWork classes[] = {
        !images_only
            && (page->web_font_publication_pending
                || (!held && fonts_external_loader_pending(&page->external_font_loader)))
            ? RESOURCE_WEB_FONT : RESOURCE_NONE,
        image,
        !images_only && local_font ? RESOURCE_LOCAL_FONT : RESOURCE_NONE
    };
    const unsigned count = sizeof(classes) / sizeof(classes[0]);
    /* Publication may itself pump a deferred image to share one relayout.
       Never dispatch publication recursively or consume a normal turn then. */
    bool publish = page->visual_image_publication_pending
        && !(images_only && image == RESOURCE_DEFERRED_IMAGE);
    unsigned cursor = page->resource_cursor;
    NavigationResourceWork work = publish ? RESOURCE_PUBLISH : RESOURCE_NONE;
    for (unsigned n = 0; work == RESOURCE_NONE && n < count; ++n) {
        work = classes[cursor];
        if (++cursor == count) cursor = 0;
    }
    if (work == RESOURCE_NONE) return work;
    if (!tilefinch_platform_cooperate_at("background-resource", 0, TILEFINCH_COOPERATE_RESOURCE))
        return RESOURCE_YIELD;
    if (!images_only) page->resource_cursor = cursor;
    return work;
}

NavigationBackgroundWorkOutcome navigation_dispatch_resource(
    NavigationSession *session, NavigationResourceWork work)
{
    NavigationPage *page = &session->page;
    switch (work) {
    case RESOURCE_REPAIR: {
        bool recovered = navigation_relayout_static_fallback(session);
        page->static_layout_retry_pending = false;
        return recovered ? NAVIGATION_BACKGROUND_WORK_SUCCESS
                         : NAVIGATION_BACKGROUND_WORK_SOFT_REFUSAL;
    }
    case RESOURCE_PUBLISH:
        return navigation_publish_visual_images(session);
    case RESOURCE_WEB_FONT:
        return navigation_web_font_turn(session);
    case RESOURCE_DEFERRED_IMAGE:
        return navigation_run_deferred_image(session)
            ? NAVIGATION_BACKGROUND_WORK_SUCCESS : NAVIGATION_BACKGROUND_WORK_HARD_FAILURE;
    case RESOURCE_VISUAL_BATCH:
        return navigation_load_visual_batch(session, NAVIGATION_BACKGROUND_WORK_SUCCESS);
    case RESOURCE_IMAGE_SCAN:
        return navigation_image_scan_turn(session);
    case RESOURCE_VIEWPORT:
        navigation_admit_viewport_images(session);
        break;
    case RESOURCE_LOCAL_FONT: /* Engine-owned. */
    case RESOURCE_NONE:
    case RESOURCE_YIELD:
        break;
    }
    return NAVIGATION_BACKGROUND_WORK_SUCCESS;
}

bool navigation_run_deferred_image_work(NavigationSession *session)
{
    if (!session || !session->page.loaded) return false;
    /* Scriptless pages have no runtime turn to age parked requests. */
    if (!session->page.runtime)
        (void) fetch_scheduler_release_parked(session->page.resource_scheduler, false);
    NavigationResourceWork work = navigation_choose_resource(session, false, true);
    return navigation_dispatch_resource(session, work)
        != NAVIGATION_BACKGROUND_WORK_HARD_FAILURE;
}

NavigationBackgroundWorkOutcome navigation_run_background_resources(
    NavigationSession *session)
{
    if (!session || !session->page.loaded) return NAVIGATION_BACKGROUND_WORK_HARD_FAILURE;
    size_t before = session->incremental_relayouts;
    NavigationBackgroundWorkOutcome memory = navigation_run_web_font_memory_work(session);
    if (memory != NAVIGATION_BACKGROUND_WORK_SUCCESS || session->incremental_relayouts != before)
        return memory;
    NavigationResourceWork work = navigation_choose_resource(session, false, false);
    NavigationBackgroundWorkOutcome outcome = navigation_dispatch_resource(session, work);
    /* A direct navigation pump accounts for what the authoritative scan
       left unresolved at the image limit. The interactive engine schedules
       that viewport look separately so it can service input in between. */
    if (work == RESOURCE_IMAGE_SCAN && outcome != NAVIGATION_BACKGROUND_WORK_HARD_FAILURE
        && navigation_viewport_images_due(session))
        navigation_admit_viewport_images(session);
    return outcome;
}

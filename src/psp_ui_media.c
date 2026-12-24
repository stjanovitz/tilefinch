/*
 * The media player's chrome: its state setters and input, the control
 * bar, track menus, subtitles and failed-open panel, and the bounded
 * overlay regions the presenter composites.
 */
#include "psp_ui_internal.h"

/* The player menu's tabs in painted (and pointer) order. */
static const struct {
    uint8_t tab;
    const char *label;
} media_menu_tabs[] = {
    {PSP_UI_MEDIA_TAB_CHAPTERS, "Chapters"}, {PSP_UI_MEDIA_TAB_AUDIO, "Audio"},
    {PSP_UI_MEDIA_TAB_SUBTITLES, "Subtitles"}, {PSP_UI_MEDIA_TAB_VIDEO, "Video"},
    {PSP_UI_MEDIA_TAB_QUEUE, "Queue"}
};
#define MEDIA_MENU_TABS (sizeof(media_menu_tabs) / sizeof(media_menu_tabs[0]))

static unsigned media_menu_tab_column(unsigned tab)
{
    unsigned column = 0;
    while (column + 1u < MEDIA_MENU_TABS
           && media_menu_tabs[column].tab != tab) column++;
    return column;
}

void psp_ui_preload_media_chrome(void)
{
    if (!psp_ui_chrome_glyph_load_allowed()) return;
    /* General chrome and percentages need the small set. Playback's title,
       timeline and hints use regular large glyphs, not an entire bold set.
       Error buttons need only the small explicit set below. */
    psp_ui_chrome_preload_scale_weights(1, 2u);
    psp_ui_chrome_preload_scale_weights(2, 1u);
    /* The supervisor can also paint a failed open or a track chooser. Warm
       their actual bold labels, not all 95 glyphs. A first chooser must not
       allocate/rasterize its headers while audible playback is running. */
    const char *buttons[] = {"X .", tilefinch_ui_text("Retry"),
                            tilefinch_ui_text("O Back"),
                            tilefinch_ui_text("O Cancel"), "< >"};
    size_t button_count = sizeof(buttons) / sizeof(buttons[0]);
    size_t tab_count = MEDIA_MENU_TABS;
    for (size_t label = 0; label < button_count + tab_count; label++) {
        const char *text = label < button_count ? buttons[label]
            : tilefinch_ui_text(media_menu_tabs[label - button_count].label);
        size_t at = 0, length = strlen(text);
        while (at < length) {
            unsigned codepoint = 0;
            size_t used = psp_ui_text_next_glyph(text + at,
                length - at, &codepoint, NULL);
            if (used == 0) break;
            (void) psp_ui_chrome_font_glyph(codepoint, 2, true, NULL);
            /* Translated tabs and the Retry word can fall back to compact
               text. Use exactly the painter's cluster decoder for optional
               shaped glyph packs. */
            if (label == 1u || label >= button_count)
                (void) psp_ui_chrome_font_glyph(codepoint, 1, true, NULL);
            at += used;
        }
    }
}

/* A player menu row that psp_ui_media_prepare_row_text put in display order
   and found to read right to left starts with RIGHT-TO-LEFT MARK. */
static const char ui_row_right_to_left_mark[] = "\xe2\x80\x8f";

/* A player menu row (a track, chapter or queue title), cut to its space now,
   with the packs attached now, from the end it reads to. */
static int draw_media_row_text(
    uint16_t *pixels, int width, int height, int stride, int x, int y,
    const char *text, size_t maximum_characters, int maximum_x,
    uint16_t color, const FontFace *font)
{
    size_t mark = sizeof(ui_row_right_to_left_mark) - 1u;
    bool right_to_left = strncmp(text, ui_row_right_to_left_mark, mark) == 0;
    /* Counting characters would cut a right-to-left row at its start. */
    return psp_ui_draw_directional_text(
        pixels, width, height, stride, x, y,
        right_to_left ? text + mark : text,
        right_to_left ? UI_PAGE_TEXT_BYTES : maximum_characters, maximum_x,
        maximum_x, right_to_left, true, color, 1, font, false);
}

/*
 * A hint reworded after its catalog shipped. The published catalogs are
 * immutable, so a language that translated the earlier wording keeps that
 * translation until a catalog carries the new key; English, and a language
 * that had neither, read the new wording.
 */
static const char *ui_text_or_legacy(const char *english, const char *legacy)
{
    const char *text = tilefinch_ui_text(english);
    if (text != english) return text;
    const char *earlier = tilefinch_ui_text(legacy);
    return earlier != legacy ? earlier : english;
}

static void media_format_time(uint64_t microseconds,
                              char *text, size_t capacity)
{
    /* A 64-bit division only for media past the first 71 minutes. */
    unsigned long total = microseconds <= UINT32_MAX
        ? (unsigned long) ((uint32_t) microseconds / UINT32_C(1000000))
        : (unsigned long) (microseconds / UINT64_C(1000000));
    unsigned long hours = total / 3600u, minutes = total / 60u % 60u;
    if (hours > 999u) hours = 999u;
    if (hours != 0)
        snprintf(text, capacity, "%lu:%02lu:%02lu", hours, minutes, total % 60u);
    else snprintf(text, capacity, "%lu:%02lu", minutes, total % 60u);
}

#define UI_MEDIA_TIMELINE_PIXELS 432u
#define UI_MEDIA_BUFFER_VISUAL_INTERVAL_MS 500u

static uint16_t media_timeline_pixel(uint64_t time_us, uint64_t duration_us)
{
    if (duration_us == 0u || time_us == 0u) return 0u;
    uint64_t bounded = time_us < duration_us ? time_us : duration_us;
    return (uint16_t) psp_ui_ratio_extent_u64(
        bounded, duration_us, UI_MEDIA_TIMELINE_PIXELS);
}

static void media_timeline_visual_set(
    PspUiMediaState *media, uint64_t time_us, bool force)
{
    if (media == NULL) return;
    uint16_t next = media_timeline_pixel(time_us, media->duration_us);
    uint16_t previous = media->timeline_visual_pixel;
    unsigned distance = next >= previous
        ? (unsigned) (next - previous) : (unsigned) (previous - next);
    /* A one-pixel dead band prevents the AA knob fringe from alternating
       between adjacent columns as timestamp rounding jitters at a boundary.
       Larger moves, endpoints and explicit lifecycle resets remain prompt. */
    if (force || distance > 1u || next == 0u
        || next == UI_MEDIA_TIMELINE_PIXELS) {
        media->timeline_visual_pixel = next;
    }
}

static void media_buffer_visual_refresh(PspUiMediaState *media)
{
    if (media == NULL) return;
    media->buffered_visual_pixel = media_timeline_pixel(
        media->buffered_until_us, media->duration_us);
}

void psp_ui_media_init(PspUiMediaState *media)
{
    if (media == NULL) return;
    memset(media, 0, sizeof(*media));
    media->controls_visible = true;
    media->controls_remaining_ms = UI_MEDIA_CONTROLS_MS;
}

void psp_ui_media_bind_presentation(
    PspUiMediaState *media, PspUiMediaPresentation *presentation)
{
    if (media == NULL) return;
    media->presentation = presentation;
    if (presentation == NULL) return;
    memset(presentation, 0, sizeof(*presentation));
    presentation->selected_audio_track = -1;
    presentation->selected_subtitle_track = -1;
}

bool psp_ui_media_fence_acquire(const PspUiMediaState *media)
{
    const PspUiMediaPresentation *p =
        media == NULL ? NULL : media->presentation;
    return p != NULL && p->fence.acquire != NULL && p->fence.acquire();
}

void psp_ui_media_fence_release(const PspUiMediaState *media, bool held)
{
    if (held) media->presentation->fence.release(true);
}

void psp_ui_media_set_title_font(PspUiMediaState *media,
                                 const FontFace *font)
{
    if (media == NULL || media->presentation == NULL) return;
    /* Glyphs retained from the previous title face must not outlive it,
       nor be matched by a new face allocated at the same address. */
    if (media->presentation->title_font != font)
        psp_ui_preferred_face_glyphs_clear();
    media->presentation->title_font = font;
}

void psp_ui_media_set_tracks(
    PspUiMediaState *media,
    const PspUiMediaTrack *audio_tracks, size_t audio_count,
    int selected_audio,
    const PspUiMediaTrack *subtitle_tracks, size_t subtitle_count,
    int selected_subtitle)
{
    if (media == NULL || media->presentation == NULL) return;
    PspUiMediaPresentation *presentation = media->presentation;
    if (audio_count > PSP_UI_MEDIA_TRACK_LIMIT)
        audio_count = PSP_UI_MEDIA_TRACK_LIMIT;
    if (subtitle_count > PSP_UI_MEDIA_TRACK_LIMIT)
        subtitle_count = PSP_UI_MEDIA_TRACK_LIMIT;
    bool held = psp_ui_media_fence_acquire(media);
    memset(presentation->audio_tracks, 0,
           sizeof(presentation->audio_tracks));
    memset(presentation->subtitle_tracks, 0,
           sizeof(presentation->subtitle_tracks));
    if (audio_tracks != NULL && audio_count != 0)
        memcpy(presentation->audio_tracks, audio_tracks,
               audio_count * sizeof(*audio_tracks));
    if (subtitle_tracks != NULL && subtitle_count != 0)
        memcpy(presentation->subtitle_tracks, subtitle_tracks,
               subtitle_count * sizeof(*subtitle_tracks));
    presentation->audio_track_count = (uint8_t) audio_count;
    presentation->subtitle_track_count = (uint8_t) subtitle_count;
    presentation->selected_audio_track = selected_audio >= 0
            && (size_t) selected_audio < audio_count
        ? (int8_t) selected_audio : -1;
    presentation->selected_subtitle_track = selected_subtitle >= 0
            && (size_t) selected_subtitle < subtitle_count
        ? (int8_t) selected_subtitle : -1;
    psp_ui_media_fence_release(media, held);
}

void psp_ui_media_set_chapters(PspUiMediaState *media,
                               const MediaChapter *chapters, size_t count)
{
    if (media == NULL || media->presentation == NULL) return;
    PspUiMediaPresentation *p = media->presentation;
    bool held = psp_ui_media_fence_acquire(media);
    p->chapter_count = 0;
    if (count > MEDIA_CHAPTER_LIMIT) count = MEDIA_CHAPTER_LIMIT;
    for (size_t at = 0; chapters != NULL && at < count; at++) {
        if (chapters[at].title[0] == '\0'
            || memchr(chapters[at].title, '\0', sizeof(chapters[at].title)) == NULL
            || chapters[at].seconds > 604800u
            || (p->chapter_count != 0 && chapters[at].seconds
                <= p->chapters[p->chapter_count - 1u].seconds)) continue;
        p->chapters[p->chapter_count++] = chapters[at];
    }
    p->track_menu_open = false;
    psp_ui_media_fence_release(media, held);
}

void psp_ui_media_set_subtitle(PspUiMediaState *media, const char *text)
{
    if (media == NULL || media->presentation == NULL) return;
    bool held = psp_ui_media_fence_acquire(media);
    copy_string(media->presentation->subtitle_text,
                sizeof(media->presentation->subtitle_text),
                text == NULL ? "" : text);
    media->presentation->subtitle_right_to_left = false;
    psp_ui_media_fence_release(media, held);
}

void psp_ui_media_set_subtitle_style(
    PspUiMediaState *media, BrowserSubtitleSize size,
    BrowserSubtitleBackground background)
{
    if (media == NULL || media->presentation == NULL) return;
    media->presentation->subtitle_size = (uint8_t) (
        size >= BROWSER_SUBTITLE_SIZE_STANDARD
            && size < BROWSER_SUBTITLE_SIZE_COUNT
            ? size : BROWSER_SUBTITLE_SIZE_STANDARD);
    media->presentation->subtitle_background = (uint8_t) (
        background >= BROWSER_SUBTITLE_BACKGROUND_BOX
            && background < BROWSER_SUBTITLE_BACKGROUND_COUNT
            ? background : BROWSER_SUBTITLE_BACKGROUND_BOX);
}

void psp_ui_media_set(PspUiMediaState *media, bool visible, bool playing,
                      bool ended, uint64_t current_time_us,
                      uint64_t duration_us, const char *title)
{
    if (media == NULL) return;
    bool became_visible = visible && !media->visible;
    bool duration_changed = duration_us != media->duration_us;
    if (media->resolving && media->presentation != NULL)
        media->presentation->lower_quality_retry = false;
    media->visible = visible;
    media->resolving = false;
    media->seek_in_progress = false;
    media->failed = false;
    media->audio_only_recovery_available = false;
    media->lower_quality_recovery_available = false;
    media->status[0] = '\0';
    media->playing = playing;
    media->ended = ended;
    media->buffering = false;
    media->live = false;
    media->controls_enabled = visible;
    media->play_pause_enabled = visible;
    media->seek_enabled = visible && duration_us != 0;
    media->resolving_progress_per_mille = 0;
    media->current_time_us = current_time_us;
    media->duration_us = duration_us;
    if (duration_changed) {
        media->buffered_visual_pixel = 0u;
        media->buffered_visual_elapsed_ms = 0u;
    }
    if (!media->seek_preview_active)
        media_timeline_visual_set(
            media, current_time_us, became_visible || duration_changed);
    copy_string(media->title, sizeof(media->title),
                title == NULL || title[0] == '\0'
                    ? tilefinch_ui_text("VIDEO") : title);
    if (became_visible || !playing || ended) {
        media->controls_visible = true;
        media->controls_remaining_ms = UI_MEDIA_CONTROLS_MS;
    }
}

/* The status an open shows: the generic word becomes the 240p retry while
   one is in progress. */
static const char *media_resolving_status(const PspUiMediaState *media,
                                          const char *status)
{
    if (media->presentation != NULL && media->presentation->lower_quality_retry
        && strcmp(status, "Loading...") == 0)
        return "Retrying at 240p";
    return status;
}

/* The loading panel's words for audio-only media, which has no video to
   open or restart. Applied when drawn, so a status set before the player
   knew it was audio-only still reads right. */
static const char *media_status_text(const PspUiMediaState *media,
                                     const char *status)
{
    if (!media->audio_only || media->seek_in_progress) return status;
    if (strcmp(status, "Loading...") == 0
        || strcmp(status, "STARTING VIDEO") == 0) return "Opening audio";
    if (strcmp(status, "RESTARTING VIDEO") == 0) return "RESTARTING AUDIO";
    return status;
}

void psp_ui_media_note_lower_quality_retry(PspUiMediaState *media)
{
    if (media == NULL || media->presentation == NULL) return;
    media->presentation->lower_quality_retry = true;
    if (media->resolving)
        copy_string(media->status, sizeof(media->status),
                    media_resolving_status(media, media->status));
}

static void media_set_resolving(PspUiMediaState *media, const char *title,
                                bool keep_menu)
{
    if (media == NULL) return;
    if (media->presentation != NULL) {
        if (!keep_menu) media->presentation->track_menu_open = false;
        /* A fresh open starts the slow-load clock; the open's own later
           phases and a 240p retry inside it keep counting. */
        if (!media->resolving) {
            media->presentation->resolving_elapsed_ms = 0;
            media->presentation->parked_action = PSP_UI_MEDIA_ACTION_NONE;
        }
    }
    media->visible = true;
    media->controls_visible = true;
    media->resolving = true;
    media->seek_in_progress = false;
    media->failed = false;
    media->audio_only_recovery_available = false;
    media->lower_quality_recovery_available = false;
    media->playing = false;
    media->ended = false;
    media->buffering = false;
    media->live = false;
    media->seek_preview_active = false;
    media->controls_enabled = false;
    media->play_pause_enabled = false;
    media->seek_enabled = false;
    media->analog_seek_direction = 0;
    media->buffered_until_us = 0;
    media->timeline_visual_pixel = 0u;
    media->buffered_visual_pixel = 0u;
    media->buffered_visual_elapsed_ms = 0u;
    media->current_time_us = 0;
    media->duration_us = 0;
    media->controls_remaining_ms = UI_MEDIA_CONTROLS_MS;
    copy_string(media->title, sizeof(media->title),
                title == NULL || title[0] == '\0'
                    ? tilefinch_ui_text("VIDEO") : title);
    copy_string(media->status, sizeof(media->status),
                media_resolving_status(media, "Loading..."));
    media->resolving_progress_per_mille = 0;
}

void psp_ui_media_set_resolving(PspUiMediaState *media, const char *title)
{
    media_set_resolving(media, title, false);
}

void psp_ui_media_continue_resolving(PspUiMediaState *media,
                                     const char *title)
{
    media_set_resolving(media, title, true);
}

void psp_ui_media_set_audio(PspUiMediaState *media, bool audio_only,
                            const char *detail, const char *source,
                            bool unencrypted, bool reconnecting)
{
    if (media == NULL) return;
    media->audio_only = audio_only;
    media->reconnecting = audio_only && reconnecting;
    if (audio_only) {
        /* Nothing to uncover: a listening view keeps its controls. */
        media->controls_visible = true;
        media->controls_remaining_ms = UI_MEDIA_CONTROLS_MS;
    }
    PspUiMediaPresentation *p = media->presentation;
    if (p == NULL) return;
    /* Called every frame: store (under the fence) only what changed. */
    char shown_detail[sizeof(p->audio_detail)];
    char shown_source[sizeof(p->audio_source)];
    copy_string(shown_detail, sizeof(shown_detail),
                audio_only && detail != NULL ? detail : "");
    copy_string(shown_source, sizeof(shown_source),
                audio_only && source != NULL ? source : "");
    bool plain = audio_only && unencrypted;
    if (strcmp(p->audio_detail, shown_detail) == 0
        && strcmp(p->audio_source, shown_source) == 0
        && p->audio_unencrypted == plain) return;
    bool held = psp_ui_media_fence_acquire(media);
    memcpy(p->audio_detail, shown_detail, strlen(shown_detail) + 1u);
    memcpy(p->audio_source, shown_source, strlen(shown_source) + 1u);
    p->audio_unencrypted = plain;
    psp_ui_media_fence_release(media, held);
}

void psp_ui_media_set_resolving_progress(
    PspUiMediaState *media, const char *status,
    unsigned progress_per_mille)
{
    if (media == NULL || !media->resolving) return;
    copy_string(media->status, sizeof(media->status),
                status == NULL || status[0] == '\0'
                    ? "STARTING VIDEO" : media_resolving_status(media, status));
    media->resolving_progress_per_mille =
        progress_per_mille > 1000u ? 1000u : progress_per_mille;
}

/*
 * The failed player surface carries two lines. The headline names the failed
 * stage the way it always has; the muted second line names the underlying
 * cause, which shipping builds otherwise lose entirely because their printf
 * telemetry compiles to nothing. Both share the existing bounded `status`
 * field, separated by a newline, so the media state keeps its size ratchet.
 */
void psp_ui_media_set_error_reason(PspUiMediaState *media,
                                   const char *message, const char *reason)
{
    psp_ui_media_set_error(media, message);
    if (media == NULL || reason == NULL || reason[0] == '\0'
        || strchr(media->status, '\n') != NULL) return;
    size_t used = strlen(media->status);
    if (used + 2u >= sizeof(media->status)) return;
    media->status[used] = '\n';
    copy_string(media->status + used + 1u,
                sizeof(media->status) - used - 1u, reason);
}

/*
 * A backend failure string is the only cause a shipping build can still show,
 * and the interesting part -- the firmware status code -- is at its end. One
 * headline row fits about 32 glyphs, so fold the message onto the panel's
 * second row at a word boundary rather than clipping the code away. Replacing
 * a space keeps the bounded field's length unchanged.
 */
#define UI_MEDIA_ERROR_ROW_CHARACTERS 32u

static void media_error_wrap(char *status, size_t capacity)
{
    if (strchr(status, '\n') != NULL) return;
    size_t length = strlen(status);
    if (length <= UI_MEDIA_ERROR_ROW_CHARACTERS
        || capacity <= UI_MEDIA_ERROR_ROW_CHARACTERS) return;
    size_t limit = length < UI_MEDIA_ERROR_ROW_CHARACTERS + 2u
        ? length : UI_MEDIA_ERROR_ROW_CHARACTERS + 2u;
    for (size_t at = limit; at > 8u; at--) {
        if (status[at - 1u] != ' ') continue;
        status[at - 1u] = '\n';
        return;
    }
}

void psp_ui_media_set_error(PspUiMediaState *media, const char *message)
{
    if (media == NULL) return;
    if (media->presentation != NULL) {
        media->presentation->track_menu_open = false;
        media->presentation->lower_quality_retry = false;
    }
    media->visible = true;
    media->controls_visible = true;
    media->resolving = false;
    media->seek_in_progress = false;
    media->failed = true;
    media->retry_unavailable = false;
    media->insecure_audio_offer = false;
    media->insecure_audio_blocked = false;
    media->audio_only_recovery_available = false;
    media->lower_quality_recovery_available = false;
    media->playing = false;
    media->ended = false;
    media->buffering = false;
    media->live = false;
    media->seek_preview_active = false;
    media->controls_enabled = true;
    media->play_pause_enabled = false;
    media->seek_enabled = false;
    media->analog_seek_direction = 0;
    media->seek_preview_time_us = 0;
    media->buffered_until_us = 0;
    media->timeline_visual_pixel = 0u;
    media->buffered_visual_pixel = 0u;
    media->buffered_visual_elapsed_ms = 0u;
    media->controls_remaining_ms = UI_MEDIA_CONTROLS_MS;
    media->resolving_progress_per_mille = 0;
    copy_string(media->status, sizeof(media->status),
                message == NULL || message[0] == '\0'
                    ? "VIDEO UNAVAILABLE" : message);
    media_error_wrap(media->status, sizeof(media->status));
}

void psp_ui_media_set_buffering(PspUiMediaState *media, bool buffering,
                                uint64_t buffered_until_us)
{
    if (media == NULL) return;
    bool moved_backward = buffered_until_us < media->buffered_until_us;
    media->buffering = buffering;
    media->buffered_until_us = buffered_until_us;
    if (moved_backward
        || (media->buffered_visual_pixel == 0u
            && buffered_until_us != 0u)) {
        media_buffer_visual_refresh(media);
        media->buffered_visual_elapsed_ms = 0u;
    }
    /* A network pause is not a user request to reopen the chrome. Forcing
       controls visible made the opaque title and scrubber bars flash in and
       out around short refills on the physical panel. The compositor can draw
       the bounded centre pill by itself while preserving an already-visible
       controls state. */
}

void psp_ui_media_apply_projection(
    PspUiMediaState *media, const PspMediaUiProjection *projection)
{
    if (media == NULL || projection == NULL) return;
    bool continuing_seek = media->seek_in_progress
        && (projection->mode == PSP_MEDIA_UI_OPENING
            || projection->mode == PSP_MEDIA_UI_PRIMING
            || projection->mode == PSP_MEDIA_UI_SEEKING
            || projection->mode == PSP_MEDIA_UI_RECOVERING);
    bool local_analog_preview = media->analog_seek_direction != 0
        && media->seek_preview_active && projection->seek_enabled;
    media->visible = projection->visible;
    media->playing = projection->playing;
    media->failed = projection->mode == PSP_MEDIA_UI_FAILED;
    media->retry_unavailable = media->failed
        && !projection->retry_available;
    media->resolving = projection->mode == PSP_MEDIA_UI_OPENING
        || projection->mode == PSP_MEDIA_UI_PRIMING
        || projection->mode == PSP_MEDIA_UI_SEEKING
        || projection->mode == PSP_MEDIA_UI_RECOVERING
        || projection->mode == PSP_MEDIA_UI_STOPPING;
    media->seek_in_progress =
        projection->mode == PSP_MEDIA_UI_SEEKING || continuing_seek;
    media->buffering = projection->mode == PSP_MEDIA_UI_BUFFERING;
    if (media->seek_in_progress) {
        copy_string(media->status, sizeof(media->status),
                    projection->mode == PSP_MEDIA_UI_SEEKING
                        ? "Seeking..." : "Buffering after seek");
    }
    /* The controller owns decoder-preview transactions, but the nub's target
       is deliberately UI-local until release coalesces it into one request.
       Preserve that target across unrelated controller projections (notably
       source-starved/stable edges); otherwise the timeline alternates between
       the current and preview positions while the nub remains held. A state
       which disables seeking still clears it immediately. */
    media->seek_preview_active = projection->preview_active
        || local_analog_preview;
    media->ended = projection->ended;
    media->controls_enabled = projection->controls_enabled;
    media->play_pause_enabled = projection->play_pause_enabled;
    media->seek_enabled = projection->seek_enabled;
}

void psp_ui_media_set_seek_preview(PspUiMediaState *media,
                                   uint64_t target_time_us)
{
    if (media == NULL || !media->visible || media->duration_us == 0) return;
    media->seek_preview_active = true;
    media->seek_preview_time_us = target_time_us < media->duration_us
        ? target_time_us : media->duration_us;
    media_timeline_visual_set(media, media->seek_preview_time_us, false);
    psp_ui_media_show_controls(media);
}

void psp_ui_media_commit_seek(PspUiMediaState *media,
                              uint64_t target_time_us)
{
    if (media == NULL || !media->visible) return;
    uint64_t target = media->duration_us != 0u
            && target_time_us > media->duration_us
        ? media->duration_us : target_time_us;
    media->seek_preview_active = false;
    media->seek_preview_time_us = target;
    media->analog_seek_direction = 0;
    media->current_time_us = target;
    media->seek_in_progress = true;
    media->resolving = true;
    media_timeline_visual_set(media, target, true);
    copy_string(media->status, sizeof(media->status), "Seeking...");
    psp_ui_media_show_controls(media);
}

void psp_ui_media_set_continuation(PspUiMediaState *media,
                                   uint64_t position_us,
                                   uint64_t duration_us, bool playing)
{
    if (media == NULL || !media->visible || duration_us == 0u) return;
    media->duration_us = duration_us;
    media->current_time_us =
        position_us < duration_us ? position_us : duration_us;
    media->playing = playing;
    /* The control bar (not just its ground) is what a resolving player draws
       while a seek is in progress, so the timeline and any highlight stay on
       screen through the replacement open. */
    media->seek_in_progress = true;
    media->controls_enabled = true;
    media->play_pause_enabled = true;
    media->seek_enabled = true;
    if (!media->seek_preview_active)
        media_timeline_visual_set(media, media->current_time_us, true);
}

void psp_ui_media_cancel_seek_preview(PspUiMediaState *media)
{
    if (media == NULL) return;
    media->seek_preview_active = false;
    media->seek_preview_time_us = 0;
    media->analog_seek_direction = 0;
    media_timeline_visual_set(media, media->current_time_us, true);
}

void psp_ui_media_show_controls(PspUiMediaState *media)
{
    if (media == NULL || !media->visible) return;
    media->controls_visible = true;
    media->controls_remaining_ms = UI_MEDIA_CONTROLS_MS;
}

void psp_ui_media_tick(PspUiMediaState *media, unsigned elapsed_ms)
{
    if (media == NULL) return;
    unsigned visual_elapsed = media->buffered_visual_elapsed_ms;
    visual_elapsed = elapsed_ms > UINT16_MAX - visual_elapsed
        ? UINT16_MAX : visual_elapsed + elapsed_ms;
    if (visual_elapsed >= UI_MEDIA_BUFFER_VISUAL_INTERVAL_MS) {
        media_buffer_visual_refresh(media);
        visual_elapsed %= UI_MEDIA_BUFFER_VISUAL_INTERVAL_MS;
    }
    media->buffered_visual_elapsed_ms = (uint16_t) visual_elapsed;
    if (!media->visible || !media->controls_visible || media->audio_only
        || !media->playing || media->ended || media->resolving
        || media->seek_preview_active
        || (media->presentation != NULL
            && media->presentation->track_menu_open)) return;
    if (elapsed_ms >= media->controls_remaining_ms) {
        media->controls_remaining_ms = 0;
        media->controls_visible = false;
    } else {
        media->controls_remaining_ms -= elapsed_ms;
    }
}

static uint64_t media_seek_clamped(const PspUiMediaState *media,
                                   uint64_t current_time_us,
                                   int64_t delta_us)
{
    uint64_t target;
    if (delta_us < 0) {
        uint64_t magnitude = (uint64_t) (-(delta_us + 1)) + 1u;
        target = magnitude >= current_time_us
            ? 0 : current_time_us - magnitude;
    } else {
        uint64_t delta = (uint64_t) delta_us;
        target = delta > UINT64_MAX - current_time_us
            ? UINT64_MAX : current_time_us + delta;
    }
    if (media->duration_us != 0 && target > media->duration_us) {
        target = media->duration_us;
    }
    return target;
}

static uint64_t media_seek_position_time(
    unsigned position, unsigned extent, uint64_t duration_us)
{
    if (extent == 0 || duration_us == 0) return 0;
    if (position >= extent) return duration_us;
    uint64_t whole = duration_us / extent;
    uint64_t remainder = duration_us % extent;
    return whole * position + remainder * position / extent;
}

static TILEFINCH_OUT_OF_LINE int media_current_chapter(const PspUiMediaState *media)
{
    const PspUiMediaPresentation *p = media->presentation;
    uint64_t time = media->seek_preview_active
        ? media->seek_preview_time_us : media->current_time_us;
    int chapter = -1;
    for (unsigned at = 0; p != NULL && at < p->chapter_count; at++) {
        if ((uint64_t) p->chapters[at].seconds * 1000000u > time) break;
        chapter = (int) at;
    }
    return chapter;
}

/* A playlist takes L, R and Triangle; suggestions leave them alone. */
static bool media_playlist_active(const PspUiMediaState *media)
{
    const PspUiMediaPresentation *p = media->presentation;
    return p != NULL && p->queue_active && !p->queue_suggested;
}

static bool media_queue_ended(const PspUiMediaState *media)
{
    const PspUiMediaPresentation *p = media->presentation;
    return p && p->queue_active && media->ended && !p->queue_next
        && !p->queue_loading && !p->queue_failed;
}

static bool media_queue_upcoming(const PspUiMediaState *media)
{
    const PspUiMediaPresentation *p = media->presentation;
    return p && p->queue_active && p->track_menu_tab == PSP_UI_MEDIA_TAB_QUEUE
        && !p->queue_failed && !media_queue_ended(media);
}

/* One row geometry for full/partial painting and pointer activation.
   Hit cells include the one-pixel gap below the 17-pixel focus ground. */
enum {
    UI_MEDIA_QUEUE_ROWS = 5,
    UI_MEDIA_QUEUE_ROW_TEXT_TOP = 90,
    UI_MEDIA_QUEUE_ROW_STRIDE = 18,
    UI_MEDIA_QUEUE_ROW_INK_OFFSET = 3,
    UI_MEDIA_QUEUE_ROW_INK_HEIGHT = 17,
    UI_MEDIA_QUEUE_ROW_HIT_TOP = UI_MEDIA_QUEUE_ROW_TEXT_TOP - UI_MEDIA_QUEUE_ROW_INK_OFFSET,
    UI_MEDIA_QUEUE_ROW_HIT_END = UI_MEDIA_QUEUE_ROW_HIT_TOP
        + UI_MEDIA_QUEUE_ROWS * UI_MEDIA_QUEUE_ROW_STRIDE
};

static TILEFINCH_OUT_OF_LINE unsigned media_menu_count(const PspUiMediaState *media, unsigned tab)
{
    const PspUiMediaPresentation *p = media->presentation;
    return tab == PSP_UI_MEDIA_TAB_AUDIO ? p->audio_track_count
        : tab == PSP_UI_MEDIA_TAB_SUBTITLES
            ? media->resolving && p->subtitle_track_count == 0 ? 0u
                : (unsigned) p->subtitle_track_count + 1u
        : tab == PSP_UI_MEDIA_TAB_QUEUE ? media_queue_ended(media) ? 2u + (p->queue_position != 0)
            : p->queue_active && (p->queue_failed || p->queue_count > 1u)
                ? (unsigned) (p->queue_count > 6u ? 6u : p->queue_count) + PSP_UI_MEDIA_QUEUE_CONTROL_ROWS : 0u
        : tab == PSP_UI_MEDIA_TAB_VIDEO ? p->video_choice_count
        : media->seek_enabled && !media->live && media->duration_us != 0
            ? p->chapter_count : 0u;
}

static bool media_menu_tab_shown(const PspUiMediaState *media, unsigned tab)
{
    return media_menu_count(media, tab) != 0
        || (tab == PSP_UI_MEDIA_TAB_QUEUE && media->presentation->queue_active);
}

/* Whether Triangle has a menu to open. Captions "Off" alone is not one. */
static bool media_menu_available(const PspUiMediaState *media)
{
    const PspUiMediaPresentation *p = media->presentation;
    return p != NULL && (p->audio_track_count != 0 || p->subtitle_track_count != 0
        || p->video_choice_count != 0 || p->queue_active
        || media_menu_count(media, PSP_UI_MEDIA_TAB_CHAPTERS) != 0);
}

/* The Video tab's row for a choice, and back: rows end at the last choice. */
static int media_video_row(const PspUiMediaPresentation *p, int choice)
{
    return choice - (PSP_UI_MEDIA_VIDEO_CHOICES - (int) p->video_choice_count);
}

static unsigned media_video_choice(const PspUiMediaPresentation *p, unsigned row)
{
    return row + PSP_UI_MEDIA_VIDEO_CHOICES - p->video_choice_count;
}

static TILEFINCH_OUT_OF_LINE void media_menu_select_tab(PspUiMediaState *media, unsigned tab)
{
    PspUiMediaPresentation *p = media->presentation;
    int selected = tab == PSP_UI_MEDIA_TAB_AUDIO ? p->selected_audio_track
        : tab == PSP_UI_MEDIA_TAB_SUBTITLES ? p->selected_subtitle_track + 1
        : tab == PSP_UI_MEDIA_TAB_QUEUE ? media_queue_ended(media) || p->queue_failed ? 0
            : (int) PSP_UI_MEDIA_QUEUE_CONTROL_ROWS + 1
        : tab == PSP_UI_MEDIA_TAB_VIDEO ? media_video_row(p, p->selected_video)
        : media_current_chapter(media);
    unsigned count = media_menu_count(media, tab);
    p->track_menu_tab = (uint8_t) tab;
    p->track_menu_selection = (uint8_t) (selected < 0 || (unsigned) selected >= count
        ? 0 : selected);
}

static unsigned media_menu_first(const PspUiMediaPresentation *p)
{
    return p->track_menu_selection > PSP_UI_MEDIA_TRACK_LIMIT
        ? p->track_menu_selection - PSP_UI_MEDIA_TRACK_LIMIT : 0u;
}

static bool media_caption_toggle_available(const PspUiMediaState *media);

/* Square: off remembers the track that was showing; on picks it again, or
   the first track (the resolver ranks the preferred language first). */
static void media_caption_toggle(PspUiMediaState *media,
                                 PspUiMediaIntent *intent)
{
    PspUiMediaPresentation *presentation = media->presentation;
    intent->action = PSP_UI_MEDIA_ACTION_SELECT_SUBTITLE_TRACK;
    int selected = presentation->selected_subtitle_track;
    if (selected >= 0 && selected < presentation->subtitle_track_count) {
        copy_string(presentation->last_subtitle_label,
                    sizeof(presentation->last_subtitle_label),
                    presentation->subtitle_tracks[selected].label);
        intent->track_index = UINT8_MAX;
        return;
    }
    intent->track_index = 0;
    for (uint8_t at = 0; at < presentation->subtitle_track_count; at++) {
        if (presentation->last_subtitle_label[0] != '\0'
            && strcmp(presentation->subtitle_tracks[at].label,
                      presentation->last_subtitle_label) == 0) {
            intent->track_index = at;
            break;
        }
    }
}

PspUiMediaIntent psp_ui_media_update(PspUiMediaState *media,
                                     const PspUiInput *input)
{
    PspUiMediaIntent intent = {0};
    if (media == NULL || input == NULL || !media->visible) return intent;
    PspUiMediaPresentation *presentation = media->presentation;
    if (presentation != NULL && media->resolving && !media->seek_in_progress) {
        unsigned before = presentation->resolving_elapsed_ms;
        unsigned spent = input->elapsed_ms == 0 ? 16u : input->elapsed_ms;
        unsigned now = spent > UINT16_MAX - before ? UINT16_MAX : before + spent;
        presentation->resolving_elapsed_ms = (uint16_t) now;
        /* One repaint when the slow-load note appears; none before or after. */
        intent.visual_changed = before < UI_MEDIA_SLOW_LOAD_MS
            && now >= UI_MEDIA_SLOW_LOAD_MS;
    }
    PspUiInput rotated;
    if (presentation != NULL && presentation->clockwise) {
        rotated = *input;
        uint32_t arrows = PSP_UI_BUTTON_UP | PSP_UI_BUTTON_DOWN
            | PSP_UI_BUTTON_LEFT | PSP_UI_BUTTON_RIGHT;
        rotated.pressed &= ~arrows;
        if (input->pressed & PSP_UI_BUTTON_UP) rotated.pressed |= PSP_UI_BUTTON_LEFT;
        if (input->pressed & PSP_UI_BUTTON_DOWN) rotated.pressed |= PSP_UI_BUTTON_RIGHT;
        if (input->pressed & PSP_UI_BUTTON_LEFT) rotated.pressed |= PSP_UI_BUTTON_DOWN;
        if (input->pressed & PSP_UI_BUTTON_RIGHT) rotated.pressed |= PSP_UI_BUTTON_UP;
        rotated.analog_x = input->analog_y;
        rotated.analog_y = (uint8_t) (255u - input->analog_x);
        input = &rotated;
    }
    uint32_t pressed = input->pressed;
    if (presentation != NULL && presentation->track_menu_open) {
        unsigned count = media_menu_count(media, presentation->track_menu_tab);
        unsigned first = count != 0 && media_queue_upcoming(media)
            ? PSP_UI_MEDIA_QUEUE_CONTROL_ROWS + 1u : 0u;
        if (presentation->track_menu_selection >= count)
            presentation->track_menu_selection = 0;
        bool moved = presentation->track_menu_selection < first;
        if (moved) presentation->track_menu_selection = (uint8_t) first;
        if (pressed & PSP_UI_BUTTON_CANCEL) {
            presentation->track_menu_open = false;
            if (media_queue_ended(media)) intent.action = PSP_UI_MEDIA_ACTION_CLOSE;
            /* Circle dismisses the modal back to unobscured playback. Keeping
               controls alive here rebuilt two full-width chrome bands on the
               same frame and caused a visible one-frame hitch on hardware. */
            media->controls_visible = media->audio_only;
            media->controls_remaining_ms = 0u;
        } else if ((pressed & (PSP_UI_BUTTON_PAGE_UP
                               | PSP_UI_BUTTON_PAGE_DOWN))) {
            unsigned column = media_menu_tab_column(presentation->track_menu_tab);
            for (unsigned step = 0; step < MEDIA_MENU_TABS; step++) {
                column = (column + ((pressed & PSP_UI_BUTTON_PAGE_DOWN)
                    ? 1u : MEDIA_MENU_TABS - 1u)) % MEDIA_MENU_TABS;
                if (media_menu_tab_shown(media, media_menu_tabs[column].tab)) break;
            }
            media_menu_select_tab(media, media_menu_tabs[column].tab);
        } else if (presentation->queue_active && presentation->track_menu_tab == PSP_UI_MEDIA_TAB_QUEUE
                   && (pressed & PSP_UI_BUTTON_RELOAD)) {
            presentation->automatic_next = !presentation->automatic_next;
            intent.action = PSP_UI_MEDIA_ACTION_AUTOMATIC_NEXT;
            /* A busy-player mailbox retains the newest intent. Publish an
               absolute value so two presses coalesce without losing parity. */
            intent.track_index = presentation->automatic_next;
        } else if (count != 0 && (pressed & PSP_UI_BUTTON_UP)) {
            presentation->track_menu_selection =
                presentation->track_menu_selection <= first
                ? (uint8_t) (count - 1u)
                : (uint8_t) (presentation->track_menu_selection - 1u);
        } else if (count != 0 && (pressed & PSP_UI_BUTTON_DOWN)) {
            presentation->track_menu_selection = (uint8_t)
                (presentation->track_menu_selection + 1u < count
                    ? presentation->track_menu_selection + 1u : first);
        } else if (count != 0 && (pressed & PSP_UI_BUTTON_CONFIRM)) {
            if (presentation->track_menu_tab == PSP_UI_MEDIA_TAB_AUDIO) {
                intent.action = PSP_UI_MEDIA_ACTION_SELECT_AUDIO_TRACK;
                intent.track_index = presentation->track_menu_selection;
            } else if (presentation->track_menu_tab == PSP_UI_MEDIA_TAB_SUBTITLES) {
                intent.action = PSP_UI_MEDIA_ACTION_SELECT_SUBTITLE_TRACK;
                intent.track_index = presentation->track_menu_selection == 0
                    ? UINT8_MAX
                    : (uint8_t) (presentation->track_menu_selection - 1u);
                if (intent.track_index != UINT8_MAX)
                    copy_string(presentation->last_subtitle_label,
                        sizeof(presentation->last_subtitle_label),
                        presentation->subtitle_tracks[intent.track_index].label);
            } else if (presentation->track_menu_tab == PSP_UI_MEDIA_TAB_VIDEO) {
                intent.action = PSP_UI_MEDIA_ACTION_SELECT_VIDEO;
                intent.track_index = (uint8_t) media_video_choice(
                    presentation, presentation->track_menu_selection);
            } else if (presentation->track_menu_tab == PSP_UI_MEDIA_TAB_QUEUE) {
                unsigned at = presentation->track_menu_selection;
                if (media_queue_ended(media)) {
                    intent.action = at == 0 ? PSP_UI_MEDIA_ACTION_QUEUE_SELECT
                        : at == 1 && presentation->queue_position
                            ? PSP_UI_MEDIA_ACTION_PREVIOUS : PSP_UI_MEDIA_ACTION_CLOSE;
                    intent.track_index = 0;
                } else if (at == 0) intent.action = presentation->queue_retry
                    ? PSP_UI_MEDIA_ACTION_QUEUE_RETRY : PSP_UI_MEDIA_ACTION_CLOSE;
                else if (at >= PSP_UI_MEDIA_QUEUE_CONTROL_ROWS) {
                    intent.action = PSP_UI_MEDIA_ACTION_QUEUE_SELECT;
                    intent.track_index = (uint8_t) (at - PSP_UI_MEDIA_QUEUE_CONTROL_ROWS);
                }
            } else {
                intent.action = PSP_UI_MEDIA_ACTION_SEEK;
                intent.seek_time_us = media_seek_clamped(media,
                    (uint64_t) presentation->chapters[presentation->track_menu_selection].seconds
                        * 1000000u, 0);
                psp_ui_media_set_seek_preview(media, intent.seek_time_us);
            }
            presentation->track_menu_open = intent.action == PSP_UI_MEDIA_ACTION_AUTOMATIC_NEXT
                || intent.action == PSP_UI_MEDIA_ACTION_QUEUE_RETRY
                || intent.action == PSP_UI_MEDIA_ACTION_NONE;
        }
        intent.visual_changed = pressed != 0 || moved;
        return intent;
    }
    if (pressed == 0 && !media->failed && media->seek_enabled
        && media->duration_us != 0) {
        int analog = (int) input->analog_x - 128;
        int magnitude = analog < 0 ? -analog : analog;
        if (magnitude > UI_ANALOG_DEAD_ZONE) {
            int direction = analog < 0 ? -1 : 1;
            unsigned elapsed_ms =
                input->elapsed_ms == 0 ? 16u : input->elapsed_ms;
            if (elapsed_ms > UI_ANALOG_MAX_ELAPSED_MS)
                elapsed_ms = UI_ANALOG_MAX_ELAPSED_MS;
            unsigned active =
                (unsigned) (magnitude - UI_ANALOG_DEAD_ZONE);
            unsigned velocity = 1u + active * 29u / 103u;
            int64_t delta_us =
                (int64_t) velocity * elapsed_ms * 1000;
            uint64_t base = media->seek_preview_active
                ? media->seek_preview_time_us : media->current_time_us;
            intent.seek_time_us = media_seek_clamped(
                media, base, direction < 0 ? -delta_us : delta_us);
            psp_ui_media_set_seek_preview(media, intent.seek_time_us);
            media->analog_seek_direction = (int8_t) direction;
            intent.visual_changed = true;
            return intent;
        }
        if (media->analog_seek_direction != 0) {
            media->analog_seek_direction = 0;
            if (media->seek_preview_active) {
                intent.action = PSP_UI_MEDIA_ACTION_PREVIEW_SEEK;
                intent.seek_time_us = media->seek_preview_time_us;
                intent.visual_changed = true;
            }
            return intent;
        }
    }
    if (pressed == 0) {
        media->analog_seek_direction = 0;
        return intent;
    }
    media->analog_seek_direction = 0;
    psp_ui_media_show_controls(media);
    intent.visual_changed = true;
    if (!media->failed && presentation != NULL
        && presentation->rotation_available
        && !media->resolving && (pressed & PSP_UI_BUTTON_MENU)) {
        intent.action = PSP_UI_MEDIA_ACTION_ROTATE;
    } else if (presentation != NULL
        && ((!media->failed && (!media->resolving || media->seek_in_progress)) || media_playlist_active(media))
        && (pressed & PSP_UI_BUTTON_TOOLBAR) && media_menu_available(media)) {
        presentation->track_menu_open = true;
        media_menu_select_tab(media, media_playlist_active(media) ? 3u : media_menu_count(media, 2u) != 0
            ? 2u : presentation->audio_track_count != 0 ? 0u
            : presentation->subtitle_track_count != 0 ? 1u
            : presentation->video_choice_count != 0 ? PSP_UI_MEDIA_TAB_VIDEO : 3u);
    } else if (media_playlist_active(media) && !media->seek_preview_active
        && (pressed & (PSP_UI_BUTTON_PAGE_UP | PSP_UI_BUTTON_PAGE_DOWN))) {
        if ((pressed & PSP_UI_BUTTON_PAGE_UP) && presentation->queue_position)
            intent.action = PSP_UI_MEDIA_ACTION_PREVIOUS;
        else if ((pressed & PSP_UI_BUTTON_PAGE_DOWN) && presentation->queue_next)
            intent.action = PSP_UI_MEDIA_ACTION_NEXT;
    } else if ((pressed & PSP_UI_BUTTON_RELOAD)
               && media_caption_toggle_available(media)) {
        media_caption_toggle(media, &intent);
    } else if (pressed & PSP_UI_BUTTON_CANCEL) {
        if (media->seek_preview_active) {
            psp_ui_media_cancel_seek_preview(media);
            intent.action = PSP_UI_MEDIA_ACTION_CANCEL_SEEK_PREVIEW;
        } else {
            intent.action = PSP_UI_MEDIA_ACTION_CLOSE;
        }
    } else if (media->failed) {
        if (!media->retry_unavailable
            && (pressed & PSP_UI_BUTTON_TOOLBAR) != 0
            && media->audio_only_recovery_available)
            intent.action = PSP_UI_MEDIA_ACTION_AUDIO_ONLY;
        else if (!media->retry_unavailable
                 && (pressed & PSP_UI_BUTTON_RELOAD) != 0
                 && media->lower_quality_recovery_available) {
            intent.action = PSP_UI_MEDIA_ACTION_LOWER_QUALITY;
            psp_ui_media_note_lower_quality_retry(media);
        }
        else if ((pressed & PSP_UI_BUTTON_CONFIRM) != 0
            && !media->retry_unavailable)
            intent.action = PSP_UI_MEDIA_ACTION_RETRY;
        return intent;
    } else if (pressed & PSP_UI_BUTTON_CONFIRM) {
        if (media->seek_preview_active) {
            /* A preview decoder transaction may still be restoring the
               original source position. Direction input remains responsive
               and is coalesced by the session. Commit is also a one-entry
               request: the session applies it at the first safe boundary
               instead of dropping Cross until the picture returns. */
            intent.action = PSP_UI_MEDIA_ACTION_SEEK;
            intent.seek_time_us = media->seek_preview_time_us;
            /* The session atomically replaces this tentative target with a
               committed one. Clearing it here exposed the old playback clock
               during the pre-dispatch repaint, making the scrubber snap back
               for one or more frames before decoder preparation began. */
        } else if (media->play_pause_enabled) {
            intent.action = PSP_UI_MEDIA_ACTION_PLAY_PAUSE;
        }
    } else if (media->seek_enabled
               && (pressed
                   & (PSP_UI_BUTTON_LEFT | PSP_UI_BUTTON_PAGE_UP)) != 0) {
        uint64_t base = media->seek_preview_active
            ? media->seek_preview_time_us : media->current_time_us;
        intent.action = PSP_UI_MEDIA_ACTION_PREVIEW_SEEK;
        intent.seek_time_us = media_seek_clamped(
            media, base, pressed & PSP_UI_BUTTON_PAGE_UP
                ? -UINT64_C(60000000) : -UINT64_C(10000000));
        psp_ui_media_set_seek_preview(media, intent.seek_time_us);
    } else if (media->seek_enabled
               && (pressed
                   & (PSP_UI_BUTTON_RIGHT | PSP_UI_BUTTON_PAGE_DOWN)) != 0) {
        uint64_t base = media->seek_preview_active
            ? media->seek_preview_time_us : media->current_time_us;
        intent.action = PSP_UI_MEDIA_ACTION_PREVIEW_SEEK;
        intent.seek_time_us = media_seek_clamped(
            media, base, pressed & PSP_UI_BUTTON_PAGE_DOWN
                ? INT64_C(60000000) : INT64_C(10000000));
        psp_ui_media_set_seek_preview(media, intent.seek_time_us);
    } else if (media->controls_enabled) {
        media->controls_visible = !media->controls_visible;
    }
    return intent;
}

PspUiMediaIntent psp_ui_media_update_detached(
    PspUiMediaState *media, PspUiMediaPresentation *own,
    const PspUiInput *input, bool *detached)
{
    PspUiMediaPresentation *shared =
        media == NULL ? NULL : media->presentation;
    bool already = shared != NULL && shared == own;
    if (detached != NULL) *detached = already;
    if (shared == NULL || own == NULL || already)
        return psp_ui_media_update(media, input);
    memcpy(own, shared, sizeof(*own));
    media->presentation = own;
    PspUiMediaIntent intent = psp_ui_media_update(media, input);
    /* The slow-load clock alone is not worth keeping a private copy: the
       owner's own frames advance it. */
    own->resolving_elapsed_ms = shared->resolving_elapsed_ms;
    if (memcmp(own, shared, sizeof(*own)) == 0)
        media->presentation = shared;
    else if (detached != NULL)
        *detached = true;
    return intent;
}

bool psp_ui_media_press_queue_push(PspUiMediaPressQueue *queue,
                                   uint32_t pressed)
{
    if (queue == NULL || queue->count >= PSP_UI_MEDIA_PRESS_LIMIT)
        return false;
    queue->pressed[queue->count++] = pressed;
    return true;
}

bool psp_ui_media_timeline_action(PspUiMediaAction action)
{
    return action == PSP_UI_MEDIA_ACTION_PREVIEW_SEEK
        || action == PSP_UI_MEDIA_ACTION_SEEK
        || action == PSP_UI_MEDIA_ACTION_CANCEL_SEEK_PREVIEW
        || action == PSP_UI_MEDIA_ACTION_PLAY_PAUSE;
}

void psp_ui_media_press_queue_settle(PspUiMediaPressQueue *queue,
                                     PspUiMediaState *owner,
                                     PspUiMediaMailbox *mailbox)
{
    if (queue == NULL || mailbox == NULL) return;
    PspUiInput input = {.analog_x = 128, .analog_y = 128, .elapsed_ms = 16};
    for (uint8_t at = 0; at < queue->count && at < PSP_UI_MEDIA_PRESS_LIMIT;
         at++) {
        input.pressed = input.held = queue->pressed[at];
        PspUiMediaIntent intent = psp_ui_media_update(owner, &input);
        if (intent.action == PSP_UI_MEDIA_ACTION_NONE) continue;
        if (psp_ui_media_timeline_action(intent.action)) {
            mailbox->timeline = intent;
        } else {
            mailbox->command = intent;
            if (owner != NULL && owner->presentation != NULL)
                owner->presentation->parked_action = (uint8_t) intent.action;
        }
    }
    queue->count = 0;
}

const char *psp_ui_media_parked_note(PspUiMediaAction action)
{
    switch (action) {
        case PSP_UI_MEDIA_ACTION_NEXT:
            return "Next video after this opens";
        case PSP_UI_MEDIA_ACTION_PREVIOUS:
            return "Previous video after this opens";
        case PSP_UI_MEDIA_ACTION_QUEUE_SELECT:
        case PSP_UI_MEDIA_ACTION_QUEUE_RETRY:
            return "Chosen video plays after this opens";
        case PSP_UI_MEDIA_ACTION_SELECT_AUDIO_TRACK:
        case PSP_UI_MEDIA_ACTION_SELECT_SUBTITLE_TRACK:
        case PSP_UI_MEDIA_ACTION_SELECT_VIDEO:
            return "Track changes after this opens";
        case PSP_UI_MEDIA_ACTION_ROTATE:
            return "Rotates after this opens";
        case PSP_UI_MEDIA_ACTION_CLOSE:
            return "Closes after this opens";
        case PSP_UI_MEDIA_ACTION_NONE:
        case PSP_UI_MEDIA_ACTION_PLAY_PAUSE:
        case PSP_UI_MEDIA_ACTION_PREVIEW_SEEK:
        case PSP_UI_MEDIA_ACTION_CANCEL_SEEK_PREVIEW:
        case PSP_UI_MEDIA_ACTION_SEEK:
            return NULL;
        default:
            return "Applies after this opens";
    }
}

void psp_ui_media_clear_parked(PspUiMediaState *media)
{
    if (media != NULL && media->presentation != NULL)
        media->presentation->parked_action = PSP_UI_MEDIA_ACTION_NONE;
}

bool psp_ui_media_supervisor_press(
    PspUiMediaState *copy, PspUiMediaPresentation *own,
    PspUiMediaPressQueue *queue, uint32_t pressed,
    PspUiMediaIntent *intent)
{
    if (intent != NULL) *intent = (PspUiMediaIntent) {0};
    if (copy == NULL || queue == NULL
        || queue->count >= PSP_UI_MEDIA_PRESS_LIMIT) return false;
    /* One frame of the press with the stick centred, as the owner will
       apply it (psp_ui_media_press_queue_settle). */
    PspUiInput input = {
        .pressed = pressed, .held = pressed,
        .analog_x = 128, .analog_y = 128, .elapsed_ms = 16
    };
    bool detached = false;
    PspUiMediaIntent shown =
        psp_ui_media_update_detached(copy, own, &input, &detached);
    /* A command the open holds back says so on the copy at once (its own
       presentation: the borrowed one is the owner's). */
    if (psp_ui_media_parked_note(shown.action) != NULL && own != NULL
        && copy->presentation != NULL) {
        if (copy->presentation != own) {
            memcpy(own, copy->presentation, sizeof(*own));
            copy->presentation = own;
        }
        own->parked_action = (uint8_t) shown.action;
        shown.visual_changed = true;
    }
    (void) psp_ui_media_press_queue_push(queue, pressed);
    if (intent != NULL) *intent = shown;
    return true;
}

bool psp_ui_media_intent_has_predispatch_visual(
    const PspUiMediaIntent *intent)
{
    if (intent == NULL || !intent->visual_changed) return false;
    /* Play/Pause has not changed presentation state yet: the session reducer
       does that when it consumes the intent. An ACTION_NONE update is the
       analog seek preview moving while the nub remains held; it performs no
       slow backend work and belongs in the ordinary end-of-frame present.
       Publishing either here would rotate scanout once now and once again at
       frame end. The old/new pair flashes on resume, while repeating it at
       nub cadence makes the whole control surface flicker. Actual actions
       keep the early present because seek, retry, and close can block while
       the already-mutated preview or controls should remain responsive. */
    return intent->action != PSP_UI_MEDIA_ACTION_NONE
        && intent->action != PSP_UI_MEDIA_ACTION_PLAY_PAUSE
        && intent->action != PSP_UI_MEDIA_ACTION_ROTATE;
}

/*
 * The failed panel and its two chips have one definition so compositing and
 * hit testing cannot drift apart. A quarantined decoder replaces the Retry
 * chip with the restart note and drops Back onto the row below it.
 *
 * The Retry chip shows the X button and the catalog's shared "Retry" word.
 * It is 132 px, as in English, unless the translated word needs more: then
 * the chip grows and the panel widens with it, up to the screen's margins.
 */
enum {
    UI_MEDIA_FAILED_PANEL_WIDTH = 324,
    UI_MEDIA_FAILED_CHIP_WIDTH = 132,
    UI_MEDIA_FAILED_CHIP_PADDING = 14,
    UI_MEDIA_FAILED_MARGIN = 18,
    UI_MEDIA_FAILED_CHIP_GAP = 24
};

/* The unencrypted-audio question's Retry is its "yes". */
static void media_retry_label(const PspUiMediaState *media, char *out,
                              size_t capacity)
{
    const char *pieces[] = {"X", " ", tilefinch_ui_text(
        media->insecure_audio_offer ? "Play anyway" : "Retry")};
    psp_ui_join_reading_order(out, capacity, pieces, 3u);
}

static int media_failed_retry_width(const PspUiMediaState *media)
{
    char label[TILEFINCH_UI_TRANSLATION_VALUE_BYTES + 4];
    media_retry_label(media, label, sizeof(label));
    int chip = psp_ui_chrome_text_width_bytes(label, strlen(label), 2, true)
        + 2 * UI_MEDIA_FAILED_CHIP_PADDING;
    return chip > UI_MEDIA_FAILED_CHIP_WIDTH
        ? chip : UI_MEDIA_FAILED_CHIP_WIDTH;
}

static UiRect media_failed_panel_rect(const PspUiMediaState *media,
                                      int width, int height)
{
    int panel = 2 * UI_MEDIA_FAILED_MARGIN + media_failed_retry_width(media)
        + UI_MEDIA_FAILED_CHIP_GAP + UI_MEDIA_FAILED_CHIP_WIDTH;
    if (panel < UI_MEDIA_FAILED_PANEL_WIDTH)
        panel = UI_MEDIA_FAILED_PANEL_WIDTH;
    if (panel > width - 32) panel = width - 32;
    return (UiRect) {width / 2 - panel / 2, height / 2 - 63, panel, 126};
}

static UiRect media_failed_retry_rect(const PspUiMediaState *media,
                                      UiRect message)
{
    int chip = media_failed_retry_width(media);
    int room = message.width - 2 * UI_MEDIA_FAILED_MARGIN
        - UI_MEDIA_FAILED_CHIP_GAP - UI_MEDIA_FAILED_CHIP_WIDTH;
    if (chip > room) chip = room;
    return (UiRect) {message.x + UI_MEDIA_FAILED_MARGIN, message.y + 72,
                     chip, 36};
}

static UiRect media_failed_back_rect(UiRect message, bool retry_unavailable)
{
    return retry_unavailable
        ? (UiRect) {message.x + message.width - 150,
                    message.y + 84, 132, 32}
        : (UiRect) {message.x + message.width - 150,
                    message.y + 72, 132, 36};
}

static bool ui_rect_contains(UiRect rect, int x, int y)
{
    return x >= rect.x && x < rect.x + rect.width
        && y >= rect.y && y < rect.y + rect.height;
}

static UiRect media_track_menu_rect(const PspUiMediaState *media, int width, int height);

/* Equal columns needlessly clip long translated category names in portrait.
   Reserve their compact measured widths, then share the remaining space. The
   painter and pointer use these same bounded edges. */
static bool media_menu_tab_edges(UiRect box, int edges[MEDIA_MENU_TABS + 1u],
                                 unsigned count)
{
    int widths[MEDIA_MENU_TABS], total = 0;
    for (unsigned at = 0; at < count; at++) {
        const char *label = tilefinch_ui_text(media_menu_tabs[at].label);
        widths[at] = psp_ui_chrome_text_width_bytes(label, strlen(label), 1, true) + 8;
        total += widths[at];
    }
    edges[0] = box.x;
    int used = 0;
    for (unsigned at = 0; at < count; at++) {
        used += widths[at];
        edges[at + 1u] = total > box.width
            ? box.x + (int) (at + 1u) * box.width / (int) count
            : box.x + used + (box.width - total) * (int) (at + 1u) / (int) count;
    }
    return count > 3u && total > box.width;
}

/* Chapters, Audio and Subtitles always keep their columns; Video and Queue
   take theirs only when a video has them. */
static unsigned media_menu_columns(const PspUiMediaPresentation *p)
{
    return p->queue_active ? 5u : p->video_choice_count != 0 ? 4u : 3u;
}

static bool media_rotation_hint(const PspUiMediaState *media)
{
    return media->presentation != NULL && media->presentation->rotation_available
        && (media->presentation->rotation_hint_always
            || media->presentation->rotation_suggested || media->presentation->clockwise);
}

/* Square turns captions on or off in one press while a video plays: the
   track menu is closed, nothing failed, and the video has captions. */
static bool media_caption_toggle_available(const PspUiMediaState *media)
{
    return media->presentation != NULL && !media->failed
        && !media->resolving && !media->seek_preview_active
        && !media->presentation->track_menu_open
        && media->presentation->subtitle_track_count != 0;
}

static int media_control_offset(const PspUiMediaState *media)
{
    return media_rotation_hint(media) ? 0 : 16;
}

PspUiMediaIntent psp_ui_media_activate_at(PspUiMediaState *media,
                                          int x, int y,
                                          int width, int height)
{
    PspUiMediaIntent intent = {0};
    if (media == NULL || !media->visible || width <= 0 || height <= 0
        || x < 0 || y < 0 || x >= width || y >= height) return intent;
    if (media->presentation != NULL && media->presentation->clockwise) {
        int logical_y = width - 1 - x;
        x = y;
        y = logical_y;
        int swap = width;
        width = height;
        height = swap;
    }
    bool controls_were_hidden = !media->controls_visible;
    psp_ui_media_show_controls(media);
    intent.visual_changed = true;
    if (controls_were_hidden) return intent;
    if (media->presentation != NULL && media->presentation->track_menu_open) {
        UiRect box = media_track_menu_rect(media, width, height);
        PspUiMediaPresentation *p = media->presentation;
        if (!ui_rect_contains(box, x, y)) return intent;
        if (y < box.y + 35) {
            int edges[MEDIA_MENU_TABS + 1u];
            unsigned columns = media_menu_columns(p);
            if (media_menu_tab_edges(box, edges, columns)) {
                if (x < box.x + 22 || x >= box.x + box.width - 22) {
                    PspUiInput input = {.pressed = x < box.x + 22
                        ? PSP_UI_BUTTON_PAGE_UP : PSP_UI_BUTTON_PAGE_DOWN};
                    return psp_ui_media_update(media, &input);
                }
                return intent;
            }
            unsigned column = 0;
            while (column + 1u < columns && x >= edges[column + 1u]) column++;
            unsigned tab = media_menu_tabs[column].tab;
            if (media_menu_tab_shown(media, tab)) media_menu_select_tab(media, tab);
        } else if (media_queue_upcoming(media)) {
            if (y >= box.y + box.height - 20) {
                PspUiInput input = {.pressed = PSP_UI_BUTTON_RELOAD};
                return psp_ui_media_update(media, &input);
            }
            if (y >= box.y + UI_MEDIA_QUEUE_ROW_HIT_TOP
                && y < box.y + UI_MEDIA_QUEUE_ROW_HIT_END) {
                unsigned at = PSP_UI_MEDIA_QUEUE_CONTROL_ROWS + 1u
                    + (unsigned) (y - box.y - UI_MEDIA_QUEUE_ROW_HIT_TOP)
                        / UI_MEDIA_QUEUE_ROW_STRIDE;
                if (at < media_menu_count(media, PSP_UI_MEDIA_TAB_QUEUE)) {
                    p->track_menu_selection = (uint8_t) at;
                    PspUiInput input = {.pressed = PSP_UI_BUTTON_CONFIRM};
                    return psp_ui_media_update(media, &input);
                }
            }
        } else if (y >= box.y + 41 && y < box.y + 153) {
            unsigned at = media_menu_first(p) + (unsigned) (y - box.y - 41) / 16u;
            if (at < media_menu_count(media, p->track_menu_tab)) {
                p->track_menu_selection = (uint8_t) at;
                PspUiInput input = {.pressed = PSP_UI_BUTTON_CONFIRM};
                return psp_ui_media_update(media, &input);
            }
        }
        return intent;
    }
    if (media->failed) {
        UiRect message = media_failed_panel_rect(media, width, height);
        UiRect retry = media_failed_retry_rect(media, message);
        UiRect back = media_failed_back_rect(
            message, media->retry_unavailable);
        if (!media->retry_unavailable
            && ui_rect_contains(retry, x, y)) {
            intent.action = PSP_UI_MEDIA_ACTION_RETRY;
        } else if (ui_rect_contains(back, x, y)) {
            intent.action = PSP_UI_MEDIA_ACTION_CLOSE;
        }
        return intent;
    }
    /* The black startup surface is intentionally non-interactive. A pointer
       click must not toggle a backend which is only partially constructed;
       Circle is what stops an opening video. */
    if (media->resolving) return intent;
    int progress_y = height - 69 + media_control_offset(media);
    if (y >= progress_y - 8 && y <= progress_y + 10
        && media->duration_us != 0) {
        int left = 24, right = width - 24;
        if (x < left) x = left;
        if (x > right) x = right;
        intent.action = PSP_UI_MEDIA_ACTION_PREVIEW_SEEK;
        intent.seek_time_us = media_seek_position_time(
            (unsigned) (x - left), (unsigned) (right - left),
            media->duration_us);
        psp_ui_media_set_seek_preview(media, intent.seek_time_us);
        return intent;
    }
    intent.action = PSP_UI_MEDIA_ACTION_PLAY_PAUSE;
    return intent;
}

/*
 * Four subpixel samples per axis, at the centres of the sixteen sub-cells a
 * pixel splits into. The engine's own rasterizer answers the same coverage
 * question for a page's rounded box with four samples
 * (rounded_rect_coverage_quarters, src/render/render_raster.c); the
 * chrome blends in eighths, so sixteen samples are what that ladder can
 * actually spend.
 */
static const int ui_subpixel_offsets[4] = {1, 3, 5, 7};

/* Exact coverage produced by the sampler below for the two fixed player
   radii and the fixed play glyph. Keeping the sampled result in rodata
   removes thousands of multiplies from every controls-visible frame while
   retaining the generic sampler for variable geometry. */
static const uint8_t ui_round_12_coverage[144] = {
     0,  0,  0,  0,  0,  0,  0,  2,  7, 12, 15, 16,
     0,  0,  0,  0,  0,  2, 10, 16, 16, 16, 16, 16,
     0,  0,  0,  0,  6, 15, 16, 16, 16, 16, 16, 16,
     0,  0,  0,  6, 16, 16, 16, 16, 16, 16, 16, 16,
     0,  0,  6, 16, 16, 16, 16, 16, 16, 16, 16, 16,
     0,  2, 15, 16, 16, 16, 16, 16, 16, 16, 16, 16,
     0, 10, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16,
     2, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16,
     7, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16,
    12, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16,
    15, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16,
    16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16,
};

static const uint8_t ui_round_11_coverage[121] = {
     0,  0,  0,  0,  0,  0,  1,  7, 11, 15, 16,
     0,  0,  0,  0,  1,  8, 15, 16, 16, 16, 16,
     0,  0,  0,  3, 13, 16, 16, 16, 16, 16, 16,
     0,  0,  3, 15, 16, 16, 16, 16, 16, 16, 16,
     0,  1, 13, 16, 16, 16, 16, 16, 16, 16, 16,
     0,  8, 16, 16, 16, 16, 16, 16, 16, 16, 16,
     1, 15, 16, 16, 16, 16, 16, 16, 16, 16, 16,
     7, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16,
    11, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16,
    15, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16,
    16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16,
};

static const uint8_t ui_play_15_coverage[225] = {
    12,  4,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,
    16, 16, 12,  4,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,
    16, 16, 16, 16, 12,  4,  0,  0,  0,  0,  0,  0,  0,  0,  0,
    16, 16, 16, 16, 16, 16, 12,  4,  0,  0,  0,  0,  0,  0,  0,
    16, 16, 16, 16, 16, 16, 16, 16, 12,  4,  0,  0,  0,  0,  0,
    16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 12,  4,  0,  0,  0,
    16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 12,  4,  0,
    16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16,  8,
    16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 12,  4,  0,
    16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 12,  4,  0,  0,  0,
    16, 16, 16, 16, 16, 16, 16, 16, 12,  4,  0,  0,  0,  0,  0,
    16, 16, 16, 16, 16, 16, 12,  4,  0,  0,  0,  0,  0,  0,  0,
    16, 16, 16, 16, 12,  4,  0,  0,  0,  0,  0,  0,  0,  0,  0,
    16, 16, 12,  4,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,
    12,  4,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,
};

/*
 * psp_ui_fill_round_rect decides each corner pixel with one inside/outside test, so
 * a 12px arc lands as five visible stair steps -- fine for a chip whose
 * radius is 4, wrong for the largest rounded silhouette the chrome draws.
 * This is the same decomposition with sampled corners, and it is deliberately
 * a separate primitive: every other panel keeps the cheap path.
 *
 * The three straight bands below do not overlap, unlike psp_ui_fill_round_rect's
 * two, whose intersection is blended twice and leaves a translucent surface
 * denser in the middle than along its own edges.
 */
static __attribute__((noinline)) void fill_round_rect_aa_resolved(
    uint16_t *pixels, int width, int height, int stride,
    UiRect rect, int radius, uint16_t color, unsigned opacity,
    uint16_t matte, bool edge_over_destination)
{
    unsigned parts = opacity >= 4u ? UI_BLEND_PARTS : opacity * 2u;
    if (parts == 0u) return;
    if (radius < 1 || rect.width < radius * 2 || rect.height < radius * 2) {
        uint16_t surface = parts >= UI_BLEND_PARTS
            ? color : blend565(color, matte, parts);
        psp_ui_fill_round_rect(pixels, width, height, stride, rect, radius,
                        surface, 4);
        return;
    }
    /*
     * Player chrome sits over a different decoded picture every frame. The
     * authored surface therefore resolves against one fixed matte and is
     * written opaquely. Most sampled fringes use that matte too. The light
     * play/pause rim is the exception: its outer fringe resolves against the
     * destination so a dark matte cannot leave an aliased halo around it.
     */
    uint16_t surface = parts >= UI_BLEND_PARTS
        ? color : blend565(color, matte, parts);
    int inner_top = rect.y + radius;
    int inner_height = rect.height - radius * 2;
    psp_ui_fill_rect(pixels, width, height, stride,
              (UiRect) {rect.x + radius, rect.y,
                        rect.width - radius * 2, rect.height},
              surface, 4);
    psp_ui_fill_rect(pixels, width, height, stride,
              (UiRect) {rect.x, inner_top, radius, inner_height},
              surface, 4);
    psp_ui_fill_rect(pixels, width, height, stride,
              (UiRect) {rect.x + rect.width - radius, inner_top,
                        radius, inner_height},
              surface, 4);
    const uint8_t *fixed_coverage = radius == 12
        ? ui_round_12_coverage
        : (radius == 11 ? ui_round_11_coverage : NULL);
    int radius_squared = radius * 8 * (radius * 8);
    for (unsigned corner = 0; corner < 4u; corner++) {
        bool right = (corner & 1u) != 0u;
        bool bottom = (corner & 2u) != 0u;
        int corner_x = right ? rect.x + rect.width - radius : rect.x;
        int corner_y = bottom ? rect.y + rect.height - radius : rect.y;
        int center_x = (right ? corner_x : corner_x + radius) * 8;
        int center_y = (bottom ? corner_y : corner_y + radius) * 8;
        for (int y = corner_y; y < corner_y + radius; y++) {
            if (y < 0 || y >= height) continue;
            int reach[4];
            if (fixed_coverage == NULL) {
                for (unsigned sy = 0; sy < 4u; sy++) {
                    int dy = y * 8 + ui_subpixel_offsets[sy] - center_y;
                    reach[sy] = radius_squared - dy * dy;
                }
            }
            uint16_t *row = pixels + (size_t) y * (size_t) stride;
            for (int x = corner_x; x < corner_x + radius; x++) {
                if (x < 0 || x >= width) continue;
                unsigned covered;
                if (fixed_coverage != NULL) {
                    int local_x = x - corner_x;
                    int local_y = y - corner_y;
                    if (right) local_x = radius - 1 - local_x;
                    if (bottom) local_y = radius - 1 - local_y;
                    covered = fixed_coverage[
                        (size_t) local_y * (size_t) radius
                        + (size_t) local_x];
                } else {
                    covered = 0;
                    for (unsigned sx = 0; sx < 4u; sx++) {
                        int dx = x * 8 + ui_subpixel_offsets[sx] - center_x;
                        int squared = dx * dx;
                        for (unsigned sy = 0; sy < 4u; sy++)
                            if (squared <= reach[sy]) covered++;
                    }
                }
                unsigned blend =
                    (covered * UI_BLEND_PARTS + 8u) / 16u;
                if (blend == 0u) continue;
                row[x] = blend >= UI_BLEND_PARTS
                    ? surface
                    : blend565(surface,
                               edge_over_destination ? row[x] : matte,
                               blend);
            }
        }
    }
}

/*
 * The pointer, drawn rather than typeset: a right-pointing isoceles triangle
 * whose flat edge is the left of a `size`-square box and whose apex is the
 * middle of the right. Because the flat edge sits on a pixel boundary it
 * needs no coverage, and the two slopes are symmetric about the box's
 * horizontal axis, so a row's reach is one subtraction.
 */
static __attribute__((noinline)) void fill_play_triangle_aa(
    uint16_t *pixels, int width, int height, int stride,
    int left, int top, int size, uint16_t color)
{
    const uint8_t *fixed_coverage = size == 15
        ? ui_play_15_coverage : NULL;
    int apex = (left + size) * 8;
    int axis = top * 8 + size * 4;
    for (int y = top; y < top + size; y++) {
        if (y < 0 || y >= height) continue;
        int reach[4];
        if (fixed_coverage == NULL) {
            for (unsigned sy = 0; sy < 4u; sy++) {
                int dy = y * 8 + ui_subpixel_offsets[sy] - axis;
                if (dy < 0) dy = -dy;
                reach[sy] = apex - dy * 2;
            }
        }
        uint16_t *row = pixels + (size_t) y * (size_t) stride;
        for (int x = left; x < left + size; x++) {
            if (x < 0 || x >= width) continue;
            unsigned covered;
            if (fixed_coverage != NULL) {
                covered = fixed_coverage[
                    (size_t) (y - top) * (size_t) size
                    + (size_t) (x - left)];
            } else {
                covered = 0;
                for (unsigned sx = 0; sx < 4u; sx++) {
                    int sample = x * 8 + ui_subpixel_offsets[sx];
                    for (unsigned sy = 0; sy < 4u; sy++)
                        if (sample <= reach[sy]) covered++;
                }
            }
            if (covered == 0u) continue;
            unsigned parts = (covered + 1u) / 2u;
            row[x] = parts >= UI_BLEND_PARTS
                ? color : blend565(color, row[x], parts);
        }
    }
}

/*
 * The watch page's own overlay, which this control is held to, is authored in
 * src/youtube_lite_document.c: `.play-icon` reserves a 52x40 box over the
 * thumbnail
 * and paints a 50x38 rounded rectangle inset by one pixel, radius 12,
 * #25282b at fill-opacity .76; `.play-glyph` centres a #e4e6e8 pointer in the
 * same box, which the engine renders about 14px square. Those numbers are
 * this control's, scaled to nothing and tinted by nothing. The fullscreen
 * player adds a one-pixel light rim inside that silhouette: the thumbnail
 * always has image context around it, while the player badge must remain
 * legible over a nearly-black decoded frame. The rim and fill use the same
 * sampled rounded primitive. Its outer fringe resolves against the decoded
 * picture rather than black, while its inner fringe resolves against the
 * light rim, so neither side exposes a dark rectangular halo.
 *
 * What it replaces: a mid-grey surface under a lighter halo, both with
 * stepped corners, and a pointer taken from the chrome face at U+25BA. That
 * codepoint is absent from the shipped Latin face on the device and on the
 * host, so the fallback ran every frame and drew a 21-row scanline staircase
 * a third taller than it was wide.
 */
#define UI_MEDIA_BADGE_WIDTH 50
#define UI_MEDIA_BADGE_HEIGHT 38
#define UI_MEDIA_BADGE_RADIUS 12
#define UI_MEDIA_BADGE_OUTLINE 1
#define UI_MEDIA_GLYPH_SIZE 15

/* The stream's title. psp_ui_media_shown_title put a right-to-left one in
   display order, cut to the title bar with its dots on the left: room for
   the painter's own dots keeps it from cutting the title's start a second
   time, and a narrower space cuts it further from the left. */
static void draw_media_title_text(
    const PspUiMediaState *media, uint16_t *pixels, int width, int height,
    int stride, int x, int y, int maximum_x, uint16_t color, int scale)
{
    const PspUiMediaPresentation *presentation = media->presentation;
    bool prepared = presentation != NULL
        && presentation->shown_title[0] != '\0'
        && strcmp(media->title, presentation->shown_title) == 0;
    psp_ui_draw_directional_text(
        pixels, width, height, stride, x, y, media->title,
        PSP_UI_MEDIA_TITLE_CAPACITY, maximum_x,
        maximum_x + (prepared ? 3 * psp_ui_ellipsis_advance(scale, false, NULL)
                              : 0),
        prepared && presentation->shown_title_right_to_left, true, color,
        scale, presentation == NULL ? NULL : presentation->title_font, false);
}

static void draw_media_play_pause(uint16_t *pixels, int width, int height,
                                  int stride, int center_x, int center_y,
                                  bool playing)
{
    uint16_t badge = rgb565(37, 40, 43);
    uint16_t color = rgb565(228, 230, 232);
    UiRect badge_bounds = {
        center_x - UI_MEDIA_BADGE_WIDTH / 2,
        center_y - UI_MEDIA_BADGE_HEIGHT / 2,
        UI_MEDIA_BADGE_WIDTH, UI_MEDIA_BADGE_HEIGHT
    };
    /* Resolve the rim's outer fringe against the actual picture. A dark
       matte leaves a visible aliased seam outside the light outline. */
    fill_round_rect_aa_resolved(
        pixels, width, height, stride, badge_bounds,
        UI_MEDIA_BADGE_RADIUS, color, 4, rgb565(0, 0, 0), true);
    UiRect badge_fill = {
        badge_bounds.x + UI_MEDIA_BADGE_OUTLINE,
        badge_bounds.y + UI_MEDIA_BADGE_OUTLINE,
        badge_bounds.width - UI_MEDIA_BADGE_OUTLINE * 2,
        badge_bounds.height - UI_MEDIA_BADGE_OUTLINE * 2
    };
    fill_round_rect_aa_resolved(
        pixels, width, height, stride, badge_fill,
        UI_MEDIA_BADGE_RADIUS - UI_MEDIA_BADGE_OUTLINE,
        badge, 4, color, false);
    int top = center_y - UI_MEDIA_GLYPH_SIZE / 2;
    if (playing) {
        /* Two bars in the pointer's own 15px envelope, softened at the ends
           by the same sampler, so neither state looks heavier than the
           other when CROSS swaps them. */
        fill_round_rect_aa_resolved(
            pixels, width, height, stride,
            (UiRect) {center_x - 7, top, 4, UI_MEDIA_GLYPH_SIZE},
            1, color, 4, badge, false);
        fill_round_rect_aa_resolved(
            pixels, width, height, stride,
            (UiRect) {center_x + 4, top, 4, UI_MEDIA_GLYPH_SIZE},
            1, color, 4, badge, false);
        return;
    }
    /* A triangle centred on its bounding box reads as sitting left of
       centre, because its mass is not. One pixel of rightward bias is what
       that costs at this size. */
    fill_play_triangle_aa(
        pixels, width, height, stride,
        center_x - UI_MEDIA_GLYPH_SIZE / 2 + 1, top,
        UI_MEDIA_GLYPH_SIZE, color);
}

static void draw_media_buffering(uint16_t *pixels, int width, int height,
                                 int stride, int center_x, int center_y)
{
    UiRect pill = {center_x - 63, center_y - 19, 126, 38};
    /* Keep the message ground and its sampled fringe independent of the
       moving picture. The old blend changed the badge at video cadence,
       which reads as chrome shimmer during a short refill. */
    fill_round_rect_aa_resolved(
        pixels, width, height, stride, pill, 12,
        rgb565(37, 40, 43), 4, rgb565(0, 0, 0), false);
    const char *label = "Buffering...";
    int label_width = psp_ui_chrome_text_width_bytes(
        label, strlen(label), 2, false);
    psp_ui_draw_text_with_font(
        pixels, width, height, stride,
        center_x - label_width / 2, center_y - 8,
        label, strlen(label), pill.x + pill.width - 10,
        rgb565(228, 230, 232), 2, NULL, false);
}

/* The overlay's geometry, named once so the composite below and the band
   report above it cannot describe different rectangles. */
#define UI_MEDIA_TITLE_BAR_HEIGHT PSP_UI_MEDIA_TITLE_BAR_HEIGHT
#define UI_MEDIA_CONTROL_BAR_HEIGHT 78
#define UI_MEDIA_PREVIEW_TOP 48
#define UI_MEDIA_PREVIEW_HEIGHT 72
#define UI_MEDIA_PREVIEW_PANEL_MARGIN 3
#define UI_MEDIA_PREVIEW_PANEL_EXTRA 31
#define UI_MEDIA_BUFFERING_REGION_HALF_WIDTH 80

typedef struct {
    int left;
    int top;
    int right;
    int bottom;
    bool needs_backdrop;
} UiMediaRawRegion;

#define UI_MEDIA_RAW_REGION_LIMIT 6u

static int media_control_bar_height(const PspUiMediaState *media)
{
    return UI_MEDIA_CONTROL_BAR_HEIGHT + (media->presentation != NULL
        && media->presentation->chapter_count != 0 && media->duration_us != 0
        && !media->live ? 12 : 0) - media_control_offset(media);
}

unsigned psp_ui_media_track_menu_height(const PspUiMediaState *media)
{
    return media != NULL && media->presentation != NULL
        && media->presentation->queue_active
        && media->presentation->track_menu_tab == PSP_UI_MEDIA_TAB_QUEUE
            ? PSP_UI_MEDIA_TRACK_MENU_MAX_HEIGHT : PSP_UI_MEDIA_TRACK_MENU_HEIGHT;
}

static UiRect media_track_menu_rect(const PspUiMediaState *media, int width, int height)
{
    (void) height;
    int menu_width = (int) PSP_UI_MEDIA_TRACK_MENU_WIDTH;
    if (menu_width > width - 16) menu_width = width - 16;
    return (UiRect) {
        (width - menu_width) / 2,
        48 - ((int) psp_ui_media_track_menu_height(media)
            - (int) PSP_UI_MEDIA_TRACK_MENU_HEIGHT) / 2,
        menu_width,
        (int) psp_ui_media_track_menu_height(media)
    };
}

static UiRect media_subtitle_rect(
    const PspUiMediaState *media, int width, int height)
{
    int bottom = media != NULL && media->controls_visible
        ? height - media_control_bar_height(media) - 8 : height - 18;
    bool small = media != NULL && media->presentation != NULL
        && media->presentation->subtitle_size
               == BROWSER_SUBTITLE_SIZE_SMALL;
    /* Keep the opaque ground stable while adjacent cues alternate between
       one and two rows. Resizing this rectangle at a cue boundary reads as
       black flicker against moving video on the physical panel. One-row text
       is centered in the same bounded two-row box. */
    int subtitle_height = small ? 36 : 50;
    int subtitle_width = width < 428 ? width - 24 : 404;
    return (UiRect) {(width - subtitle_width) / 2,
                     bottom - subtitle_height, subtitle_width, subtitle_height};
}

static int media_badge_center_y(
    const PspUiMediaState *media, int height)
{
    if (media != NULL && media->controls_visible
        && media->presentation != NULL
        && media->presentation->subtitle_text[0] != '\0') {
        /* The two-row caption ground grows upward from the control bar. Lift
           the transient play/buffering badge into the free picture above it
           rather than allowing the opaque caption ground to cover the lower
           edge of the badge. */
        return height / 2 - 26;
    }
    return height / 2;
}

static void ui_media_add_raw_region(
    UiMediaRawRegion *raw, size_t *count, int left, int top,
    int right, int bottom, int width, int height, bool needs_backdrop)
{
    if (raw == NULL || count == NULL || *count >= UI_MEDIA_RAW_REGION_LIMIT)
        return;
    if (left < 0) left = 0;
    if (top < 0) top = 0;
    if (right > width) right = width;
    if (bottom > height) bottom = height;
    if (right <= left || bottom <= top) return;
    raw[*count] = (UiMediaRawRegion) {
        left, top, right, bottom, needs_backdrop
    };
    (*count)++;
}

static void ui_media_sort_unique_edges(int *edges, size_t *count)
{
    if (edges == NULL || count == NULL) return;
    for (size_t at = 1; at < *count; at++) {
        int value = edges[at];
        size_t before = at;
        while (before != 0u && edges[before - 1u] > value) {
            edges[before] = edges[before - 1u];
            before--;
        }
        edges[before] = value;
    }
    size_t unique = 0;
    for (size_t at = 0; at < *count; at++) {
        if (unique == 0u || edges[at] != edges[unique - 1u])
            edges[unique++] = edges[at];
    }
    *count = unique;
}

static bool ui_media_emit_region(
    PspUiOverlayRegion *regions, size_t *count,
    const PspUiOverlayRegion *region)
{
    if (regions == NULL || count == NULL || region == NULL) return false;
    /* Identical horizontal spans in adjacent sweep strips are one rectangle,
       so ordinary player states retain only three or four regions. */
    for (size_t at = 0; at < *count; at++) {
        PspUiOverlayRegion *previous = &regions[at];
        if (previous->left == region->left
            && previous->right == region->right
            && previous->bottom == region->top
            && previous->needs_backdrop == region->needs_backdrop) {
            previous->bottom = region->bottom;
            return true;
        }
    }
    if (*count >= PSP_UI_MEDIA_OVERLAY_REGION_LIMIT) return false;
    regions[(*count)++] = *region;
    return true;
}

static size_t ui_media_union_regions(
    const UiMediaRawRegion *raw, size_t raw_count,
    int width, int height, PspUiOverlayRegion *regions, size_t capacity)
{
    if (raw_count == 0u || regions == NULL || capacity == 0u) return 0u;
    int x_edges[UI_MEDIA_RAW_REGION_LIMIT * 2u];
    int y_edges[UI_MEDIA_RAW_REGION_LIMIT * 2u];
    size_t x_count = 0u, y_count = 0u;
    for (size_t at = 0; at < raw_count; at++) {
        x_edges[x_count++] = raw[at].left;
        x_edges[x_count++] = raw[at].right;
        y_edges[y_count++] = raw[at].top;
        y_edges[y_count++] = raw[at].bottom;
    }
    ui_media_sort_unique_edges(x_edges, &x_count);
    ui_media_sort_unique_edges(y_edges, &y_count);

    PspUiOverlayRegion exact[PSP_UI_MEDIA_OVERLAY_REGION_LIMIT];
    size_t exact_count = 0u;
    bool overflow = false;
    for (size_t y = 0; y + 1u < y_count && !overflow; y++) {
        PspUiOverlayRegion strip[UI_MEDIA_RAW_REGION_LIMIT * 2u];
        size_t strip_count = 0u;
        for (size_t x = 0; x + 1u < x_count; x++) {
            bool covered = false;
            bool needs_backdrop = false;
            for (size_t at = 0; at < raw_count; at++) {
                bool contains = raw[at].left <= x_edges[x]
                    && raw[at].right >= x_edges[x + 1u]
                    && raw[at].top <= y_edges[y]
                    && raw[at].bottom >= y_edges[y + 1u];
                if (!contains) continue;
                covered = true;
                needs_backdrop = needs_backdrop || raw[at].needs_backdrop;
            }
            if (!covered) continue;
            if (strip_count != 0u
                && strip[strip_count - 1u].right == x_edges[x]
                && strip[strip_count - 1u].needs_backdrop
                       == needs_backdrop) {
                strip[strip_count - 1u].right = x_edges[x + 1u];
            } else {
                strip[strip_count++] = (PspUiOverlayRegion) {
                    x_edges[x], y_edges[y], x_edges[x + 1u],
                    y_edges[y + 1u], needs_backdrop
                };
            }
        }
        for (size_t at = 0; at < strip_count; at++) {
            if (!ui_media_emit_region(exact, &exact_count, &strip[at])) {
                overflow = true;
                break;
            }
        }
    }
    if (overflow || exact_count > capacity) {
        /* The fixed player geometry never reaches this path. If a future
           overlay exceeds the compact union, retain correctness by importing
           one full backdrop rather than silently omitting written pixels. */
        regions[0] = (PspUiOverlayRegion) {
            0, 0, width, height, true
        };
        return 1u;
    }
    memcpy(regions, exact, exact_count * sizeof(*regions));
    return exact_count;
}

static size_t ui_media_overlay_regions(
    const PspUiMediaState *media, const PspUiMediaPreview *preview,
    int width, int height, PspUiOverlayRegion *regions, size_t capacity,
    bool include_track_menu)
{
    if (media == NULL || !media->visible || regions == NULL || capacity == 0u
        || width <= 0 || height <= 0) return 0u;
    const PspUiMediaPresentation *presentation = media->presentation;
    UiMediaRawRegion raw[UI_MEDIA_RAW_REGION_LIMIT];
    size_t raw_count = 0u;
    if (media->audio_only) {
        /* The listening view paints every pixel opaquely. */
        regions[0] = (PspUiOverlayRegion) {0, 0, width, height, false};
        return 1u;
    }
    if (!media->controls_visible) {
        if (media->buffering) {
            ui_media_add_raw_region(
                raw, &raw_count,
                width / 2 - UI_MEDIA_BUFFERING_REGION_HALF_WIDTH,
                height / 2 - 19,
                width / 2 + UI_MEDIA_BUFFERING_REGION_HALF_WIDTH,
                height / 2 + 19,
                width, height, true);
        }
        if (presentation != NULL && presentation->subtitle_text[0] != '\0') {
            UiRect subtitle = media_subtitle_rect(media, width, height);
            ui_media_add_raw_region(
                raw, &raw_count, subtitle.x, subtitle.y,
                subtitle.x + subtitle.width, subtitle.y + subtitle.height,
                width, height,
                presentation->subtitle_background
                    == BROWSER_SUBTITLE_BACKGROUND_SHADOW);
        }
        return ui_media_union_regions(
            raw, raw_count, width, height, regions, capacity);
    }
    bool track_menu_open = presentation != NULL
        && presentation->track_menu_open;
    /* The chooser is modal and already carries its own opaque ground. Do not
       spend a video frame painting the title, timeline, badge, or subtitles
       behind it; on the PSP those obscured layers materially slow decoding. */
    if (track_menu_open) {
        if (include_track_menu) {
            UiRect menu = media_track_menu_rect(media, width, height);
            ui_media_add_raw_region(
                raw, &raw_count, menu.x, menu.y,
                menu.x + menu.width, menu.y + menu.height,
                width, height, false);
        }
        return ui_media_union_regions(
            raw, raw_count, width, height, regions, capacity);
    }
    ui_media_add_raw_region(
        raw, &raw_count, 0, 0, width, UI_MEDIA_TITLE_BAR_HEIGHT,
        width, height, false);
    if (media->resolving || media->failed) {
        UiRect message = media->failed
            ? media_failed_panel_rect(media, width, height)
            : (UiRect) {width / 2 - 152, height / 2 - 41, 304, 82};
        ui_media_add_raw_region(
            raw, &raw_count, message.x, message.y,
            message.x + message.width + 4,
            message.y + message.height + 5,
            width, height, true);
        if (media->resolving) {
            ui_media_add_raw_region(
                raw, &raw_count, 0,
                height - media_control_bar_height(media), width, height,
                width, height, false);
        }
        return ui_media_union_regions(
            raw, raw_count, width, height, regions, capacity);
    }
    if (media->seek_preview_active && preview != NULL
        && preview->pixels != NULL && preview->width > 0
        && preview->height > 0 && preview->stride >= preview->width) {
        int top = UI_MEDIA_PREVIEW_TOP - UI_MEDIA_PREVIEW_PANEL_MARGIN;
        ui_media_add_raw_region(
            raw, &raw_count,
            18 - UI_MEDIA_PREVIEW_PANEL_MARGIN, top,
            18 + 128 + UI_MEDIA_PREVIEW_PANEL_MARGIN,
            top + UI_MEDIA_PREVIEW_HEIGHT + UI_MEDIA_PREVIEW_PANEL_EXTRA,
            width, height, true);
    }
    int badge_center_y = media_badge_center_y(media, height);
    int half_width = media->buffering
        ? UI_MEDIA_BUFFERING_REGION_HALF_WIDTH
        : UI_MEDIA_BADGE_WIDTH / 2;
    ui_media_add_raw_region(
        raw, &raw_count, width / 2 - half_width,
        badge_center_y - UI_MEDIA_BADGE_HEIGHT / 2,
        width / 2 + half_width,
        badge_center_y - UI_MEDIA_BADGE_HEIGHT / 2
            + UI_MEDIA_BADGE_HEIGHT,
        width, height, true);
    ui_media_add_raw_region(
        raw, &raw_count, 0, height - media_control_bar_height(media),
        width, height, width, height, false);
    if (presentation != NULL && presentation->subtitle_text[0] != '\0') {
        UiRect subtitle = media_subtitle_rect(media, width, height);
        ui_media_add_raw_region(
            raw, &raw_count, subtitle.x, subtitle.y,
            subtitle.x + subtitle.width, subtitle.y + subtitle.height,
            width, height,
            presentation->subtitle_background
                == BROWSER_SUBTITLE_BACKGROUND_SHADOW);
    }
    return ui_media_union_regions(
        raw, raw_count, width, height, regions, capacity);
}

size_t psp_ui_media_overlay_regions(
    const PspUiMediaState *media, const PspUiMediaPreview *preview,
    int width, int height, PspUiOverlayRegion *regions, size_t capacity)
{
    return ui_media_overlay_regions(
        media, preview, width, height, regions, capacity, true);
}

size_t psp_ui_media_overlay_regions_without_track_menu(
    const PspUiMediaState *media, const PspUiMediaPreview *preview,
    int width, int height, PspUiOverlayRegion *regions, size_t capacity)
{
    return ui_media_overlay_regions(
        media, preview, width, height, regions, capacity, false);
}

static void draw_media_control_bar_ground(
    const PspUiMediaState *media, uint16_t *pixels, int width, int height, int stride)
{
    int bar_top = height - media_control_bar_height(media);
    int hint_top = height - 38 + media_control_offset(media);
    psp_ui_fill_rect(pixels, width, height, stride,
              (UiRect) {0, bar_top, width, hint_top - bar_top},
              PSP_THEME_CHROME_BAR, 4);
    /* The hint backdrop is the opaque bar above, never video. Blend the two
       uniform colors once, not once per pixel after an overlapping fill. */
    psp_ui_fill_rect(pixels, width, height, stride,
              (UiRect) {0, hint_top, width, height - hint_top},
              blend565(PSP_THEME_HINT_BAR, PSP_THEME_CHROME_BAR, 6u), 4);
}

/*
 * The buttons the main legend has no room for, small and right-aligned on
 * the time row: the D-pad's 10-second seek, Square's captions and Circle.
 * The bar keeps its height; `left` is where the time text ends.
 */
/* The immutable catalogs carry TRI as a controller token. Substitute only
   that standalone token after translation; the wording and order stay as
   authored, including for right-to-left layouts. Both are three bytes. */
static const char *media_triangle_hint(
    const char *text, char buffer[TILEFINCH_UI_TRANSLATION_VALUE_BYTES + 1u])
{
    for (const char *at = text; (at = strstr(at, "TRI")) != NULL; at += 3) {
        if ((at != text && at[-1] != ' ') || (at[3] != ' ' && at[3] != '\0')) continue;
        size_t bytes = strlen(text);
        if (bytes > TILEFINCH_UI_TRANSLATION_VALUE_BYTES) break;
        memcpy(buffer, text, bytes + 1u);
        memcpy(buffer + (at - text), UI_TRIANGLE_SYMBOL, 3u);
        return buffer;
    }
    return text;
}

static TILEFINCH_OUT_OF_LINE void draw_media_button_hint(
                                   uint16_t *pixels, int width, int height, int stride,
                                   int left, int y, const char *text, int right,
                                   uint16_t color, int scale)
{
    char hint[TILEFINCH_UI_TRANSLATION_VALUE_BYTES + 1u];
    psp_ui_draw_fitted_ui_text(pixels, width, height, stride, left, y,
                        media_triangle_hint(text, hint), right, color, scale, false);
}

static void draw_media_secondary_hint(
    const PspUiMediaState *media, uint16_t *pixels,
    int width, int height, int stride, int left, int right, int y,
    uint16_t muted)
{
    /* Named from the video, not from the moment's enabled state, so a seek
       that rebuilds the decoder hands back exactly the bar it showed. */
    const char *parts[5];
    size_t count = 0;
    if (media->duration_us != 0 && !media->live)
        parts[count++] = tilefinch_ui_text("LEFT/RIGHT 10S");
    if (media->presentation != NULL
        && media->presentation->subtitle_track_count != 0) {
        if (count != 0) parts[count++] = "   ";
        parts[count++] = tilefinch_ui_text("\xe2\x96\xa1 CAPTIONS");
    }
    if (!media->seek_preview_active) {
        if (count != 0) parts[count++] = "   ";
        parts[count++] = tilefinch_ui_text("O CLOSE");
    }
    char legend[256];
    psp_ui_join_reading_order(legend, sizeof(legend), parts, count);
    if (legend[0] == '\0') return;
    int legend_width = psp_ui_chrome_text_width_bytes(
        legend, strlen(legend), 1, false);
    int x = right - legend_width;
    if (x < left + UI_LEGEND_PAIR_GAP) x = left + UI_LEGEND_PAIR_GAP;
    psp_ui_draw_fitted_ui_text(pixels, width, height, stride, x, y + 3, legend,
                        right, muted, 1, false);
}

/* A catalog label centred between left and right, compact if it must. */
static void draw_centered_ui_text(
    uint16_t *pixels, int width, int height, int stride, int left,
    int right, int y, const char *text, uint16_t color, int scale)
{
    int text_width = psp_ui_chrome_text_width_bytes(text, strlen(text), scale, false);
    if (scale > 1 && text_width > right - left) {
        scale = 1;
        text_width = psp_ui_chrome_text_width_bytes(text, strlen(text), 1, false);
    }
    int x = text_width >= right - left
        ? left : left + (right - left - text_width) / 2;
    psp_ui_draw_fitted_ui_text(pixels, width, height, stride, x, y, text, right,
                        color, scale, false);
}

void psp_image_view_overlay(const PspImageView *v, unsigned index,
                            unsigned count, uint16_t *pixels, int stride)
{
    if (!v || !v->hint_ms || !pixels || stride < 480 || !v->width) return;
    unsigned opacity = v->hint_ms >= 240 ? 3u : (v->hint_ms + 79) / 80;
    uint16_t ink = blend565(0xffffu, 0, opacity * 2u + 2u);
    int natural = v->width > v->height ? v->width : v->height;
    int longest = v->scaled_w > v->scaled_h ? v->scaled_w : v->scaled_h;
    unsigned zoom = (unsigned) (((int64_t) longest * 100 + natural / 2) / natural);
    char info[96];
    snprintf(info, sizeof(info), "%u/%u     %d x %d     %u%%", index, count,
             v->width, v->height, zoom);
    psp_ui_fill_rect(pixels, 480, 272, stride, (UiRect){0, 0, 480, 26}, 0, opacity);
    psp_ui_draw_fitted_ui_text(pixels, 480, 272, stride, 12, 6, info, 396, ink, 2, false);
    if (count > 1) {
        int left = 468 - psp_ui_chrome_text_width_bytes("L/R", 3, 2, false);
        psp_ui_draw_fitted_ui_text(pixels, 480, 272, stride, left, 6, "L/R", 468, ink, 2, false);
    }
    psp_ui_fill_rect(pixels, 480, 272, stride, (UiRect){0, 224, 480, 48}, 0, opacity);
    char hints[TILEFINCH_UI_TRANSLATION_VALUE_BYTES + 1u];
    draw_centered_ui_text(pixels, 480, 272, stride, 8, 472, 230,
        media_triangle_hint(tilefinch_ui_text("X FIT/1:1  □ WIDTH  TRI OPTIONS  O BACK"),
                            hints), ink, 1);
    draw_centered_ui_text(pixels, 480, 272, stride, 8, 472, 252,
        tilefinch_ui_text("UP/DOWN ZOOM  STICK PAN  SELECT ROTATE"), ink, 1);
    if (v->scaled_w <= 480 && v->scaled_h <= 272) return;
    /* The outline is in display orientation, like the stick's axes. */
    int w = 1 + (int) (72LL * v->scaled_w / longest);
    int h = 1 + (int) (72LL * v->scaled_h / longest);
    int x = 466 - w, y = 210 - h;
    int vw = v->scaled_w > 480 ? 1 + 480 * (w - 1) / v->scaled_w : w;
    int vh = v->scaled_h > 272 ? 1 + 272 * (h - 1) / v->scaled_h : h;
    psp_ui_fill_rect(pixels, 480, 272, stride, (UiRect){x-3, y-3, w+6, h+6}, 0, opacity);
    psp_ui_outline_rect(pixels, 480, 272, stride, (UiRect){x-1, y-1, w+2, h+2},
                 blend565(ink, 0, 4), 1);
    x += (int) ((int64_t) v->x * w / v->scaled_w);
    y += (int) ((int64_t) v->y * h / v->scaled_h);
    psp_ui_outline_rect(pixels, 480, 272, stride, (UiRect){x, y, vw, vh}, ink, 1);
}

/* Author or network text (a station description, a host), centred and
   ellipsized inside its row; drawn with the title's face so it can carry
   the station's own script. */
static void draw_centered_author_text(
    const PspUiMediaState *media, uint16_t *pixels, int width, int height,
    int stride, int left, int right, int y, const char *text,
    uint16_t color)
{
    if (text == NULL || text[0] == '\0') return;
    int text_width = psp_ui_chrome_text_width_bytes(text, strlen(text), 1, false);
    bool fits = text_width <= right - left;
    int x = fits ? left + (right - left - text_width) / 2 : left;
    /* The painter reserves room for an ellipsis while text remains; text
       that fits must not lose its last characters to that reserve. */
    psp_ui_draw_text_with_font(
        pixels, width, height, stride, x, y, text,
        PSP_UI_MEDIA_AUDIO_TEXT_CAPACITY,
        fits ? x + text_width + 3 * psp_ui_ellipsis_advance(1, false, NULL)
             : right,
        color, 1,
        media->presentation == NULL ? NULL : media->presentation->title_font,
        false);
}

/* The listening state under the badge: what the listener hears now. */
static const char *media_audio_state_key(const PspUiMediaState *media)
{
    if (media->reconnecting) return "Reconnecting...";
    if (media->buffering) return "Buffering...";
    if (media->ended) return "Finished";
    return media->playing ? "Playing" : "Playback paused";
}

/*
 * Audio-only media's body: no picture, so the space between the title and
 * control bars becomes a listening card -- the play/pause badge, the state
 * in words, the station's description and where the audio comes from, with
 * a marker when it arrives unencrypted. Every row is bounded to the panel
 * and ellipsized; nothing depends on the listening time.
 */
/* Cold beside the video overlay: kept out of the hot compositor. */
static __attribute__((noinline)) void draw_media_audio_body(
    const PspUiMediaState *media, uint16_t *pixels,
    int width, int height, int stride)
{
    const PspUiMediaPresentation *p = media->presentation;
    int top = UI_MEDIA_TITLE_BAR_HEIGHT;
    int bottom = height - media_control_bar_height(media);
    int middle = (top + bottom) / 2;
    int left = 24, right = width - 24;
    draw_media_play_pause(pixels, width, height, stride, width / 2,
                          middle - 38, media->playing && !media->ended);
    draw_centered_ui_text(
        pixels, width, height, stride, left, right, middle - 8,
        tilefinch_ui_text(media_audio_state_key(media)),
        media->reconnecting ? PSP_THEME_WARN : PSP_THEME_TEXT, 2);
    bool detail = p != NULL && p->audio_detail[0] != '\0';
    if (detail)
        draw_centered_author_text(
            media, pixels, width, height, stride, left, right, middle + 18,
            p->audio_detail, PSP_THEME_TEXT_MUTED);
    if (p == NULL || (p->audio_source[0] == '\0' && !p->audio_unencrypted))
        return;
    /* The source row: host, then the marker as a small chip. The chip is
       never shortened; a long host gives way to it. */
    int y = middle + (detail ? 38 : 18);
    const char *marker = tilefinch_ui_text("Not encrypted");
    int chip_width = p->audio_unencrypted
        ? psp_ui_chrome_text_width_bytes(marker, strlen(marker), 1, false) + 12 : 0;
    if (chip_width > right - left) chip_width = right - left;
    int gap = p->audio_source[0] != '\0' && chip_width != 0 ? 8 : 0;
    /* The host gives way at its start, so its registrable end shows. */
    int host_room = right - left - chip_width - gap;
    char host[UI_HOST_SHOWN_BYTES];
    UiHostFit fit = {host_room, 1, false, sizeof(host)};
    int host_width = psp_ui_host_fit_text(p->audio_source, &fit, host);
    bool host_fits = host_width >= 0;
    if (!host_fits) {
        copy_string(host, sizeof(host), "...");
        host_width = host_room;
    }
    int x = left + (right - left - host_width - gap - chip_width) / 2;
    if (p->audio_source[0] != '\0')
        psp_ui_draw_text_with_font(
            pixels, width, height, stride, x, y, host, sizeof(host),
            x + host_width
                + (host_fits ? 3 * psp_ui_ellipsis_advance(1, false, NULL) : 0),
            PSP_THEME_TEXT_MUTED, 1, NULL, false);
    if (chip_width == 0) return;
    UiRect chip = {x + host_width + gap, y - 2, chip_width, 16};
    psp_ui_fill_round_rect(pixels, width, height, stride, chip,
                    PSP_THEME_RADIUS_CHIP, PSP_THEME_SURFACE, 4);
    psp_ui_draw_fitted_ui_text(pixels, width, height, stride, chip.x + 6, y,
                        marker, chip.x + chip.width - 6, PSP_THEME_WARN, 1,
                        false);
}

/*
 * Audio without a timeline -- a live station, or a file of unknown length
 * that cannot seek: no scrubber that would promise seeking. The time row
 * names LIVE and counts listening time; the hint names only what works.
 */
/* Cold beside the video overlay: kept out of the hot compositor. */
static __attribute__((noinline)) void draw_media_audio_bar(
    const PspUiMediaState *media, uint16_t *pixels,
    int width, int height, int stride, bool tracks_available)
{
    int offset = media_control_offset(media);
    int left = 24, right = width - 24, y = height - 53 + offset;
    int x = left;
    if (media->live) {
        const char *live = tilefinch_ui_text("LIVE");
        int live_width = psp_ui_chrome_text_width_bytes(live, strlen(live), 1, true);
        UiRect chip = {x, y - 1, live_width + 12, 18};
        psp_ui_fill_round_rect(pixels, width, height, stride, chip,
                        PSP_THEME_RADIUS_CHIP, PSP_THEME_ACCENT, 4);
        psp_ui_draw_fitted_ui_text(pixels, width, height, stride, chip.x + 6,
                            y + 2, live, chip.x + chip.width - 6,
                            PSP_THEME_ON_ACCENT, 1, true);
        x = chip.x + chip.width + 10;
    }
    char elapsed[24];
    media_format_time(media->current_time_us, elapsed, sizeof(elapsed));
    int time_end = psp_ui_draw_fitted_ui_text(
        pixels, width, height, stride, x, y, elapsed, right,
        PSP_THEME_TEXT, 2, false);
    draw_media_secondary_hint(media, pixels, width, height, stride,
                              time_end, right, y, PSP_THEME_TEXT_MUTED);
    draw_media_button_hint(pixels, width, height, stride, left, height - 31 + offset,
              tilefinch_ui_text(tracks_available
                  ? (media->playing ? "X PAUSE  TRI TRACKS"
                                    : "X PLAY  TRI TRACKS")
                  : (media->playing ? "X PAUSE" : "X PLAY")),
              right, PSP_THEME_TEXT_MUTED, width < 360 ? 1 : 2);
}

static void draw_media_control_bar(
    const PspUiMediaState *media, uint16_t *pixels,
    int width, int height, int stride)
{
    uint16_t text = PSP_THEME_TEXT;
    uint16_t muted = PSP_THEME_TEXT_MUTED;
    uint16_t accent = PSP_THEME_ACCENT;
    bool tracks_available = media_menu_available(media);
    draw_media_control_bar_ground(media, pixels, width, height, stride);
    if (media->audio_only && (media->live || media->duration_us == 0)
        && !media->seek_preview_active) {
        draw_media_audio_bar(media, pixels, width, height, stride,
                             tracks_available);
        return;
    }
    int offset = media_control_offset(media);
    int left = 24, right = width - 24, track_y = height - 69 + offset;
    psp_ui_fill_round_rect(pixels, width, height, stride,
                    (UiRect) {left, track_y, right - left, 4}, 2,
                    PSP_THEME_TEXT_FAINT, 4);
    if (media->live) {
        /* A rolling window has no stable zero or duration. Keep the familiar
           control surface but make its timeline explicitly non-seekable. */
        psp_ui_fill_round_rect(pixels, width, height, stride,
                        (UiRect) {right - 26, track_y, 26, 4}, 2,
                        accent, 4);
        psp_ui_fill_round_rect(pixels, width, height, stride,
                        (UiRect) {right - 5, track_y - 3, 10, 10}, 5,
                        PSP_THEME_ACCENT_HI, 4);
        int live_end = psp_ui_draw_fitted_ui_text(
            pixels, width, height, stride, left, height - 53 + offset,
            tilefinch_ui_text("LIVE"), right, text, 2, false);
        draw_media_secondary_hint(media, pixels, width, height, stride,
                                  live_end, right, height - 53 + offset,
                                  muted);
        draw_media_button_hint(pixels, width, height, stride, left, height - 31 + offset,
                  tilefinch_ui_text(tracks_available
                      ? (media->playing
                          ? "X PAUSE  TRI TRACKS"
                          : "X PLAY  TRI TRACKS")
                      : (media->playing ? "X PAUSE" : "X PLAY")),
                  right, muted, width < 360 ? 1 : 2);
        if (media_rotation_hint(media))
            psp_ui_draw_fitted_ui_text(pixels, width, height, stride, left, height - 13,
                      tilefinch_ui_text("SELECT ROTATE"), right, muted, 1, false);
        return;
    }
    if (media->duration_us != 0 && media->buffered_visual_pixel != 0u) {
        int buffered_width = (int) (
            (unsigned) media->buffered_visual_pixel
                * (unsigned) (right - left)
            / UI_MEDIA_TIMELINE_PIXELS);
        if (buffered_width > 0)
            psp_ui_fill_round_rect(
                pixels, width, height, stride,
                (UiRect) {left, track_y, buffered_width, 4},
                2, muted, 4);
    }
    int filled = (int) (
        (unsigned) media->timeline_visual_pixel
            * (unsigned) (right - left)
        / UI_MEDIA_TIMELINE_PIXELS);
    uint64_t display_time = media->seek_preview_active
        ? media->seek_preview_time_us : media->current_time_us;
    if (filled > 0) {
        psp_ui_fill_round_rect(pixels, width, height, stride,
                        (UiRect) {left, track_y, filled, 4},
                        2, accent, 4);
    }
    if (media->presentation != NULL && media->duration_us != 0) {
        const PspUiMediaPresentation *p = media->presentation;
        for (unsigned at = 0; at < p->chapter_count; at++) {
            uint64_t time = (uint64_t) p->chapters[at].seconds * 1000000u;
            if (time >= media->duration_us) break;
            int x = left + (int) ((unsigned) media_timeline_pixel(time, media->duration_us)
                * (unsigned) (right - left) / UI_MEDIA_TIMELINE_PIXELS);
            psp_ui_fill_rect(pixels, width, height, stride,
                (UiRect) {x - 1, track_y - 2, 2, 8}, muted, 4);
        }
        int chapter = media_current_chapter(media);
        if (chapter >= 0)
            draw_media_row_text(pixels, width, height, stride, left, height - 85 + offset,
                p->chapters[chapter].title, MEDIA_CHAPTER_TITLE_CAPACITY - 1u,
                right, text, p->title_font);
    }
    psp_ui_fill_round_rect(pixels, width, height, stride,
                    (UiRect) {left + filled - 4, track_y - 3, 10, 10},
                    5, PSP_THEME_ACCENT_HI, 4);
    char current[24], duration[24], legend[64];
    media_format_time(display_time, current, sizeof(current));
    media_format_time(media->duration_us, duration, sizeof(duration));
    /* The times read left to right, as one piece. */
    char times[48];
    snprintf(times, sizeof(times), "%s / %s", current, duration);
    const char *pieces[] = {
        media->seek_preview_active ? tilefinch_ui_text("SEEK") : NULL,
        media->seek_preview_active ? " " : NULL, times
    };
    psp_ui_join_reading_order(legend, sizeof(legend), pieces, 3u);
    int time_end = psp_ui_draw_fitted_ui_text(
        pixels, width, height, stride, left, height - 53 + offset,
        legend, right, text, 2, false);
    draw_media_secondary_hint(media, pixels, width, height, stride,
                              time_end, right, height - 53 + offset, muted);
    draw_media_button_hint(pixels, width, height, stride, left, height - 31 + offset,
              tilefinch_ui_text(media->seek_preview_active
                  ? "X GO   O CANCEL"
                  : media_playlist_active(media)
                      ? (media->playing ? "X PAUSE  TRI QUEUE  L/R VIDEO" : "X PLAY  TRI QUEUE  L/R VIDEO")
                  : tracks_available
                      ? (media->playing
                          ? "X PAUSE  TRI MENU  L/R SEEK"
                          : "X PLAY  TRI MENU  L/R SEEK")
                      : (media->playing
                          ? "STICK/L/R SEEK  X PAUSE"
                          : "STICK/L/R SEEK  X PLAY")),
              right, muted, width < 360 ? 1 : 2);
    if (media_rotation_hint(media))
        psp_ui_draw_fitted_ui_text(pixels, width, height, stride, left, height - 13,
                  tilefinch_ui_text("SELECT ROTATE"), right, muted, 1, false);
}

static void draw_media_subtitle(
    const PspUiMediaState *media, uint16_t *pixels,
    int width, int height, int stride)
{
    if (media == NULL || media->presentation == NULL
        || media->presentation->subtitle_text[0] == '\0') return;
    const PspUiMediaPresentation *presentation = media->presentation;
    UiRect box = media_subtitle_rect(media, width, height);
    int scale = presentation->subtitle_size == BROWSER_SUBTITLE_SIZE_SMALL
        ? 1 : 2;
    char lines[2][PSP_UI_MEDIA_SUBTITLE_TEXT_CAPACITY] = {{0}};
    const char *text = presentation->subtitle_text;
    size_t bytes = strlen(text);
    size_t at = 0, last_break = SIZE_MAX, after_break = 0;
    int line_width = 0;
    int maximum_width = box.width - 20;
    while (at < bytes) {
        unsigned codepoint = 0;
        size_t used = psp_ui_text_next_glyph(text + at, bytes - at, &codepoint, NULL);
        if (used == 0) break;
        int advance = psp_ui_chrome_glyph_advance(codepoint, scale, false);
        if (codepoint == '\n') {
            last_break = at;
            after_break = at + used;
            break;
        }
        if (line_width > maximum_width - advance) break;
        if (codepoint == ' ' || codepoint == '\t') {
            last_break = at;
            after_break = at + used;
        }
        line_width += advance;
        at += used;
    }
    size_t first_bytes = bytes;
    size_t second_at = bytes;
    if (at < bytes) {
        if (last_break != SIZE_MAX) {
            first_bytes = last_break;
            second_at = after_break;
        } else if (at != 0) {
            first_bytes = at;
            second_at = at;
        } else {
            unsigned ignored = 0;
            size_t used = font_utf8_next(text, bytes, &ignored);
            first_bytes = used;
            second_at = used;
        }
        while (second_at < bytes
               && (text[second_at] == ' ' || text[second_at] == '\t'
                   || text[second_at] == '\n' || text[second_at] == '\r'))
            second_at++;
    }
    if (first_bytes >= sizeof(lines[0])) first_bytes = sizeof(lines[0]) - 1u;
    memcpy(lines[0], text, first_bytes);
    lines[0][first_bytes] = '\0';
    size_t second_bytes = bytes - second_at;
    if (second_bytes >= sizeof(lines[1]))
        second_bytes = sizeof(lines[1]) - 1u;
    memcpy(lines[1], text + second_at, second_bytes);
    lines[1][second_bytes] = '\0';
    unsigned line_count = lines[1][0] == '\0' ? 1u : 2u;
    int line_step = scale == 1 ? 14 : 20;
    int text_height = (int) line_count * line_step;
    int text_y = box.y + (box.height - text_height) / 2;
    if (presentation->subtitle_background
            == BROWSER_SUBTITLE_BACKGROUND_BOX) {
        /* An opaque ground avoids importing the moving 8888 picture for
           every captioned frame. */
        psp_ui_fill_rect(pixels, width, height, stride, box,
                  PSP_THEME_CHROME_BAR, 4);
    }
    for (unsigned line = 0; line < line_count; line++) {
        int y = text_y + (int) line * line_step;
        int x = box.x + 10;
        int row_width = psp_ui_chrome_text_width_bytes(
            lines[line], SIZE_MAX, scale, false);
        /* A row of right-to-left text starts at the box's right edge. */
        if (presentation->subtitle_right_to_left && row_width < maximum_width)
            x += maximum_width - row_width;
        /* A row that fits needs no room kept for an ellipsis. */
        int row_limit = box.x + box.width - 10;
        if (row_width <= maximum_width)
            row_limit += 3 * psp_ui_ellipsis_advance(scale, false, NULL);
        if (presentation->subtitle_background
                == BROWSER_SUBTITLE_BACKGROUND_SHADOW) {
            psp_ui_draw_text_with_font(
                pixels, width, height, stride, x + 1, y + 1,
                lines[line], 96, row_limit + 1,
                rgb565(0, 0, 0), scale, NULL, false);
        }
        psp_ui_draw_text_with_font(
            pixels, width, height, stride, x, y,
            lines[line], 96, row_limit,
            PSP_THEME_TEXT, scale, NULL, false);
    }
}

const char *psp_ui_media_shown_title(PspUiMediaState *media, Budget *budget,
                                     const char *source)
{
    if (media == NULL || media->presentation == NULL || source == NULL
        || !text_bidi_maybe_needed(source, strlen(source))) return source;
    PspUiMediaPresentation *p = media->presentation;
    uint32_t hash = 2166136261u;
    for (const unsigned char *at = (const unsigned char *) source; *at; at++)
        hash = (hash ^ *at) * 16777619u;
    uint64_t glyphs = font_optional_glyph_generation();
    if (p->shown_title[0] != '\0' && p->shown_title_hash == hash
        && p->shown_title_glyphs == glyphs) return p->shown_title;
    /* The painter's own bounds: from x=14 to the bar's clock, at scale 2.
       Shaped aside, then stored under the fence. */
    char shown[sizeof(p->shown_title)];
    bool right_to_left = false;
    bool prepared = psp_ui_visual_text(budget, source, 480 - 46 - 14, 2,
                                       p->title_font, 1u, shown,
                                       sizeof(shown), &right_to_left);
    p->shown_title_hash = hash;
    p->shown_title_glyphs = glyphs;
    if (prepared || p->shown_title[0] != '\0') {
        bool held = psp_ui_media_fence_acquire(media);
        if (prepared) memcpy(p->shown_title, shown, strlen(shown) + 1u);
        else p->shown_title[0] = '\0';
        p->shown_title_right_to_left = prepared && right_to_left;
        psp_ui_media_fence_release(media, held);
    }
    return prepared ? p->shown_title : source;
}

void psp_ui_media_prepare_row_text(PspUiMediaState *media, Budget *budget,
                                   char *text, size_t capacity)
{
    char shown[128];
    if (media == NULL || text == NULL || capacity > sizeof(shown)
        || capacity < 16u) return;
    /* Ordered and shaped only: wide enough that only the capacity, never
       the width, cuts it (draw_media_row_text cuts it when drawn). */
    bool right_to_left = false;
    size_t mark = sizeof(ui_row_right_to_left_mark) - 1u;
    if (!psp_ui_visual_text(
            budget, text, INT_MAX / 4, 1,
            media->presentation == NULL ? NULL : media->presentation->title_font,
            1u, shown + mark, capacity - mark, &right_to_left)) return;
    memcpy(shown, ui_row_right_to_left_mark, mark);
    const char *row = right_to_left ? shown : shown + mark;
    memcpy(text, row, strlen(row) + 1u);
}

void psp_ui_media_set_subtitle_bidi(PspUiMediaState *media, Budget *budget,
                                    const char *text)
{
    if (media == NULL || media->presentation == NULL) return;
    PspUiMediaPresentation *presentation = media->presentation;
    /* Shaped aside, then stored under the fence: the cue as it is when it
       needs no reordering or cannot be prepared. */
    char rows[PSP_UI_MEDIA_SUBTITLE_TEXT_CAPACITY];
    int scale = presentation->subtitle_size == BROWSER_SUBTITLE_SIZE_SMALL
        ? 1 : 2;
    bool right_to_left = false;
    bool prepared = psp_ui_visual_text(
        budget, text, media_subtitle_rect(media, 480, 272).width - 20,
        scale, NULL, 2u, rows, sizeof(rows), &right_to_left);
    bool held = psp_ui_media_fence_acquire(media);
    if (prepared) {
        memcpy(presentation->subtitle_text, rows, strlen(rows) + 1u);
        presentation->subtitle_right_to_left = right_to_left;
    } else {
        copy_string(presentation->subtitle_text,
                    sizeof(presentation->subtitle_text),
                    text == NULL ? "" : text);
        presentation->subtitle_right_to_left = false;
    }
    psp_ui_media_fence_release(media, held);
}

static TILEFINCH_OUT_OF_LINE void draw_media_queue_row(
    const PspUiMediaPresentation *p, unsigned at, uint16_t *pixels,
    int width, int height, int stride, UiRect box)
{
    char number[20];
    int y = box.y + UI_MEDIA_QUEUE_ROW_TEXT_TOP
        + ((int) at - 1) * UI_MEDIA_QUEUE_ROW_STRIDE;
    bool focused = p->track_menu_selection == at + PSP_UI_MEDIA_QUEUE_CONTROL_ROWS;
    if (focused) psp_ui_fill_round_rect(pixels, width, height, stride,
        (UiRect){box.x + 10, y - UI_MEDIA_QUEUE_ROW_INK_OFFSET,
                 box.width - 20, UI_MEDIA_QUEUE_ROW_INK_HEIGHT}, 4, PSP_THEME_SURFACE, 4);
    snprintf(number, sizeof(number), "%u.", (unsigned) p->queue_position + at + 1u);
    psp_ui_draw_text(pixels, width, height, stride, box.x + 20, y, number, 8,
        PSP_THEME_TEXT_MUTED, 1);
    draw_media_row_text(pixels, width, height, stride, box.x + 62, y,
        p->queue_titles[at], 42, box.x + box.width - 20,
        focused ? PSP_THEME_TEXT : PSP_THEME_TEXT_MUTED, p->title_font);
}

/* The axis a right-to-left interface language mirrors the player menu's
   rows about: the menu's own middle. Zero otherwise. */
static int media_menu_mirror_axis(UiRect box)
{
    return psp_ui_chrome_right_to_left() ? 2 * box.x + box.width : 0;
}

static void draw_media_queue_toggle(const PspUiMediaPresentation *p,
    uint16_t *pixels, int width, int height, int stride, UiRect box)
{
    int y = box.y + box.height - 15;
    int button_end = psp_ui_draw_text(pixels, width, height, stride,
        box.x + 16, y, "□", 1, PSP_THEME_TEXT_MUTED, 1);
    psp_ui_draw_fitted_ui_text(pixels, width, height, stride,
        button_end + UI_LEGEND_INNER_GAP, y,
        tilefinch_ui_text(p->automatic_next ? "Automatic next: On" : "Automatic next: Off"),
        box.x + box.width - 16, PSP_THEME_TEXT_MUTED, 1, false);
}

bool psp_ui_media_raster_queue_update(const PspUiMediaState *media,
    unsigned old_selection, bool old_automatic_next,
    uint16_t *pixels, int width, int height, int stride)
{
    if (media == NULL || !media_queue_upcoming(media) || pixels == NULL
        || width < (int) PSP_UI_MEDIA_TRACK_MENU_WIDTH
        || height < (int) PSP_UI_MEDIA_TRACK_MENU_MAX_HEIGHT || stride < width)
        return false;
    /* A full repaint also retries pending/refused chrome glyphs. Keep that
       recovery behavior until the retained ink is complete; unused slots
       (zero) and permanently missing glyphs do not need a retry. */
    if (!psp_ui_media_chrome_ink_complete()) return false;
    const PspUiMediaPresentation *p = media->presentation;
    unsigned count = p->queue_count > 6 ? 6 : p->queue_count;
    unsigned first = PSP_UI_MEDIA_QUEUE_CONTROL_ROWS + 1u;
    if (old_selection != p->track_menu_selection
        && (old_selection < first || old_selection >= count + PSP_UI_MEDIA_QUEUE_CONTROL_ROWS
            || p->track_menu_selection < first || p->track_menu_selection >= count + PSP_UI_MEDIA_QUEUE_CONTROL_ROWS))
        return false;
    UiRect box = {0, 0, PSP_UI_MEDIA_TRACK_MENU_WIDTH, PSP_UI_MEDIA_TRACK_MENU_MAX_HEIGHT};
    psp_ui_mirror_axis = media_menu_mirror_axis(box);
    if (old_selection != p->track_menu_selection) {
        unsigned choices[] = {old_selection, p->track_menu_selection};
        for (unsigned at = 0; at < 2; at++) {
            unsigned item = choices[at] - PSP_UI_MEDIA_QUEUE_CONTROL_ROWS;
            int y = UI_MEDIA_QUEUE_ROW_TEXT_TOP
                + ((int) item - 1) * UI_MEDIA_QUEUE_ROW_STRIDE;
            psp_ui_fill_rect(pixels, width, height, stride,
                (UiRect){10, y - UI_MEDIA_QUEUE_ROW_INK_OFFSET,
                         box.width - 20, UI_MEDIA_QUEUE_ROW_INK_HEIGHT}, PSP_THEME_PANEL, 4);
            draw_media_queue_row(p, item, pixels, width, height, stride, box);
        }
    }
    if (old_automatic_next != p->automatic_next) {
        psp_ui_fill_rect(pixels, width, height, stride,
            (UiRect){0, box.height - 15, box.width, 15}, PSP_THEME_PANEL, 4);
        draw_media_queue_toggle(p, pixels, width, height, stride, box);
    }
    psp_ui_mirror_axis = 0;
    return true;
}

static inline __attribute__((always_inline)) void draw_media_queue_body(
    const PspUiMediaState *media, uint16_t *pixels,
    int width, int height, int stride, UiRect box)
{
    const PspUiMediaPresentation *presentation = media->presentation;
    char number[20];
    /* The marker points at the title, which side of it that is. */
    snprintf(number, sizeof(number), psp_ui_mirror_axis != 0 ? "#%u <" : "> #%u",
             (unsigned) presentation->queue_position + 1u);
    psp_ui_draw_text(pixels, width, height, stride, box.x + 20, box.y + 48,
        number, 16, PSP_THEME_ACCENT_HI, 1);
    if (presentation->queue_count)
        draw_media_row_text(pixels, width, height, stride, box.x + 78,
            box.y + 48, presentation->queue_titles[0], 42,
            box.x + box.width - 16, PSP_THEME_TEXT, presentation->title_font);
    else
        draw_media_title_text(media, pixels, width, height, stride,
            box.x + 78, box.y + 48, box.x + box.width - 16, PSP_THEME_TEXT, 1);
    psp_ui_draw_fitted_ui_text(pixels, width, height, stride, box.x + 20, box.y + 66,
        tilefinch_ui_text("Up next"), box.x + box.width - 16,
        PSP_THEME_TEXT_MUTED, 1, false);
    unsigned count = presentation->queue_count > 6u ? 6u : presentation->queue_count;
    for (unsigned at = 1; at < count; at++)
        draw_media_queue_row(presentation, at, pixels, width, height, stride, box);
    psp_ui_draw_fitted_ui_text(pixels, width, height, stride, box.x + 16,
        box.y + box.height - 29,
        presentation->queue_loading ? tilefinch_ui_text("Loading...")
            : ui_text_or_legacy("L/R TAB  X SELECT  O BACK",
                                "L/R  X SELECT  O BACK"),
        box.x + box.width - 16, PSP_THEME_TEXT_MUTED, 1, false);
    draw_media_queue_toggle(presentation, pixels, width, height, stride, box);
}

static const char *media_video_label(unsigned choice)
{
    return choice == PSP_UI_MEDIA_VIDEO_360P ? "360p"
        : choice == PSP_UI_MEDIA_VIDEO_240P ? "240p"
        : tilefinch_ui_text("Audio-only");
}

static void draw_media_track_row(
    const PspUiMediaState *media, unsigned first, unsigned at,
    uint16_t *pixels, int width, int height, int stride, UiRect box)
{
    const PspUiMediaPresentation *presentation = media->presentation;
    unsigned row = at - first;
    int y = box.y + 44 + (int) row * 16;
    bool queue_ended = media_queue_ended(media);
    bool selected = presentation->track_menu_tab == PSP_UI_MEDIA_TAB_AUDIO
        ? presentation->selected_audio_track == (int) at
        : presentation->track_menu_tab == PSP_UI_MEDIA_TAB_QUEUE ? !queue_ended && at == PSP_UI_MEDIA_QUEUE_CONTROL_ROWS
        : presentation->track_menu_tab == PSP_UI_MEDIA_TAB_CHAPTERS
            ? (int) at == media_current_chapter(media)
        : presentation->track_menu_tab == PSP_UI_MEDIA_TAB_VIDEO
            ? (int) at == media_video_row(presentation, presentation->selected_video)
            : (at == 0 ? presentation->selected_subtitle_track < 0
                   : presentation->selected_subtitle_track
                         == (int) at - 1);
    if (at == presentation->track_menu_selection)
        psp_ui_fill_round_rect(
            pixels, width, height, stride,
            (UiRect) {box.x + 10, y - 3, box.width - 20, 17},
            4, PSP_THEME_SURFACE, 4);
    const char *label = presentation->track_menu_tab == PSP_UI_MEDIA_TAB_AUDIO
        ? presentation->audio_tracks[at].label
        : presentation->track_menu_tab == PSP_UI_MEDIA_TAB_QUEUE
            ? queue_ended ? tilefinch_ui_text(at == 0 ? "X PLAY"
                : at == 1 && presentation->queue_position ? "Video" : "O Back")
            : at == 0 ? tilefinch_ui_text(presentation->queue_retry ? "Retry queue" : "O Cancel")
            : presentation->queue_titles[at - PSP_UI_MEDIA_QUEUE_CONTROL_ROWS]
        : presentation->track_menu_tab == PSP_UI_MEDIA_TAB_CHAPTERS ? presentation->chapters[at].title
        : presentation->track_menu_tab == PSP_UI_MEDIA_TAB_VIDEO
            ? media_video_label(media_video_choice(presentation, at))
        : (at == 0 ? tilefinch_ui_text("Off")
                   : presentation->subtitle_tracks[at - 1u].label);
    int label_x = box.x + 20;
    if (presentation->track_menu_tab == PSP_UI_MEDIA_TAB_CHAPTERS) {
        char time[24];
        media_format_time((uint64_t) presentation->chapters[at].seconds * 1000000u,
                          time, sizeof(time));
        psp_ui_draw_text(pixels, width, height, stride, label_x, y, time, 10,
                  PSP_THEME_TEXT_MUTED, 1);
        label_x += 62;
    } else if (presentation->track_menu_tab == PSP_UI_MEDIA_TAB_QUEUE
        && ((queue_ended && at == 1 && presentation->queue_position)
            || (!queue_ended && at >= PSP_UI_MEDIA_QUEUE_CONTROL_ROWS))) {
        char number[16];
        snprintf(number, sizeof(number), "%s%u.", queue_ended ? "L " : "",
            queue_ended ? (unsigned) presentation->queue_position
                : (unsigned) presentation->queue_position + at + 1u - PSP_UI_MEDIA_QUEUE_CONTROL_ROWS);
        psp_ui_draw_text(pixels, width, height, stride, label_x, y, number, 8, PSP_THEME_TEXT_MUTED, 1);
        label_x += queue_ended ? 58 : 42;
    }
    draw_media_row_text(
        pixels, width, height, stride, label_x, y,
        label, 42, box.x + box.width - 42,
        at == presentation->track_menu_selection
            ? PSP_THEME_TEXT : PSP_THEME_TEXT_MUTED,
        presentation->title_font);
    if (selected)
        psp_ui_draw_text(pixels, width, height, stride,
                  box.x + box.width - 30, y,
                  presentation->track_menu_tab == PSP_UI_MEDIA_TAB_QUEUE ? ">" : "X", 1,
                  PSP_THEME_ACCENT_HI, 1);
}

bool psp_ui_media_raster_menu_update(const PspUiMediaState *media,
    unsigned old_selection, bool old_automatic_next,
    uint16_t *pixels, int width, int height, int stride)
{
    if (media == NULL || media->presentation == NULL) return false;
    const PspUiMediaPresentation *p = media->presentation;
    if (p->track_menu_tab == PSP_UI_MEDIA_TAB_QUEUE)
        return psp_ui_media_raster_queue_update(media, old_selection,
            old_automatic_next, pixels, width, height, stride);
    if (p->track_menu_tab > PSP_UI_MEDIA_TAB_SUBTITLES || !p->track_menu_open || pixels == NULL
        || width < (int) PSP_UI_MEDIA_TRACK_MENU_WIDTH
        || height < (int) PSP_UI_MEDIA_TRACK_MENU_HEIGHT || stride < width
        || !psp_ui_media_chrome_ink_complete()) return false;
    unsigned count = media_menu_count(media, p->track_menu_tab);
    unsigned first = media_menu_first(p);
    unsigned old_first = old_selection > PSP_UI_MEDIA_TRACK_LIMIT
        ? old_selection - PSP_UI_MEDIA_TRACK_LIMIT : 0u;
    if (first != old_first || old_selection >= count
        || p->track_menu_selection >= count) return false;
    if (old_selection == p->track_menu_selection) return true;
    unsigned choices[2] = {old_selection, p->track_menu_selection};
    if (choices[0] > choices[1]) {
        unsigned swap = choices[0]; choices[0] = choices[1]; choices[1] = swap;
    }
    UiRect box = {0, 0, PSP_UI_MEDIA_TRACK_MENU_WIDTH, PSP_UI_MEDIA_TRACK_MENU_HEIGHT};
    /* Clear both before painting, then use global row order. Adjacent 17px
       highlight rectangles overlap by one pixel on the 16px row cadence. */
    psp_ui_mirror_axis = media_menu_mirror_axis(box);
    for (unsigned i = 0; i < 2; i++)
        psp_ui_fill_rect(pixels, width, height, stride,
            (UiRect){10, 41 + (int) (choices[i] - first) * 16,
                     box.width - 20, 17}, PSP_THEME_PANEL, 4);
    for (unsigned i = 0; i < 2; i++)
        draw_media_track_row(media, first, choices[i], pixels, width, height, stride, box);
    psp_ui_mirror_axis = 0;
    return true;
}

static void draw_media_track_menu_box(
    const PspUiMediaState *media, uint16_t *pixels,
    int width, int height, int stride, UiRect box)
{
    if (media == NULL || media->presentation == NULL
        || !media->presentation->track_menu_open) return;
    const PspUiMediaPresentation *presentation = media->presentation;
    /* The chooser remains visible over many moving video frames.
       Its surface is intentionally opaque so the 8888 bridge
       can clear and redraw it without narrowing the moving video pixels
       to RGB565 on every frame. */
    psp_ui_fill_rect(pixels, width, height, stride, box, PSP_THEME_PANEL, 4);
    int edges[MEDIA_MENU_TABS + 1u];
    unsigned columns = media_menu_columns(presentation);
    bool folded = media_menu_tab_edges(box, edges, columns);
    if (folded) {
        unsigned column = media_menu_tab_column(presentation->track_menu_tab);
        psp_ui_draw_fitted_ui_text(pixels, width, height, stride, box.x + 24, box.y + 12,
            tilefinch_ui_text(media_menu_tabs[column].label), box.x + box.width - 24,
            PSP_THEME_ACCENT_HI, 2, true);
        psp_ui_draw_text(pixels, width, height, stride, box.x + 8, box.y + 12, "<", 1,
            PSP_THEME_TEXT_MUTED, 2);
        psp_ui_draw_text(pixels, width, height, stride, box.x + box.width - 18, box.y + 12, ">", 1,
            PSP_THEME_TEXT_MUTED, 2);
    }
    for (unsigned column = 0; !folded && column < columns; column++) {
        unsigned tab = media_menu_tabs[column].tab;
        if (!media_menu_tab_shown(media, tab)) continue;
        psp_ui_draw_fitted_ui_text(pixels, width, height, stride, edges[column] + 4, box.y + 12,
            tilefinch_ui_text(media_menu_tabs[column].label), edges[column + 1u] - 4,
            presentation->track_menu_tab == tab
                ? PSP_THEME_ACCENT_HI : PSP_THEME_TEXT_MUTED, 2, true);
    }
    psp_ui_draw_panel_rule(pixels, width, height, stride, box, box.y + 35);
    /* The tabs keep their order (L and R step through them); the rows
       below mirror like any list panel. */
    psp_ui_mirror_axis = media_menu_mirror_axis(box);
    if (media_queue_upcoming(media)) {
        draw_media_queue_body(media, pixels, width, height, stride, box);
        psp_ui_mirror_axis = 0;
        return;
    }
    unsigned count = media_menu_count(media, presentation->track_menu_tab);
    unsigned first = media_menu_first(presentation);
    for (unsigned row = 0; row < PSP_UI_MEDIA_TRACK_LIMIT + 1u && first + row < count;
         row++)
        draw_media_track_row(media, first, first + row,
            pixels, width, height, stride, box);
    psp_ui_draw_fitted_ui_text(pixels, width, height, stride,
              box.x + 16, box.y + box.height - 17,
              presentation->track_menu_tab == PSP_UI_MEDIA_TAB_QUEUE && presentation->queue_failed && presentation->queue_error[0]
                ? presentation->queue_error
                : presentation->track_menu_tab == PSP_UI_MEDIA_TAB_QUEUE && presentation->queue_loading
                    ? tilefinch_ui_text("Loading...")
                    : ui_text_or_legacy("L/R TAB  X SELECT  O BACK",
                                        "L/R  X SELECT  O BACK"),
              box.x + box.width - (presentation->track_menu_tab == PSP_UI_MEDIA_TAB_CHAPTERS
                  || presentation->track_menu_tab == PSP_UI_MEDIA_TAB_QUEUE ? 62 : 16),
              PSP_THEME_TEXT_MUTED, 1, false);
    if (presentation->track_menu_tab == PSP_UI_MEDIA_TAB_CHAPTERS || presentation->track_menu_tab == PSP_UI_MEDIA_TAB_QUEUE) {
        char position[12];
        if (presentation->track_menu_tab == PSP_UI_MEDIA_TAB_QUEUE)
            snprintf(position, sizeof(position), "#%u", (unsigned) presentation->queue_position + 1u);
        else snprintf(position, sizeof(position), "%u/%u",
            (unsigned) presentation->track_menu_selection + 1u, count);
        psp_ui_draw_text_right_aligned(pixels, width, height, stride,
            box.x + box.width - 16, box.y + box.height - 17,
            position, 8, PSP_THEME_TEXT_MUTED, 1, false);
    }
    psp_ui_mirror_axis = 0;
}

static void draw_media_track_menu(
    const PspUiMediaState *media, uint16_t *pixels,
    int width, int height, int stride)
{
    draw_media_track_menu_box(
        media, pixels, width, height, stride,
        media_track_menu_rect(media, width, height));
}

void psp_ui_media_raster_track_menu(
    const PspUiMediaState *media, uint16_t *pixels,
    int width, int height, int stride)
{
    unsigned menu_height = psp_ui_media_track_menu_height(media);
    if (width < (int) PSP_UI_MEDIA_TRACK_MENU_WIDTH
        || height < (int) menu_height) return;
    draw_media_track_menu_box(
        media, pixels, width, height, stride,
        (UiRect) {0, 0, (int) PSP_UI_MEDIA_TRACK_MENU_WIDTH,
                  (int) menu_height});
}

void psp_ui_media_composite_controls(
    const PspUiMediaState *media, uint16_t *pixels,
    int width, int height, int stride)
{
    if (media == NULL || !media->visible || !media->controls_visible
        || media->failed || pixels == NULL
        || width <= 0 || height < UI_MEDIA_CONTROL_BAR_HEIGHT
        || stride < width) return;
    if (media->resolving) {
        if (media->seek_in_progress)
            draw_media_control_bar(media, pixels, width, height, stride);
        else
            draw_media_control_bar_ground(media, pixels, width, height, stride);
        return;
    }
    draw_media_control_bar(media, pixels, width, height, stride);
}

void psp_ui_media_composite_supervisor_565(
    const PspUiMediaState *media, uint16_t *pixels,
    int width, int height, int stride)
{
    if (media != NULL && media->visible && media->resolving
        && !media->seek_in_progress && pixels != NULL
        && width > 0 && height > 0 && stride >= width) {
        /* Fresh opens remain on the 565 loading stage until a picture exists.
           The supervisor owns presentation throughout asynchronous resolve;
           updating only the footer copied the original central "0%" forever.
           Rebuild on a clean stage, not already blended panel edges. The
           active 8888 path and picture-preserving seek path remain unchanged. */
        for (int y = 0; y < height; y++)
            memset(pixels + (size_t) y * (size_t) stride, 0,
                   (size_t) width * sizeof(*pixels));
        psp_ui_media_composite(media, pixels, width, height, stride);
        return;
    }
    psp_ui_media_composite_controls(media, pixels, width, height, stride);
}

bool psp_ui_media_overlay_paints(const PspUiMediaState *media)
{
    return media != NULL && media->visible
        && (media->controls_visible || media->audio_only || media->buffering
            || (media->presentation != NULL
                && media->presentation->subtitle_text[0] != '\0'));
}

void psp_ui_media_composite_layers(
    const PspUiMediaState *media, const PspUiMediaPreview *preview,
    uint16_t *pixels, int width, int height, int stride,
    bool include_track_menu, bool include_title)
{
    if (!psp_ui_media_overlay_paints(media) || pixels == NULL
        || width <= 0 || height <= 0 || stride < width) return;
    if (media->audio_only) {
        /* No picture underneath: the listening view owns the whole panel,
           title and control bars included, behind any panel or menu. */
        int ground_top = include_title ? 0 : UI_MEDIA_TITLE_BAR_HEIGHT;
        psp_ui_fill_rect(pixels, width, height, stride,
                  (UiRect) {0, ground_top, width, height - ground_top},
                  PSP_THEME_GROUND, 4);
    }
    if (!media->controls_visible && !media->audio_only) {
        if (media->buffering)
            draw_media_buffering(
                pixels, width, height, stride, width / 2, height / 2);
        draw_media_subtitle(media, pixels, width, height, stride);
        return;
    }
    bool track_menu_open = media->presentation != NULL
        && media->presentation->track_menu_open;
    if (track_menu_open) {
        if (include_track_menu)
            draw_media_track_menu(media, pixels, width, height, stride);
        return;
    }
    /* Overlay language: the theme's chrome ground, token text, accent
       scrubber and play glyph. All static chrome uses a stable opaque ground.
       Moving video behind an RGB565 blend visibly shimmers at glyph and shape
       edges on the physical panel. */
    uint16_t bar = PSP_THEME_CHROME_BAR;
    uint16_t panel = PSP_THEME_PANEL;
    uint16_t text = PSP_THEME_TEXT;
    uint16_t muted = PSP_THEME_TEXT_MUTED;
    uint16_t accent = PSP_THEME_ACCENT;
    if (include_title) {
        psp_ui_fill_rect(pixels, width, height, stride,
                  (UiRect) {0, 0, width, UI_MEDIA_TITLE_BAR_HEIGHT}, bar, 4);
        /* A title psp_ui_media_shown_title put in display order is already
           cut to these bounds, dots included: room for the painter's own
           dots keeps it from cutting the title's start a second time. */
        draw_media_title_text(media, pixels, width, height, stride, 14, 12,
                              width - 46, text, 2);
    }

    if (media->resolving || media->failed) {
        if (media->resolving) {
            /* A decoded frame may already own the 32-bit scanout during
               Priming. Paint the eventual bar's stable ground now so the
               loading-to-playing handoff changes controls, not 78 rows of
               moving picture. */
            if (media->seek_in_progress)
                draw_media_control_bar(
                    media, pixels, width, height, stride);
            else
                draw_media_control_bar_ground(
                    media, pixels, width, height, stride);
        }
        UiRect message = media->failed
            ? media_failed_panel_rect(media, width, height)
            : (UiRect) {width / 2 - 152, height / 2 - 41, 304, 82};
        psp_ui_draw_panel_shell(pixels, width, height, stride, message);
        char headline[PSP_UI_STATUS_CAPACITY];
        const char *reason = strchr(media->status, '\n');
        copy_string(headline, sizeof(headline),
                    media->resolving
                        ? media_status_text(media, media->status)
                        : media->status);
        const char *shown = NULL;
        if (reason != NULL) {
            /* A long headline was folded onto the second row when it was
               set (media_error_wrap); its key is the unfolded text. */
            headline[(size_t) (reason - media->status)] = ' ';
            shown = tilefinch_ui_text(headline);
            if (shown != headline) {
                reason = NULL;
            } else {
                headline[(size_t) (reason - media->status)] = '\0';
                reason++;
            }
        }
        if (shown == NULL || shown == headline)
            shown = tilefinch_ui_text(headline);
        /* The theme's text, as the page's failure panel: a fixed pink was
           near-invisible on the Daylight panel. The accent Retry marks it. */
        psp_ui_draw_fitted_ui_text(
            pixels, width, height, stride,
            message.x + 18, message.y + 17,
            shown, message.x + message.width - 18, text, 2, false);
        /* A details line may carry a short code for bug reports on its
           own line after the cause ("Check Wi-Fi, then press X to
           retry\nfetch failed"); the code is drawn small in the panel's
           bottom-right corner. */
        char cause[PSP_UI_STATUS_CAPACITY];
        const char *code = NULL;
        if (reason != NULL && strchr(reason, '\n') != NULL) {
            copy_string(cause, sizeof(cause), reason);
            char *split = strchr(cause, '\n');
            *split = '\0';
            code = reason + (split - cause) + 1;
            reason = cause;
        }
        if (reason != NULL) {
            /* A catalog details line (psp_media_raise_error's cause) is
               translated and fitted like the headline; engine text keeps
               its bounded English row. */
            const char *details = tilefinch_ui_text(reason);
            if (details != reason || code != NULL)
                psp_ui_draw_fitted_ui_text(
                    pixels, width, height, stride,
                    message.x + 18, message.y + 36,
                    details, message.x + message.width - 18,
                    muted, 2, false);
            else
                psp_ui_draw_text_with_font(
                    pixels, width, height, stride,
                    message.x + 18, message.y + 36,
                    reason, 34, message.x + message.width - 18,
                    muted, 2, NULL, false);
        }
        if (media->resolving) {
            int track_x = message.x + 18;
            int track_y = message.y + 50;
            int track_width = message.width - 74;
            psp_ui_fill_round_rect(
                pixels, width, height, stride,
                (UiRect) {track_x, track_y, track_width, 5}, 2,
                PSP_THEME_TEXT_FAINT, 4);
            unsigned progress = media->resolving_progress_per_mille > 1000u
                ? 1000u : media->resolving_progress_per_mille;
            int filled = (int) ((unsigned) track_width
                * progress / 1000u);
            if (filled > 0)
                psp_ui_fill_round_rect(
                    pixels, width, height, stride,
                    (UiRect) {track_x, track_y, filled, 5}, 2,
                    accent, 4);
            char percent[8];
            snprintf(percent, sizeof(percent), "%u%%",
                     progress / 10u);
            psp_ui_draw_text_right_aligned(
                pixels, width, height, stride,
                message.x + message.width - 16, message.y + 44,
                percent, 5, muted, 1, false);
            const char *parked = media->presentation == NULL ? NULL
                : psp_ui_media_parked_note(
                      (PspUiMediaAction) media->presentation->parked_action);
            if (parked != NULL)
                psp_ui_draw_fitted_ui_text(pixels, width, height, stride,
                    track_x, message.y + 66, tilefinch_ui_text(parked),
                    message.x + message.width - 18, text, 1, false);
            else if (!media->seek_in_progress)
                psp_ui_draw_fitted_ui_text(pixels, width, height, stride,
                    track_x, message.y + 66,
                    tilefinch_ui_text(media->presentation != NULL
                        && media->presentation->resolving_elapsed_ms
                               >= UI_MEDIA_SLOW_LOAD_MS
                        ? "Still loading \xe2\x80\x94 O to cancel"
                        : "O Cancel"),
                    message.x + message.width - 18, muted, 1, false);
        } else {
            psp_ui_draw_panel_rule(
                pixels, width, height, stride, message,
                message.y + 55);
            UiRect back = media_failed_back_rect(
                message, media->retry_unavailable);
            if (media->retry_unavailable) {
                /* Quarantine needs a restart, but an exhausted playlist
                   simply has no request left to retry. Do not suggest an
                   application restart for that terminal queue outcome. */
                if (!media->insecure_audio_blocked
                    && (media->presentation == NULL
                        || !media->presentation->queue_active
                        || !media->presentation->queue_terminal))
                    psp_ui_draw_fitted_ui_text(
                        pixels, width, height, stride,
                        message.x + 18, message.y + 63,
                        tilefinch_ui_text("Restart Tilefinch to use video"),
                        message.x + message.width - 18, muted, 2, false);
            } else {
                UiRect retry = media_failed_retry_rect(media, message);
                psp_ui_fill_round_rect(
                    pixels, width, height, stride, retry,
                    PSP_THEME_RADIUS_CHIP, accent, 4);
                /* The X button, then the shared catalog word. A word too
                   wide for the widest chip drops to compact text. */
                char label[TILEFINCH_UI_TRANSLATION_VALUE_BYTES + 4];
                media_retry_label(media, label, sizeof(label));
                int inner = retry.width - 2 * UI_MEDIA_FAILED_CHIP_PADDING;
                int scale = 2;
                int retry_width = psp_ui_chrome_text_width_bytes(
                    label, strlen(label), scale, true);
                if (retry_width > inner) {
                    scale = 1;
                    retry_width = psp_ui_chrome_text_width_bytes(
                        label, strlen(label), scale, true);
                }
                int left = retry.x + (retry.width - retry_width) / 2;
                if (left < retry.x + UI_MEDIA_FAILED_CHIP_PADDING)
                    left = retry.x + UI_MEDIA_FAILED_CHIP_PADDING;
                psp_ui_draw_fitted_ui_text(
                    pixels, width, height, stride, left,
                    retry.y + (retry.height - (scale == 2 ? 18 : 12)) / 2,
                    label, retry.x + retry.width
                        - UI_MEDIA_FAILED_CHIP_PADDING,
                    PSP_THEME_ON_ACCENT, scale, true);
            }
            psp_ui_fill_round_rect(
                pixels, width, height, stride, back,
                PSP_THEME_RADIUS_CHIP, PSP_THEME_SURFACE, 4);
            const char *back_label = tilefinch_ui_text(
                media_playlist_active(media) ? "O Cancel" : "O Back");
            int back_width = psp_ui_chrome_text_width_bytes(
                back_label, strlen(back_label), 2, true);
            psp_ui_draw_text_bold(
                pixels, width, height, stride,
                back.x + (back.width - back_width) / 2,
                back.y + (back.height - 18) / 2, back_label,
                TILEFINCH_UI_TRANSLATION_BYTES, text, 2);
            bool queue_recovery = media_playlist_active(media)
                && media->presentation->queue_next
                && !media->presentation->queue_failed;
            bool quality_recovery = !media->retry_unavailable
                && (media->audio_only_recovery_available
                    || media->lower_quality_recovery_available);
            /* The recovery shortcuts need the whole row for longer
               translations. When present, put the report code above the
               action chips, below the explanatory line. */
            int hint_inset = width < 360 && (queue_recovery || quality_recovery) ? 6 : 18;
            int hint_right = message.x + message.width - hint_inset;
            if (code != NULL && code[0] != '\0') {
                psp_ui_draw_text_right_aligned(
                    pixels, width, height, stride, hint_right,
                    message.y + (queue_recovery || quality_recovery ? 54 : 112),
                    code, 23, PSP_THEME_TEXT_FAINT, 1, false);
            }
            if (queue_recovery) {
                draw_media_button_hint(pixels, width, height, stride,
                    message.x + hint_inset, message.y + 112,
                    ui_text_or_legacy("R Skip   TRI Queue",
                                      "R Skip   Triangle Queue"),
                    hint_right, muted, 1);
            } else if (quality_recovery) {
                /* Named the way every other player hint names the buttons;
                   "Audio-only" is the catalog's shared word. */
                char audio[TILEFINCH_UI_TRANSLATION_VALUE_BYTES + 16];
                char recovery[sizeof(audio) + 24];
                const char *audio_pieces[] = {
                    UI_TRIANGLE_SYMBOL, " ", tilefinch_ui_text("Audio-only")};
                psp_ui_join_reading_order(audio, sizeof(audio),
                                          audio_pieces, 3u);
                const char *lower = "\xe2\x96\xa1 240p";
                if (!media->lower_quality_recovery_available)
                    snprintf(recovery, sizeof(recovery), "%s", audio);
                else if (!media->audio_only_recovery_available)
                    snprintf(recovery, sizeof(recovery), "%s", lower);
                else {
                    const char *both[] = {audio, "   ", lower};
                    psp_ui_join_reading_order(recovery, sizeof(recovery),
                                              both, 3u);
                }
                psp_ui_draw_fitted_ui_text(
                    pixels, width, height, stride,
                    message.x + hint_inset, message.y + 112, recovery,
                    hint_right, muted, 1, false);
            }
        }
        return;
    }

    if (media->seek_preview_active && preview != NULL
        && preview->pixels != NULL && preview->width > 0
        && preview->height > 0 && preview->stride >= preview->width) {
        int preview_width = 128;
        int preview_height = UI_MEDIA_PREVIEW_HEIGHT;
        int preview_left = 18;
        int preview_top = UI_MEDIA_PREVIEW_TOP;
        psp_ui_fill_round_rect(
            pixels, width, height, stride,
            (UiRect) {preview_left - UI_MEDIA_PREVIEW_PANEL_MARGIN,
                      preview_top - UI_MEDIA_PREVIEW_PANEL_MARGIN,
                      preview_width + 2 * UI_MEDIA_PREVIEW_PANEL_MARGIN,
                      preview_height + UI_MEDIA_PREVIEW_PANEL_EXTRA},
            PSP_THEME_RADIUS_PANEL, panel, 5);
        psp_ui_fill_rect(
            pixels, width, height, stride,
            (UiRect) {preview_left, preview_top,
                      preview_width, preview_height}, bar, 6);
        for (int y = 0; y < preview_height; y++) {
            int source_y = y * preview->height / preview_height;
            uint16_t *destination = pixels
                + (size_t) (preview_top + y) * stride + preview_left;
            const uint16_t *source = preview->pixels
                + (size_t) source_y * preview->stride;
            for (int x = 0; x < preview_width; x++)
                destination[x] =
                    source[x * preview->width / preview_width];
        }
        char target[24];
        media_format_time(
            media->seek_preview_time_us, target, sizeof(target));
        psp_ui_draw_text(pixels, width, height, stride,
                  preview_left + 6, preview_top + preview_height + 7,
                  target, 9, text, 2);
    }

    if (media->audio_only) {
        draw_media_audio_body(media, pixels, width, height, stride);
        draw_media_control_bar(media, pixels, width, height, stride);
        return;
    }
    int badge_center_y = media_badge_center_y(media, height);
    if (media->buffering)
        draw_media_buffering(
            pixels, width, height, stride, width / 2, badge_center_y);
    else
        draw_media_play_pause(pixels, width, height, stride,
                              width / 2, badge_center_y,
                              media->playing && !media->ended);

    draw_media_control_bar(media, pixels, width, height, stride);
    draw_media_subtitle(media, pixels, width, height, stride);
}

void psp_ui_media_composite_with_preview(
    const PspUiMediaState *media, const PspUiMediaPreview *preview,
    uint16_t *pixels, int width, int height, int stride)
{
    psp_ui_media_composite_layers(
        media, preview, pixels, width, height, stride, true, true);
}

void psp_ui_media_composite_without_track_menu(
    const PspUiMediaState *media, const PspUiMediaPreview *preview,
    uint16_t *pixels, int width, int height, int stride)
{
    psp_ui_media_composite_layers(
        media, preview, pixels, width, height, stride, false, true);
}

void psp_ui_media_composite(const PspUiMediaState *media, uint16_t *pixels,
                            int width, int height, int stride)
{
    psp_ui_media_composite_with_preview(
        media, NULL, pixels, width, height, stride);
}

size_t psp_ui_media_state_bytes(void)
{
    return sizeof(PspUiMediaState);
}

/* Media in the lab: the host media session (the interactive player, its
   route, seek preview and composition) and the page-media commands (the
   embed hop, check-page-media and record-page-media through the PSP's
   own fetch and demux path).
   Part of the interactive lab (src/interactive/interactive_internal.h). */

#include "interactive/interactive_internal.h"

#define INTERACTIVE_MEDIA_PREVIEW_WIDTH 128
#define INTERACTIVE_MEDIA_PREVIEW_HEIGHT 72

void interactive_media_init(InteractiveMediaSession *media,
                            bool route_enabled,
                            bool pace_real_time,
                            const FontFace *title_font)
{
    if (media == NULL) return;
    memset(media, 0, sizeof(*media));
    psp_ui_media_init(&media->ui);
    psp_ui_media_bind_presentation(
        &media->ui, &media->ui_presentation);
    psp_ui_media_set_title_font(&media->ui, title_font);
    media->route_enabled = route_enabled;
    media->pace_real_time = pace_real_time;
}

void interactive_media_print_status(const InteractiveMediaSession *media)
{
#ifdef TILEFINCH_HAVE_HOST_MEDIA
    HostMediaStats stats;
    if (media == NULL || media->player == NULL
        || !host_media_get_stats(media->player, &stats)) {
        puts("media status=unavailable");
        return;
    }
    printf("media status=%s source-kind=%s itag=%d resolver-bytes=%zu "
           "codec=%s audio=%s source=%dx%d output=%dx%d "
           "fps=%u/%u time-us=%llu duration-us=%llu frames=%zu "
           "dropped=%zu packets=%zu audio-streams=%zu audio-packets=%zu "
           "audio-samples=%llu/%llu audio-dropped=%llu audio-format=%u/%u "
           "audio-output=%s audio-time-us=%llu av-skew-us=%lld "
           "working-set=%zu live=%d\n",
           stats.ended ? "ended" : (stats.playing ? "playing" : "paused"),
           stats.source_kind, stats.resolved_itag, stats.resolver_bytes,
           stats.video_codec, stats.audio_codec,
           stats.source_width, stats.source_height,
           stats.output_width, stats.output_height,
           stats.frame_rate_numerator, stats.frame_rate_denominator,
           (unsigned long long) stats.current_time_us,
           (unsigned long long) stats.duration_us,
           stats.decoded_frames, stats.dropped_frames,
           stats.video_packets, stats.audio_streams, stats.audio_packets,
           (unsigned long long) stats.presented_audio_samples,
           (unsigned long long) stats.decoded_audio_samples,
           (unsigned long long) stats.dropped_audio_samples,
           stats.audio_sample_rate, stats.audio_channels,
           stats.audio_output_active ? "native" : "decode-only",
           (unsigned long long) stats.audio_time_us,
           (long long) stats.audio_video_skew_us,
           stats.working_set_bytes, stats.live ? 1 : 0);
#else
    (void) media;
    puts("media status=disabled");
#endif
}

static bool interactive_media_sync_ui(InteractiveMediaSession *media)
{
    if (media == NULL || media->player == NULL) return true;
#ifdef TILEFINCH_HAVE_HOST_MEDIA
    HostMediaStats stats;
    if (!host_media_get_stats(media->player, &stats)) return false;
    psp_ui_media_set(&media->ui, media->ui.visible,
                     stats.playing, stats.ended,
                     stats.current_time_us, stats.duration_us,
                     stats.title);
    /* As the PSP session does for a live stream: LIVE, no seek bar. */
    if (stats.live) {
        media->ui.live = true;
        media->ui.seek_enabled = false;
    }
#endif
    return true;
}

bool interactive_media_open(InteractiveMediaSession *media,
                            Budget *budget,
                            NavigationSession *navigation,
                            const char *source,
                            bool native_player,
                            char *error, size_t error_size)
{
    if (media == NULL || budget == NULL || navigation == NULL
        || source == NULL || source[0] == '\0') return false;
#ifdef TILEFINCH_HAVE_HOST_MEDIA
    HostMediaPlayer *player = host_media_create(
        budget, navigation->browser_session, source, 640, 360,
        media->pace_real_time, error, error_size);
    if (player == NULL
        || !(native_player
              ? host_media_attach_native_player(
                    player, navigation, error, error_size)
              : host_media_attach_first_video(
                    player, navigation, error, error_size))) {
        host_media_destroy(player);
        return false;
    }
    host_media_set_playing(player, false);
    media->player = player;
    media->budget = budget;
    media->native_player = native_player;
    media->open_failed = false;
    media->generation = navigation->page.instance_id;
    snprintf(media->source, sizeof(media->source), "%s", source);
    media->ui.visible = true;
    psp_ui_media_show_controls(&media->ui);
    return interactive_media_sync_ui(media);
#else
    (void) native_player;
    (void) error;
    (void) error_size;
    return false;
#endif
}

void interactive_media_destroy(InteractiveMediaSession *media)
{
    if (media == NULL) return;
    const FontFace *title_font = media->ui_presentation.title_font;
#ifdef TILEFINCH_HAVE_HOST_MEDIA
    host_media_destroy(media->player);
#endif
    media->player = NULL;
    if (media->budget != NULL && media->seek_preview_pixels != NULL)
        budget_free(media->budget, media->seek_preview_pixels);
    media->seek_preview_pixels = NULL;
    media->seek_preview_started = false;
    media->seek_preview_was_playing = false;
    media->source[0] = '\0';
    media->pending_open = false;
    media->open_failed = false;
    media->suspended_for_internal_view = false;
    media->dom_node_handle = 0;
    media->generation = 0;
    media->native_player = false;
    psp_ui_media_init(&media->ui);
    psp_ui_media_set_title_font(&media->ui, title_font);
}

bool interactive_media_sync_route(InteractiveMediaSession *media,
                                  Budget *budget,
                                  NavigationSession *navigation)
{
    if (media == NULL) return true;
    if (!media->route_enabled) {
        if (media->player != NULL && navigation != NULL
            && media->generation != navigation->page.instance_id) {
            interactive_media_destroy(media);
        }
        return true;
    }
    media->budget = budget;
    const NavigationEntry *entry = navigation_current(navigation);
    const char *url = entry == NULL ? NULL : entry->url;
    bool supported = youtube_watch_url_supported(url);
    if (!supported) {
        char current_id[YOUTUBE_VIDEO_ID_CAPACITY] = {0};
        char next_id[YOUTUBE_VIDEO_ID_CAPACITY] = {0};
        bool same_internal_video =
            youtube_watch_url_video_id(media->source, current_id)
            && youtube_watch_url_video_id(url, next_id)
            && strcmp(current_id, next_id) == 0;
        if (same_internal_video && media->player != NULL) {
#ifdef TILEFINCH_HAVE_HOST_MEDIA
            host_media_set_playing(media->player, false);
#endif
            media->suspended_for_internal_view = true;
            media->ui.visible = false;
            return true;
        }
        if (media->source[0] != '\0'
            && media->generation != navigation->page.instance_id) {
            interactive_media_destroy(media);
        }
        return true;
    }
#ifdef TILEFINCH_HAVE_HOST_MEDIA
    if (media->suspended_for_internal_view && media->player != NULL) {
        char current_id[YOUTUBE_VIDEO_ID_CAPACITY] = {0};
        char next_id[YOUTUBE_VIDEO_ID_CAPACITY] = {0};
        if (youtube_watch_url_video_id(media->source, current_id)
            && youtube_watch_url_video_id(url, next_id)
            && strcmp(current_id, next_id) == 0) {
            char error[256] = {0};
            if (!host_media_is_attached(media->player, navigation)
                && !host_media_reattach_native_player(
                    media->player, navigation,
                    error, sizeof(error))) {
                fprintf(stderr,
                        "native media reattachment failed: %s\n",
                        error[0] == '\0' ? "unknown error" : error);
                psp_ui_media_set_error(
                    &media->ui, error[0] == '\0'
                        ? "VIDEO RESTORE FAILED" : error);
                return true;
            }
            media->suspended_for_internal_view = false;
            media->generation = navigation->page.instance_id;
            media->ui.visible = true;
            psp_ui_media_show_controls(&media->ui);
            return interactive_media_sync_ui(media);
        }
    }
#endif
    if ((media->player != NULL || media->pending_open || media->open_failed)
        && media->generation == navigation->page.instance_id
        && strcmp(media->source, url) == 0) return true;
    interactive_media_destroy(media);
    media->pending_open = true;
    media->open_failed = false;
    media->native_player = true;
    media->generation = navigation->page.instance_id;
    snprintf(media->source, sizeof(media->source), "%s", url);
    psp_ui_media_set_resolving(&media->ui, "YouTube video");
    printf("native-media route=youtube state=resolving url=\"%s\"\n", url);
    return true;
}

static bool interactive_media_set_visible(InteractiveMediaSession *media,
                                          NavigationSession *navigation,
                                          bool visible)
{
    if (media == NULL || media->player == NULL) return false;
#ifdef TILEFINCH_HAVE_HOST_MEDIA
    char error[256] = {0};
    host_media_set_playing(media->player, visible && media->ui.playing);
    if (media->native_player
        && !host_media_set_native_player_visible(
               media->player, navigation, visible,
               error, sizeof(error))) {
        fprintf(stderr, "native media visibility failed: %s\n", error);
        return false;
    }
    media->ui.visible = visible;
    if (visible) psp_ui_media_show_controls(&media->ui);
    return interactive_media_sync_ui(media);
#else
    (void) navigation;
    (void) visible;
    return false;
#endif
}

static bool interactive_media_seek(InteractiveMediaSession *media,
                                   NavigationSession *navigation,
                                   TileCache *cache,
                                   uint64_t target_time_us)
{
    if (media == NULL || media->player == NULL) return false;
#ifdef TILEFINCH_HAVE_HOST_MEDIA
    char error[256] = {0};
    bool changed = false;
    if (!host_media_seek(
            media->player, navigation, target_time_us, &changed,
            error, sizeof(error))) {
        fprintf(stderr, "media seek failed: %s\n", error);
        return false;
    }
    if (changed) {
        tile_cache_invalidate_image_identity(
            cache, host_media_surface_identity(media->player, navigation));
        tile_cache_invalidate_rect(
            cache, 0, 0, 480, navigation->page.layout.height);
    }
    psp_ui_media_show_controls(&media->ui);
    return interactive_media_sync_ui(media);
#else
    (void) navigation;
    (void) cache;
    (void) target_time_us;
    return false;
#endif
}

static bool interactive_media_preview_seek(
    InteractiveMediaSession *media, NavigationSession *navigation,
    TileCache *cache, uint64_t target_time_us)
{
    if (media == NULL || media->player == NULL || media->budget == NULL)
        return false;
#ifdef TILEFINCH_HAVE_HOST_MEDIA
    if (media->seek_preview_pixels == NULL) {
        media->seek_preview_pixels = budget_calloc_category(
            media->budget, BUDGET_CATEGORY_RESOURCE,
            INTERACTIVE_MEDIA_PREVIEW_WIDTH
                * INTERACTIVE_MEDIA_PREVIEW_HEIGHT,
            sizeof(*media->seek_preview_pixels));
        if (media->seek_preview_pixels == NULL) {
            psp_ui_media_cancel_seek_preview(&media->ui);
            return false;
        }
    }
    if (!media->seek_preview_started) {
        media->seek_preview_was_playing = media->ui.playing;
        media->seek_preview_started = true;
        host_media_set_playing(media->player, false);
    }
    uint64_t original_time_us = media->ui.current_time_us;
    char error[256] = {0};
    bool changed = false;
    bool restored = false;
    bool sought_target = host_media_seek(
        media->player, navigation, target_time_us, &changed,
        error, sizeof(error));
    bool ok = sought_target
        && host_media_copy_current_frame_rgb565(
            media->player, navigation, media->seek_preview_pixels,
            INTERACTIVE_MEDIA_PREVIEW_WIDTH,
            INTERACTIVE_MEDIA_PREVIEW_HEIGHT,
            INTERACTIVE_MEDIA_PREVIEW_WIDTH);
    if (sought_target)
        restored = host_media_seek(
            media->player, navigation, original_time_us, &changed,
            error, sizeof(error));
    if (!ok || !restored) {
        fprintf(stderr, "media preview seek failed: %s\n",
                error[0] == '\0' ? "frame unavailable" : error);
        media->seek_preview_started = false;
        psp_ui_media_cancel_seek_preview(&media->ui);
        host_media_set_playing(
            media->player, media->seek_preview_was_playing);
        (void) interactive_media_sync_ui(media);
        return false;
    }
    if (changed) {
        tile_cache_invalidate_image_identity(
            cache, host_media_surface_identity(media->player, navigation));
        tile_cache_invalidate_rect(
            cache, 0, 0, 480, navigation->page.layout.height);
    }
    if (!interactive_media_sync_ui(media)) return false;
    psp_ui_media_set_seek_preview(&media->ui, target_time_us);
    return true;
#else
    (void) navigation;
    (void) cache;
    (void) target_time_us;
    return false;
#endif
}

static bool interactive_media_execute_intent(
    InteractiveMediaSession *media, NavigationSession *navigation,
    TileCache *cache, PspUiMediaIntent intent)
{
    if (media == NULL) return false;
    /* Retry is the one action that works without a player. */
    if (media->player == NULL && intent.action != PSP_UI_MEDIA_ACTION_RETRY)
        return false;
    switch (intent.action) {
        case PSP_UI_MEDIA_ACTION_RETRY:
#ifdef TILEFINCH_HAVE_HOST_MEDIA
            host_media_destroy(media->player);
#endif
            media->player = NULL;
            media->open_failed = false;
            media->pending_open = media->source[0] != '\0';
            if (media->pending_open)
                psp_ui_media_set_resolving(&media->ui, "YouTube video");
            return media->pending_open;
        case PSP_UI_MEDIA_ACTION_NONE:
            return true;
        case PSP_UI_MEDIA_ACTION_PLAY_PAUSE:
#ifdef TILEFINCH_HAVE_HOST_MEDIA
            host_media_set_playing(media->player, !media->ui.playing);
#endif
            return interactive_media_sync_ui(media);
        case PSP_UI_MEDIA_ACTION_PREVIEW_SEEK:
            return interactive_media_preview_seek(
                media, navigation, cache, intent.seek_time_us);
        case PSP_UI_MEDIA_ACTION_CANCEL_SEEK_PREVIEW:
#ifdef TILEFINCH_HAVE_HOST_MEDIA
            if (media->seek_preview_started)
                host_media_set_playing(
                    media->player, media->seek_preview_was_playing);
#endif
            media->seek_preview_started = false;
            return interactive_media_sync_ui(media);
        case PSP_UI_MEDIA_ACTION_SEEK:
        {
            bool resume = media->seek_preview_started
                && media->seek_preview_was_playing;
            media->seek_preview_started = false;
            bool sought = interactive_media_seek(
                media, navigation, cache, intent.seek_time_us);
#ifdef TILEFINCH_HAVE_HOST_MEDIA
            if (sought && resume) {
                host_media_set_playing(media->player, true);
                sought = interactive_media_sync_ui(media);
            }
#endif
            return sought;
        }
        /* The host player does not advertise the PSP GE rotation action. */
        case PSP_UI_MEDIA_ACTION_ROTATE:
        case PSP_UI_MEDIA_ACTION_AUDIO_ONLY:
        case PSP_UI_MEDIA_ACTION_LOWER_QUALITY:
        case PSP_UI_MEDIA_ACTION_SELECT_AUDIO_TRACK:
        case PSP_UI_MEDIA_ACTION_SELECT_SUBTITLE_TRACK:
        case PSP_UI_MEDIA_ACTION_SELECT_VIDEO:
            return true;
        case PSP_UI_MEDIA_ACTION_CLOSE:
            return interactive_media_set_visible(
                media, navigation, false);
        /* The host player has no playlist queue, so the queue actions are
           refused. Keep this switch exhaustive with no default, so a new
           action is a compiler warning here rather than a silent refusal. */
        case PSP_UI_MEDIA_ACTION_NEXT:
        case PSP_UI_MEDIA_ACTION_PREVIOUS:
        case PSP_UI_MEDIA_ACTION_AUTOMATIC_NEXT:
        case PSP_UI_MEDIA_ACTION_QUEUE_SELECT:
        case PSP_UI_MEDIA_ACTION_QUEUE_RETRY:
            return false;
    }
    return false;
}

bool interactive_media_button(InteractiveMediaSession *media,
                              NavigationSession *navigation,
                              TileCache *cache,
                              uint32_t button)
{
    if (media == NULL || !media->ui.visible) return false;
    PspUiInput input = {
        .pressed = button,
        .held = button,
        .analog_x = 128,
        .analog_y = 128
    };
    return interactive_media_execute_intent(
        media, navigation, cache,
        psp_ui_media_update(&media->ui, &input));
}

bool interactive_media_activate_at(InteractiveMediaSession *media,
                                   NavigationSession *navigation,
                                   TileCache *cache,
                                   int x, int y)
{
    if (media == NULL || !media->ui.visible) return false;
    return interactive_media_execute_intent(
        media, navigation, cache,
        psp_ui_media_activate_at(&media->ui, x, y, 480, 272));
}

bool interactive_media_advance(InteractiveMediaSession *media,
                               NavigationSession *navigation,
                               TileCache *cache,
                               unsigned elapsed_ms,
                               bool *frame_changed)
{
    if (frame_changed != NULL) *frame_changed = false;
    if (media == NULL) return true;
#ifdef TILEFINCH_HAVE_HOST_MEDIA
    ScriptMediaRequest dom_request;
    if (navigation->page.runtime != NULL
        && script_runtime_consume_media_request(
            navigation->page.runtime, &dom_request)) {
        char dom_error[256] = {0};
        if (media->player == NULL
            || strcmp(media->source, dom_request.source) != 0) {
            interactive_media_destroy(media);
            if (!interactive_media_open(
                    media, media->budget, navigation,
                    dom_request.source, false,
                    dom_error, sizeof(dom_error))) {
                (void) navigation_update_media_state(
                    navigation, dom_request.node_handle,
                    SCRIPT_MEDIA_STATE_ERROR, 0, 0);
                fprintf(stderr, "DOM media open failed: %s\n", dom_error);
                return true;
            }
        }
        media->dom_node_handle = dom_request.node_handle;
        if (dom_request.command == SCRIPT_MEDIA_COMMAND_SEEK) {
            (void) interactive_media_seek(
                media, navigation, cache,
                (uint64_t) (dom_request.value * 1000000.0));
        } else if (dom_request.command == SCRIPT_MEDIA_COMMAND_PAUSE
                   || dom_request.command == SCRIPT_MEDIA_COMMAND_LOAD) {
            host_media_set_playing(media->player, false);
        } else if (dom_request.command == SCRIPT_MEDIA_COMMAND_PLAY) {
            HostMediaStats stats;
            if (host_media_get_stats(media->player, &stats) && stats.ended
                && !interactive_media_seek(media, navigation, cache, 0)) {
                (void) navigation_update_media_state(navigation, dom_request.node_handle,
                    SCRIPT_MEDIA_STATE_ERROR, 0, 0);
                return true;
            }
            host_media_set_playing(media->player, true);
        }
        (void) interactive_media_sync_ui(media);
    }
    if (media->pending_open) {
        char open_error[256] = {0};
        char source[NAVIGATION_URL_LIMIT];
        snprintf(source, sizeof(source), "%s", media->source);
        media->pending_open = false;
        if (!interactive_media_open(
                media, media->budget, navigation,
                source, true, open_error, sizeof(open_error))) {
            media->open_failed = true;
            psp_ui_media_set_error(
                &media->ui, open_error[0] == '\0'
                    ? "VIDEO UNAVAILABLE" : open_error);
            fprintf(stderr,
                    "native media route unavailable url=\"%s\" error=\"%s\"\n",
                    source, open_error[0] == '\0'
                        ? "host backend disabled" : open_error);
            return true;
        }
        printf("native-media route=youtube state=ready url=\"%s\"\n",
               source);
        if (frame_changed != NULL) *frame_changed = true;
    }
    if (media->suspended_for_internal_view) return true;
    if (media->player == NULL) return true;
    char error[256] = {0};
    bool changed = false;
    if (!host_media_advance(
            media->player, navigation, elapsed_ms, &changed,
            error, sizeof(error))) {
        fprintf(stderr, "media advance failed: %s\n", error);
        if (media->dom_node_handle != 0 && navigation->page.runtime != NULL)
            (void) navigation_update_media_state(
                navigation, media->dom_node_handle, SCRIPT_MEDIA_STATE_ERROR, 0, 0);
        psp_ui_media_set_error(
            &media->ui, error[0] == '\0' ? "PLAYBACK FAILED" : error);
        return true;
    }
    if (changed) {
        tile_cache_invalidate_image_identity(
            cache, host_media_surface_identity(media->player, navigation));
        tile_cache_invalidate_rect(
            cache, 0, 0, 480, navigation->page.layout.height);
    }
    psp_ui_media_tick(&media->ui, elapsed_ms);
    if (!interactive_media_sync_ui(media)) return false;
    HostMediaStats progress_stats;
    if (host_media_get_stats(media->player, &progress_stats)) {
        if (progress_stats.playing
            && progress_stats.decoded_frames == media->last_decoded_frames) {
            media->no_frame_ms =
                elapsed_ms > UINT_MAX - media->no_frame_ms
                    ? UINT_MAX : media->no_frame_ms + elapsed_ms;
        } else {
            media->no_frame_ms = 0;
        }
        media->last_decoded_frames = progress_stats.decoded_frames;
        psp_ui_media_set_buffering(
            &media->ui,
            progress_stats.playing && media->no_frame_ms >= 750u,
            progress_stats.current_time_us);
    }
    if (media->dom_node_handle != 0
        && navigation->page.runtime != NULL) {
        HostMediaStats stats;
        if (host_media_get_stats(media->player, &stats)) {
            ScriptMediaState state = stats.ended
                ? SCRIPT_MEDIA_STATE_ENDED
                : (stats.playing ? SCRIPT_MEDIA_STATE_PLAYING
                                 : SCRIPT_MEDIA_STATE_PAUSED);
            (void) navigation_update_media_state(
                navigation, media->dom_node_handle, state,
                (double) stats.current_time_us / 1000000.0,
                (double) stats.duration_us / 1000000.0);
        }
    }
    if (frame_changed != NULL) *frame_changed = changed;
    return true;
#else
    (void) navigation;
    (void) cache;
    (void) elapsed_ms;
    /* A build without the optional host decoder still has a valid inactive
       media session. Runtime ticks must remain a no-op success so ordinary
       scripted pages do not fail merely because video support was omitted. */
    return true;
#endif
}

void interactive_media_composite(const InteractiveMediaSession *media,
                                 const NavigationSession *navigation,
                                 uint16_t *frame,
                                 int width, int height, int stride)
{
    if (media == NULL) return;
#ifdef TILEFINCH_HAVE_HOST_MEDIA
    if (media->native_player && media->ui.visible && media->player != NULL
        && host_media_is_attached(media->player, navigation)
        && frame != NULL && stride >= width) {
        HostMediaStats stats;
        PspMediaPresentPlan plan;
        if (host_media_get_stats(media->player, &stats)
            && psp_media_present_plan(&plan, stats.output_width,
                stats.output_height, stats.output_width, width, height)) {
            /* Native playback replaces the page on hardware. Do not let
               author CSS, clipping or retained page tiles hide its picture
               in the host qualification path. Use the shared fit geometry. */
            for (int y = 0; y < height; y++)
                memset(frame + (size_t) y * stride, 0,
                       (size_t) width * sizeof(*frame));
            (void) host_media_copy_current_frame_rgb565(media->player,
                navigation,
                frame + (size_t) plan.video.y * stride + plan.video.x,
                plan.video.width, plan.video.height, stride);
        }
    }
#endif
    PspUiMediaPreview preview = {
        .pixels = media->seek_preview_pixels,
        .width = INTERACTIVE_MEDIA_PREVIEW_WIDTH,
        .height = INTERACTIVE_MEDIA_PREVIEW_HEIGHT,
        .stride = INTERACTIVE_MEDIA_PREVIEW_WIDTH
    };
    psp_ui_media_composite_with_preview(
        &media->ui,
        media->ui.seek_preview_active ? &preview : NULL,
        frame, width, height, stride);
}

/* The embed hop as the PSP frontend drives it (psp_app_embed_hop_tick):
   Play's player-page navigation, then one poll per pump turn. The lab
   reports the time from Play to the stream address and opens the host
   player at once. */
static uint64_t lab_embed_hop_started_us;
/* The PSP frontend's toast (psp_app_embed_hop_tick). */
#define EMBED_HOP_NOTHING_PLAYABLE "NO PLAYABLE VIDEO FOUND"
#define EMBED_HOP_UNAVAILABLE "STREAM OFFLINE OR NOT AVAILABLE"

/* Page media through the PSP's own fetch and demux path
   (src/media_replay_check.c) instead of the host player:
   check-page-media under --replay-http-response-keyed proves a recording
   holds every request the device will make; record-page-media under
   --capture-http records exactly those requests, bounded by seconds of
   video and a byte ceiling. Either one follows an embed hop first. */
typedef enum {
    LAB_PAGE_MEDIA_PLAY = 0,
    LAB_PAGE_MEDIA_CHECK,
    LAB_PAGE_MEDIA_RECORD
} LabPageMediaMode;

static struct {
    LabPageMediaMode mode;
    unsigned seconds;
    unsigned maximum_mib;
    /* check only: after reading to `seconds`, seek an HLS stream here
       (UINT64_MAX: no seek). */
    uint64_t seek_us;
    /* Media bytes recorded so far across the candidates one record walks;
       MAX-MB bounds their sum. */
    uint64_t recorded_bytes;
} lab_page_media;

#ifdef TILEFINCH_HAVE_MEDIA_REPLAY_CHECK
static const char *lab_page_media_decoder_name(MediaReplayDecoder decoder)
{
    return decoder == MEDIA_REPLAY_DECODER_FIRMWARE ? "firmware"
        : decoder == MEDIA_REPLAY_DECODER_SOFTWARE ? "software"
        : decoder == MEDIA_REPLAY_DECODER_REFUSED ? "refused" : "unknown";
}

/* One candidate through the check (and, for HLS, its software-bound
   rendition). True when the PSP would play it; *refused says the PSP would
   move on to the page's next candidate (media_candidate_refused, or a
   decoder refusal of the delivered stream). *unknown (recording only): a
   recorded progressive file whose decoder verdict could not be taken, so
   the walk records the next candidate too. */
static bool lab_page_media_check_one(const LabCommandContext *context,
                                     const char *url, unsigned ordinal,
                                     size_t total, bool *refused,
                                     bool *unknown)
{
    *unknown = false;
    NavigationSession *navigation = context->navigation;
    const char *document_url = navigation->page.document_url;
    bool recording = lab_page_media.mode == LAB_PAGE_MEDIA_RECORD;
    /* The page's budget, as on the device (the shared transport also
       requires it). */
    Budget *check_budget = context->budget;
    uint64_t started_us = tilefinch_platform_monotonic_time_us();
    MediaReplayCheckReport report;
    uint64_t limit_bytes =
        (uint64_t) lab_page_media.maximum_mib * 1024u * 1024u;
    if (recording) {
        /* A walk records each refused candidate the device also fetches;
           every one draws on the same ceiling. */
        if (lab_page_media.recorded_bytes >= limit_bytes) {
            printf("loop-page-media-check status=failed mode=record "
                   "candidate=%u/%zu error=\"media byte ceiling reached\"\n",
                   ordinal, total);
            *refused = false;
            return false;
        }
        limit_bytes -= lab_page_media.recorded_bytes;
        (void) fetch_trace_media_capture(true, limit_bytes);
    }
    bool seeking = !recording && lab_page_media.seek_us != UINT64_MAX;
    bool ok = seeking
        ? media_replay_check_seek(
              check_budget, navigation->browser_session, url, document_url,
              PSP_MEDIA_HLS_BOUND_FIRMWARE,
              (uint64_t) lab_page_media.seconds * UINT64_C(1000000),
              lab_page_media.seek_us, &report)
        : media_replay_check(
              check_budget, navigation->browser_session, url, document_url,
              PSP_MEDIA_HLS_BOUND_FIRMWARE,
              (uint64_t) lab_page_media.seconds * UINT64_C(1000000),
              recording ? limit_bytes : 0, &report);
    /* A device that finds the firmware refusing the selected variant
       reselects at the software bound: hold that rendition too, when the
       master has one. Either bound playing is enough: the firmware variant
       plays first and the software one is only a fallback. */
    MediaReplayCheckReport software = {0};
    bool software_ran = report.hls;
    bool software_ok = software_ran && (seeking
        ? media_replay_check_seek(
              check_budget, navigation->browser_session, url, document_url,
              PSP_MEDIA_HLS_BOUND_SOFTWARE,
              (uint64_t) lab_page_media.seconds * UINT64_C(1000000),
              lab_page_media.seek_us, &software)
        : media_replay_check(
              check_budget, navigation->browser_session, url, document_url,
              PSP_MEDIA_HLS_BOUND_SOFTWARE,
              (uint64_t) lab_page_media.seconds * UINT64_C(1000000),
              recording ? limit_bytes : 0, &software));
    bool firmware_plays = ok && report.decoder != MEDIA_REPLAY_DECODER_REFUSED;
    bool software_plays = software_ok
        && software.decoder != MEDIA_REPLAY_DECODER_REFUSED;
    bool playable = firmware_plays || software_plays;
    /* A refused progressive file has no smaller form. */
    bool decoder_refused = !playable
        && (report.decoder == MEDIA_REPLAY_DECODER_REFUSED
            || (software_ok
                && software.decoder == MEDIA_REPLAY_DECODER_REFUSED));
    *refused = decoder_refused
        || (!playable && media_candidate_refused(report.error));
    *unknown = recording && playable && !report.hls
        && report.decoder == MEDIA_REPLAY_DECODER_UNKNOWN;
    uint64_t captured = recording ? fetch_trace_media_captured_bytes() : 0;
    /* HLS is captured through the lane; a progressive file is one Range
       response outside it. */
    if (recording)
        lab_page_media.recorded_bytes +=
            captured + (report.hls ? 0u : report.payload_bytes);
    printf("loop-page-media-check status=%s mode=%s ms=%llu hls=%d "
           "opened=%d ended=%d video=%.2fs samples=%u/%u segments=%zu "
           "size=%ux%u length=%llu payload=%llu captured=%llu "
           "software-bound=%s software-video=%.2fs candidate=%u/%zu "
           "decoder=%s profile=%u level=%u url=\"%.200s\" "
           "error=\"%s%s%s%s%s\"\n",
           playable ? "ok" : "failed",
           recording ? "record" : "check",
           (unsigned long long)
               ((tilefinch_platform_monotonic_time_us() - started_us) / 1000u),
           report.hls ? 1 : 0, report.opened ? 1 : 0, report.ended ? 1 : 0,
           (double) report.video_until_us / 1e6, report.video_samples,
           report.audio_samples, report.hls_segments, report.width,
           report.height, (unsigned long long) report.content_length,
           (unsigned long long) report.payload_bytes,
           (unsigned long long) captured,
           !software_ran ? "n/a" : software_plays ? "ok" : "failed",
           (double) software.video_until_us / 1e6, ordinal, total,
           lab_page_media_decoder_name(report.decoder), report.profile_idc,
           report.level_idc, url, report.error,
           software.error[0] == '\0' ? "" : " software: ", software.error,
           report.decoder_refusal[0] == '\0' ? "" : " decoder: ",
           report.decoder_refusal);
    if (report.seek_ran || software.seek_ran)
        printf("loop-page-media-seek status=%s duration=%.2fs "
               "target=%.2fs landed=%.2fs video=%.2fs audio=%.2fs "
               "audio-dropped=%u software-landed=%.2fs "
               "software-video=%.2fs software-audio=%.2fs\n",
               report.seek_ok && (!software_ran || software.seek_ok)
                   ? "ok" : "failed",
               (double) report.duration_us / 1e6,
               (double) lab_page_media.seek_us / 1e6,
               (double) report.seek_actual_us / 1e6,
               (double) report.seek_video_us / 1e6,
               (double) report.seek_audio_us / 1e6,
               report.seek_audio_dropped,
               (double) software.seek_actual_us / 1e6,
               (double) software.seek_video_us / 1e6,
               (double) software.seek_audio_us / 1e6);
    return playable;
}
#endif

/* The page's candidates in the PSP's order (psp_media_open_page_candidates
   and psp_media_retry_page_candidate): the action's URL, then each packed
   alternate while the previous one was refused. */
static bool lab_page_media_route(const LabCommandContext *context,
                                 const char *url, const char *alternates,
                                 size_t alternates_length)
{
    LabPageMediaMode mode = lab_page_media.mode;
#ifdef TILEFINCH_HAVE_MEDIA_REPLAY_CHECK
    bool recording = mode == LAB_PAGE_MEDIA_RECORD;
    if (recording
        && !fetch_trace_media_capture(
               true, (uint64_t) lab_page_media.maximum_mib * 1024u * 1024u)) {
        lab_page_media.mode = LAB_PAGE_MEDIA_PLAY;
        printf("loop-page-media-check status=failed mode=record "
               "error=\"record-page-media needs --capture-http\"\n");
        (void) fetch_trace_media_capture(false, 0);
        return false;
    }
    if (alternates == NULL
        || alternates_length > MEDIA_CANDIDATE_PACKED_CAPACITY)
        alternates_length = 0;
    size_t total = 1u + media_candidates_count(alternates, alternates_length);
    lab_page_media.recorded_bytes = 0;
    size_t cursor = 0;
    unsigned ordinal = 1, chosen = 0;
    bool refused = false, unknown = false;
    if (lab_page_media_check_one(context, url, ordinal, total, &refused,
                                 &unknown)) chosen = ordinal;
    /* Recording also goes past a chosen file whose verdict it could not
       take: the device may refuse it, and then plays the next candidate. */
    for (const char *next; ((chosen == 0 && refused) || unknown)
                           && (next = media_candidates_next(
                                   alternates, alternates_length, &cursor,
                                   NULL)) != NULL;) {
        ordinal++;
        printf("loop-page-media-check candidate action=next ordinal=%u%s\n",
               ordinal, chosen != 0 ? " reason=unknown-verdict" : "");
        bool played = lab_page_media_check_one(context, next, ordinal, total,
                                               &refused, &unknown);
        if (played && chosen == 0) chosen = ordinal;
    }
    bool ok = chosen != 0;
    if (ok) {
        printf("loop-page-media-check chosen=%u of=%zu\n", chosen, total);
    } else {
        printf("loop-page-media-check chosen=none of=%zu exhausted=%d\n",
               total, refused && ordinal == total ? 1 : 0);
    }
    if (recording) (void) fetch_trace_media_capture(false, 0);
    lab_page_media.mode = LAB_PAGE_MEDIA_PLAY;
    interactive_print_http_replay_ledger();
    return ok;
#else
    lab_page_media.mode = LAB_PAGE_MEDIA_PLAY;
    (void) context;
    (void) url;
    (void) alternates;
    (void) alternates_length;
    printf("loop-page-media-check status=failed mode=%s "
           "error=\"not built into this lab\"\n",
           mode == LAB_PAGE_MEDIA_RECORD ? "record" : "check");
    return false;
#endif
}

bool interactive_embed_hop_begin(const LabCommandContext *context,
                                 ControllerAction *action)
{
    lab_embed_hop_started_us = tilefinch_platform_monotonic_time_us();
    printf("loop-embed-hop status=started url=\"%s\"\n", action->url);
    return browser_engine_execute_action(
        context->engine, action, 4 * MIB, 30000);
}

bool interactive_embed_hop_step(const LabCommandContext *context,
                                const char *user_css)
{
    BrowserEngine *engine = context->engine;
    if (!browser_engine_embed_hop_active(engine)) return true;
    ControllerAction *action = &context->scratch->action;
    BrowserEmbedHopStatus status = browser_engine_embed_hop_poll(
        engine, action);
    uint64_t elapsed_ms = (tilefinch_platform_monotonic_time_us()
                           - lab_embed_hop_started_us) / 1000u;
    if (status == BROWSER_EMBED_HOP_READY) {
        printf("loop-embed-hop status=ready ms=%llu current=%zu peak=%zu "
               "kind=%d url=\"%.200s\"\n", (unsigned long long) elapsed_ms,
               context->budget->current, context->budget->peak,
               (int) action->media_kind, action->url);
        size_t cursor = 0;
        MediaDiscoveryKind kind = MEDIA_DISCOVERY_NONE;
        for (const char *next; (next = media_candidates_next(
                 action->body, action->body_length, &cursor, &kind))
                 != NULL;)
            printf("loop-embed-hop candidate kind=%d url=\"%.200s\"\n",
                   (int) kind, next);
        if (lab_page_media.mode != LAB_PAGE_MEDIA_PLAY) {
            /* Stay on the player page: going Back would load (and record)
               the original page a second time. */
            bool routed = lab_page_media_route(
                context, action->url, action->body, action->body_length);
            (void) browser_engine_embed_hop_take_return(engine);
            return routed;
        }
        char media_error[256] = {0};
        interactive_media_destroy(context->media);
        bool opened = context->media != NULL && interactive_media_open(
            context->media, context->budget, context->navigation,
            action->url, true, media_error, sizeof(media_error));
#ifdef TILEFINCH_HAVE_HOST_MEDIA
        if (opened) host_media_set_playing(context->media->player, true);
#endif
        printf("loop-embed-hop status=%s error=\"%s\"\n",
               opened ? "opened" : "open-failed", media_error);
        /* An offline stream ends the hop as the timeout does. */
        if (!opened && browser_engine_embed_hop_take_unavailable(
                           engine, media_error)) {
            printf("loop-embed-hop status=unavailable message=\"%s\"\n",
                   EMBED_HOP_UNAVAILABLE);
            interactive_media_destroy(context->media);
            return interactive_loop_history(engine, context->navigation,
                                            context->controller, false, user_css);
        }
    } else if (status == BROWSER_EMBED_HOP_TIMED_OUT) {
        printf("loop-embed-hop status=timed-out ms=%llu peak=%zu "
               "message=\"%s\"\n", (unsigned long long) elapsed_ms,
               context->budget->peak, EMBED_HOP_NOTHING_PLAYABLE);
        return interactive_loop_history(engine, context->navigation,
                                        context->controller, false, user_css);
    } else if (status == BROWSER_EMBED_HOP_PLAYING
               && (context->media == NULL || !context->media->ui.visible)
               && browser_engine_embed_hop_take_return(engine)) {
        printf("loop-embed-hop status=returned\n");
        return interactive_loop_history(engine, context->navigation,
                                        context->controller, false, user_css);
    }
    return true;
}

void interactive_report_media_protected(void)
{
    printf("loop-page-media blocked=\"%s\" detail=\"%s\"\n",
           media_failure_headline(MEDIA_FAILURE_COPY_PROTECTED),
           media_failure_detail_text(MEDIA_FAILURE_DETAIL_DRM));
}

/* Media commands: the page's media element and the interactive player. False when LINE is not one of them
   (or lacks its required argument), so the loop's ladder goes on. */
bool interactive_cmd_media(const LabCommandContext *context,
                           const char *line, char *argument,
                           bool *changed, bool *reset_cache, bool *ok,
                           size_t *frame_number)
{
    BrowserEngine *engine = context->engine;
    Budget *budget = context->budget;
    NavigationSession *navigation = context->navigation;
    BrowserController *controller = context->controller;
    TileCache *cache = context->cache;
    InteractiveMediaSession *media = context->media;
    InteractiveCommandScratch *scratch = context->scratch;
    const char *output_dir = context->output_dir;
    bool capture_frames = context->capture_frames;
    bool pace_real_time = context->pace_real_time;
    VisualEvidenceFrames *visual_frames = context->visual_frames;
    bool route = strcmp(line, "check-page-media") == 0
        || strcmp(line, "record-page-media") == 0;
    if (route || strcmp(line, "play-page-media") == 0) {
        lab_page_media.mode = !route ? LAB_PAGE_MEDIA_PLAY
            : line[0] == 'c' ? LAB_PAGE_MEDIA_CHECK : LAB_PAGE_MEDIA_RECORD;
        lab_page_media.seconds = 60u;
        lab_page_media.maximum_mib = 30u;
        lab_page_media.seek_us = UINT64_MAX;
        const char *seek = route && argument != NULL
            ? strstr(argument, "seek=") : NULL;
        if (seek != NULL) {
            lab_page_media.seek_us =
                strtoull(seek + 5, NULL, 10) * UINT64_C(1000000);
            /* The plain arguments end where seek= begins. */
            if (seek == argument) argument = NULL;
        }
        /* "focused": the action Cross builds on the focused element (the
           declared media card, an author video), not the page's. */
        bool focused = route && argument != NULL
            && strncmp(argument, "focused", 7u) == 0
            && (argument[7] == '\0' || argument[7] == ' ');
        if (focused) argument += 7;
        if (route && argument != NULL && argument[0] != '\0') {
            char *end = NULL;
            unsigned long seconds = strtoul(argument, &end, 10);
            if (seconds != 0 && seconds <= 3600u)
                lab_page_media.seconds = (unsigned) seconds;
            unsigned long mib = end == NULL ? 0 : strtoul(end, NULL, 10);
            if (mib != 0 && mib <= 1024u)
                lab_page_media.maximum_mib = (unsigned) mib;
        }
        memset(&scratch->action, 0, sizeof(scratch->action));
        *ok = focused
            ? browser_engine_activate(context->engine, &scratch->action)
              && (scratch->action.type == CONTROLLER_ACTION_MEDIA
                  || scratch->action.embed_hop)
            : controller_build_document_media_action(
                  controller, &scratch->action);
        if (focused)
            printf("loop-page-media-focused found=%s url=\"%s\"%s\n",
                   *ok ? "yes" : "no", *ok ? scratch->action.url : "",
                   *ok && scratch->action.embed_hop ? " hop=yes" : "");
        if (*ok && scratch->action.media_kind == MEDIA_DISCOVERY_DRM) {
            interactive_report_media_protected();
        } else if (*ok && scratch->action.embed_hop) {
            *ok = interactive_embed_hop_begin(context, &scratch->action);
        } else if (*ok && route) {
            *ok = lab_page_media_route(
                context, scratch->action.url, scratch->action.body,
                scratch->action.body_length);
            *changed = false;
            return true;
        } else if (*ok) {
            char media_error[256] = {0};
            interactive_media_destroy(media);
            *ok = media != NULL && interactive_media_open(
                media, budget, navigation, scratch->action.url, true,
                media_error, sizeof(media_error));
#ifdef TILEFINCH_HAVE_HOST_MEDIA
            if (*ok) host_media_set_playing(media->player, true);
#endif
            if (!*ok) fprintf(stderr, "page media open failed: %s\n", media_error);
        }
        *reset_cache = *ok;
    } else if (strcmp(line, "media-status") == 0) {
        interactive_media_print_status(media);
        *changed = false;
    } else if (strcmp(line, "media-play") == 0) {
        if (media == NULL || media->player == NULL) *ok = false;
#ifdef TILEFINCH_HAVE_HOST_MEDIA
        else {
            host_media_set_playing(media->player, true);
            *ok = interactive_media_sync_ui(media);
        }
#endif
    } else if (strcmp(line, "media-pause") == 0) {
        if (media == NULL || media->player == NULL) *ok = false;
#ifdef TILEFINCH_HAVE_HOST_MEDIA
        else {
            host_media_set_playing(media->player, false);
            *ok = interactive_media_sync_ui(media);
        }
#endif
    } else if (strcmp(line, "media-seek") == 0
               && argument != NULL) {
        char *end = NULL;
        double seconds = strtod(argument, &end);
        *ok = end != argument && end != NULL && *end == '\0'
            && seconds >= 0.0 && seconds <= 86400.0
            && interactive_media_seek(
                   media, navigation, cache,
                   (uint64_t) (seconds * 1000000.0));
    } else if (strcmp(line, "media-open") == 0) {
        *ok = interactive_media_set_visible(
            media, navigation, true);
    } else if (strcmp(line, "media-close") == 0) {
        *ok = interactive_media_set_visible(
            media, navigation, false);
    } else if (strcmp(line, "media-run") == 0) {
        unsigned count = 300, milliseconds = 67;
        if (argument != NULL) {
            char *end = NULL;
            count = (unsigned) strtoul(argument, &end, 10);
            if (end != NULL && *end != '\0') {
                milliseconds = (unsigned) strtoul(end, NULL, 10);
            }
        }
        if (count > 10000) count = 10000;
        *ok = media != NULL && media->player != NULL
            && milliseconds != 0;
        size_t first_media_frame = *frame_number;
        uint64_t media_last_ns = tilefinch_platform_monotonic_time_ns();
        for (unsigned i = 0; *ok && i < count; i++) {
            if (pace_real_time) {
                struct timespec delay = {
                    .tv_sec = (time_t) (milliseconds / 1000u),
                    .tv_nsec = (long) (
                        (milliseconds % 1000u) * 1000000u)
                };
                nanosleep(&delay, NULL);
            }
            unsigned advance_ms = milliseconds;
            if (pace_real_time) {
                uint64_t now_ns = tilefinch_platform_monotonic_time_ns();
                uint64_t elapsed_ns = now_ns >= media_last_ns
                    ? now_ns - media_last_ns : 0;
                uint64_t measured_ms =
                    (elapsed_ns + UINT64_C(500000)) / UINT64_C(1000000);
                if (measured_ms == 0) measured_ms = 1;
                if (measured_ms > 1000) measured_ms = 1000;
                advance_ms = (unsigned) measured_ms;
                media_last_ns = now_ns;
            }
            bool media_changed = false;
            *ok = browser_engine_advance_runtime(
                     engine, advance_ms, 8, NULL)
                 && interactive_media_advance(
                     media, navigation, cache, advance_ms,
                     &media_changed);
            if (!*ok) break;
            if (!media_changed) {
#ifdef TILEFINCH_HAVE_HOST_MEDIA
                HostMediaStats media_stats;
                if (host_media_get_stats(media->player, &media_stats)
                    && media_stats.ended) break;
#endif
                continue;
            }
            snprintf(scratch->path, sizeof(scratch->path),
                     "%s/frame-%04zu.ppm", output_dir, *frame_number);
            if (!interactive_loop_render(
                    engine, cache, navigation, controller, media,
                    capture_frames ? scratch->path : NULL, NULL)
                || !interactive_visual_evidence_record_frame(
                    visual_frames, navigation)) {
                *ok = false;
                break;
            }
            (*frame_number)++;
        }
        printf("media-run captured=%zu tick-ms=%u\n",
               *frame_number - first_media_frame, milliseconds);
        interactive_media_print_status(media);
        *changed = false;
    } else {
        return false;
    }
    return true;
}

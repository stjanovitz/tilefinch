/* Application-only integration. Not compiled into the installed library. */
#include "tilefinch/youtube_adapter.h"
#include <stdio.h>
#include "media_access_internal.h"

void youtube_default_track_preferences(
    const TilefinchSettings *profile, const char *system_language,
    YoutubeTrackPreferences *preferences)
{
    if (preferences == NULL) return;
    *preferences = (YoutubeTrackPreferences) {0};
    BrowserVideoLanguage language = tilefinch_settings_video_language(profile);
    preferences->prefer_original_audio =
        language == BROWSER_VIDEO_LANGUAGE_ORIGINAL;
    const char *tag = tilefinch_settings_video_language_tag(
        language, system_language);
    if (tag == NULL)
        tag = tilefinch_settings_video_language_tag(
            BROWSER_VIDEO_LANGUAGE_SYSTEM, system_language);
    snprintf(preferences->audio_language,
             sizeof(preferences->audio_language), "%s",
             tag == NULL ? "en" : tag);
    BrowserSubtitleLanguage subtitle =
        tilefinch_settings_subtitle_language(profile);
    preferences->caption_same_as_audio =
        subtitle == BROWSER_SUBTITLE_LANGUAGE_SAME_AS_AUDIO;
    const char *caption_tag = tilefinch_settings_subtitle_language_tag(
        subtitle, system_language, preferences->audio_language);
    if (caption_tag != NULL)
        snprintf(preferences->caption_language,
                 sizeof(preferences->caption_language), "%s", caption_tag);
    const char *alternate_tag = tilefinch_settings_alternate_language_tag(
        tilefinch_settings_alternate_language(profile));
    if (alternate_tag != NULL)
        snprintf(preferences->alternate_language,
                 sizeof(preferences->alternate_language), "%s",
                 alternate_tag);
}

/* Keep URL resolution and its scratch buffer off the per-frame stack. */
#if defined(__GNUC__)
__attribute__((noinline))
#endif
static void browser_youtube_focused_video_id(const BrowserEngine *engine,
                                              char id[YOUTUBE_VIDEO_ID_CAPACITY])
{
    char url[256];
    if (!browser_engine_focused_provider_media_url(engine, url, sizeof(url))
        || !youtube_watch_url_video_id(url, id))
        id[0] = '\0';
}

bool youtube_observe_focus(TilefinchMediaAccess *access, TilefinchVideoFocus *observed)
{
    if (!access || !observed) return false;
    const BrowserEngine *engine = access->engine;
    const BrowserController *controller = browser_engine_controller_view(engine);
    const NavigationSession *session = browser_engine_navigation_view(engine);
    if (!controller || !session || !session->page.loaded) {
        if (!observed->document_id) return false;
        *observed = (TilefinchVideoFocus){0};
        return true;
    }
    const NavigationPage *page = &session->page;
    if (observed->document_id == page->instance_id
        && observed->focus_serial == controller->focus_serial
        && observed->focus_moves == controller->focus_moves
        && observed->focus_index == controller->focus_index
        && observed->focus_kind == controller->focus_kind
        && observed->relayouts == session->incremental_relayouts
        && observed->url_revision == page->url_revision
        && observed->content_generation == page->document.content_generation)
        return false;
    *observed = (TilefinchVideoFocus) {
        .document_id = page->instance_id,
        .focus_serial = controller->focus_serial,
        .focus_moves = controller->focus_moves,
        .focus_index = controller->focus_index,
        .focus_kind = controller->focus_kind,
        .relayouts = session->incremental_relayouts,
        .url_revision = page->url_revision,
        .content_generation = page->document.content_generation
    };
    browser_youtube_focused_video_id(engine, observed->video_id);
    return true;
}

YoutubeResolveJob *tilefinch_media_resolve(TilefinchMediaAccess *access,
    const char *url, int height, long timeout_ms,
    YoutubeResolverCancelCallback cancel, void *opaque)
{
    return access ? youtube_resolve_job_begin(access->budget, access->session,
        url, height, timeout_ms, cancel, opaque) : NULL;
}

bool tilefinch_media_resolve_now(TilefinchMediaAccess *access,
    const char *url, int height, long timeout_ms,
    const YoutubeTrackPreferences *preferences, YoutubeResolverCancelCallback cancel,
    void *opaque, YoutubeStream *stream, char *error, size_t error_size)
{
    return access && youtube_resolve_progressive_mp4_cancelable_with_preferences(
        access->budget, access->session, url, height, timeout_ms, preferences,
        cancel, opaque, stream, error, error_size);
}

YoutubePlaylistQueue *tilefinch_media_playlist(TilefinchMediaAccess *access,
    const char *url, size_t index, bool all, const char *expected_video)
{
    return access ? youtube_playlist_begin(access->budget, access->session,
        url, index, all, expected_video) : NULL;
}

YoutubePlaylistQueue *tilefinch_media_suggestions(TilefinchMediaAccess *access,
    const char *url)
{
    return access ? youtube_playlist_suggestions(access->budget, access->session, url) : NULL;
}

size_t tilefinch_media_chapters(TilefinchMediaAccess *access,
    const char *url, MediaChapter *chapters, size_t limit)
{
    return access ? youtube_lite_copy_chapters(access->session, url, chapters, limit) : 0;
}

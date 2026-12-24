#ifndef TILEFINCH_YOUTUBE_ADAPTER_H
#define TILEFINCH_YOUTUBE_ADAPTER_H

#include "tilefinch/media_access.h"
#include "tilefinch/youtube_playlist.h"
#include "tilefinch/youtube_preferences.h"
#include "tilefinch/youtube_resolver.h"

void youtube_default_track_preferences(
    const TilefinchSettings *profile, const char *system_language,
    YoutubeTrackPreferences *preferences);

typedef struct {
    uint64_t login_restored, login_offered; /* Never exported or logged. */
} YoutubeLoginBinding;

bool tilefinch_view_video_summary(TilefinchView *, const TilefinchAction *,
    char *title, size_t title_size, char *channel, size_t channel_size);
bool tilefinch_view_video_preview_play(TilefinchView *, TilefinchAction *action);
/* Zero on first use or view change. Observe reports a resampled target,
 * including loss of focus. The view operation additionally primes thumbnails. */
bool youtube_observe_focus(TilefinchMediaAccess *access, TilefinchVideoFocus *cache);
bool tilefinch_view_video_focus(TilefinchView *, TilefinchVideoFocus *cache,
    bool retry_thumbnail, bool *settled, bool *eligible);
YoutubeResolveJob *tilefinch_view_prepare_video(TilefinchView *,
    const char *url, int height, size_t watch_bytes, size_t player_bytes);

/* YouTube provider consent. The application keeps one binding per view.
 * A save requires a current bound offer and permission to persist site data.
 * A restored login is not proof of verification. No operation logs in. */
typedef enum {
    TILEFINCH_LOGIN_NOT_RESTORED, TILEFINCH_LOGIN_RESTORED,
    TILEFINCH_LOGIN_UNUSABLE, TILEFINCH_LOGIN_REMOVE_FAILED
} TilefinchLoginRestore;
enum {
    TILEFINCH_LOGIN_VERIFIED = 1, TILEFINCH_LOGIN_SIGNED_OUT = 2,
    TILEFINCH_LOGIN_FAILED = 4, TILEFINCH_LOGIN_RECOVERING = 8,
    TILEFINCH_LOGIN_STARTED = 16, TILEFINCH_LOGIN_REJECTED = 32,
    TILEFINCH_LOGIN_REFUSED = 64, TILEFINCH_LOGIN_DISMISS = 128
};
typedef enum {
    TILEFINCH_OFFER_BOUND, TILEFINCH_OFFER_SETTINGS,
    TILEFINCH_OFFER_VERIFIED, TILEFINCH_OFFER_DISMISS
} TilefinchLoginOffer;
TilefinchLoginRestore tilefinch_view_restore_login(YoutubeLoginBinding *binding, TilefinchView *, const char *path, int64_t now);
bool tilefinch_view_forget_login(YoutubeLoginBinding *binding, TilefinchView *, const char *path);
unsigned tilefinch_view_login_events(YoutubeLoginBinding *binding, TilefinchView *);
bool tilefinch_view_login_offer(YoutubeLoginBinding *binding, TilefinchView *, TilefinchLoginOffer);
bool tilefinch_view_save_login(YoutubeLoginBinding *binding, TilefinchView *, const char *path, int64_t now, bool persistent);
void tilefinch_view_login_diagnostics(TilefinchView *, bool enabled);
bool tilefinch_view_login_report(TilefinchView *, char *out, size_t capacity);
const char *tilefinch_view_login_continuation(TilefinchView *);
bool tilefinch_view_login_available(TilefinchView *);

YoutubeResolveJob *tilefinch_media_resolve(TilefinchMediaAccess *access,
    const char *url, int height, long timeout_ms,
    YoutubeResolverCancelCallback cancel, void *opaque);
bool tilefinch_media_resolve_now(TilefinchMediaAccess *access,
    const char *url, int height, long timeout_ms,
    const YoutubeTrackPreferences *preferences, YoutubeResolverCancelCallback cancel,
    void *opaque, YoutubeStream *stream, char *error, size_t error_size);
YoutubePlaylistQueue *tilefinch_media_playlist(TilefinchMediaAccess *access,
    const char *url, size_t index, bool all, const char *expected_video);
YoutubePlaylistQueue *tilefinch_media_suggestions(TilefinchMediaAccess *access,
    const char *url);
size_t tilefinch_media_chapters(TilefinchMediaAccess *access,
    const char *url, MediaChapter *chapters, size_t limit);

typedef enum {
    TILEFINCH_POLICY_DARK, TILEFINCH_POLICY_TOPICS, TILEFINCH_POLICY_COMPACT,
    TILEFINCH_POLICY_BANNERS, TILEFINCH_POLICY_CHANNELS, TILEFINCH_POLICY_SYSTEM_LANGUAGE
} TilefinchPageOption;
bool tilefinch_view_set_option(TilefinchView *, TilefinchPageOption, bool);
bool tilefinch_view_option(TilefinchView *, TilefinchPageOption);

#endif

#ifndef TILEFINCH_YOUTUBE_PREFERENCES_H
#define TILEFINCH_YOUTUBE_PREFERENCES_H

#include "tilefinch/preferences.h"

/* A resampling key for one view. No page or resolved media pointers. */
typedef struct {
    uint64_t document_id, content_generation;
    size_t focus_moves, focus_index, relayouts;
    uint32_t focus_serial, url_revision;
    unsigned focus_kind;
    char video_id[32];
} TilefinchVideoFocus;

/* Application provider preferences. Serialization remains in the profile
 * implementation so profiles round-trip across builds without the provider. */
typedef enum {
    BROWSER_YOUTUBE_QUALITY_240P = 240,
    BROWSER_YOUTUBE_QUALITY_360P = 360
} BrowserYoutubeQuality;
bool tilefinch_settings_youtube_topics(const TilefinchSettings *profile);
/* 0 Ask (default), 1 Always save, 2 Never save. Native consent policy. */
unsigned tilefinch_settings_youtube_login_policy(const TilefinchSettings *profile);
void tilefinch_settings_set_youtube_login_policy(TilefinchSettings *profile, unsigned policy);
BrowserYoutubeQuality tilefinch_settings_youtube_quality(
    const TilefinchSettings *profile);
/* Compact by default; a profile that saved Detailed keeps it. */
bool tilefinch_settings_youtube_compact_results(
    const TilefinchSettings *profile);
/* Channel page banners; shown by default. Hidden, the banner is neither
   fetched nor decoded. */
bool tilefinch_settings_youtube_channel_banners(const TilefinchSettings *profile);
bool tilefinch_settings_youtube_system_language(const TilefinchSettings *profile);
bool tilefinch_settings_youtube_channel_switching(const TilefinchSettings *profile);
/* YouTube-only transport preference. When enabled, the resolver's adaptive
   AAC representation is opened without admitting or fetching its video
   companion. Disabled by default. */
bool tilefinch_settings_youtube_audio_only(
    const TilefinchSettings *profile);
void tilefinch_settings_set_youtube_topics(TilefinchSettings *profile, bool enabled);
void tilefinch_settings_set_youtube_quality(
    TilefinchSettings *profile, BrowserYoutubeQuality quality);
void tilefinch_settings_set_youtube_compact_results(
    TilefinchSettings *profile, bool compact);
void tilefinch_settings_set_youtube_channel_banners(
    TilefinchSettings *profile, bool shown);
void tilefinch_settings_set_youtube_system_language(TilefinchSettings *profile, bool enabled);
void tilefinch_settings_set_youtube_channel_switching(TilefinchSettings *profile, bool enabled);
void tilefinch_settings_set_youtube_audio_only(
    TilefinchSettings *profile, bool enabled);

#endif

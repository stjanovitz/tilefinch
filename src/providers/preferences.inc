/* Native provider preferences; the SDK has no provider controls. */
bool tilefinch_settings_youtube_topics(const TilefinchSettings *profile)
{
    return profile == NULL || site_preferences((TilefinchSettings *)profile)->topics;
}

unsigned tilefinch_settings_youtube_login_policy(const TilefinchSettings *profile)
{
    return profile == NULL ? 0u : site_preferences((TilefinchSettings *)profile)->login_policy;
}

void tilefinch_settings_set_youtube_login_policy(TilefinchSettings *profile, unsigned policy)
{
    if (profile != NULL && policy <= 2u) site_preferences((TilefinchSettings *)profile)->login_policy = (uint8_t) policy;
}

void tilefinch_settings_set_youtube_topics(TilefinchSettings *profile, bool enabled)
{
    if (profile != NULL) site_preferences((TilefinchSettings *)profile)->topics = enabled;
}

BrowserYoutubeQuality tilefinch_settings_youtube_quality(
    const TilefinchSettings *profile)
{
    return profile == NULL
        ? BROWSER_YOUTUBE_QUALITY_360P : (BrowserYoutubeQuality) site_preferences((TilefinchSettings *)profile)->quality;
}

bool tilefinch_settings_youtube_compact_results(
    const TilefinchSettings *profile)
{
    return profile == NULL || site_preferences((TilefinchSettings *)profile)->compact_results;
}

bool tilefinch_settings_youtube_channel_banners(const TilefinchSettings *profile)
{
    return profile == NULL || !site_preferences((TilefinchSettings *)profile)->channel_banners_hidden;
}

bool tilefinch_settings_youtube_system_language(const TilefinchSettings *profile)
{
    return profile != NULL && site_preferences((TilefinchSettings *)profile)->system_language;
}

bool tilefinch_settings_youtube_channel_switching(const TilefinchSettings *profile)
{
    return profile != NULL && site_preferences((TilefinchSettings *)profile)->channel_switching;
}

bool tilefinch_settings_youtube_audio_only(const TilefinchSettings *profile)
{
    return profile != NULL && site_preferences((TilefinchSettings *)profile)->audio_only;
}

void tilefinch_settings_set_youtube_quality(
    TilefinchSettings *profile, BrowserYoutubeQuality quality)
{
    if (profile != NULL && profile_valid_provider_quality(quality))
        site_preferences((TilefinchSettings *)profile)->quality = quality;
}

void tilefinch_settings_set_youtube_compact_results(
    TilefinchSettings *profile, bool compact)
{
    if (profile != NULL) site_preferences((TilefinchSettings *)profile)->compact_results = compact;
}

void tilefinch_settings_set_youtube_channel_banners(
    TilefinchSettings *profile, bool shown)
{
    if (profile != NULL) site_preferences((TilefinchSettings *)profile)->channel_banners_hidden = !shown;
}

void tilefinch_settings_set_youtube_system_language(TilefinchSettings *profile, bool enabled)
{
    if (profile != NULL) site_preferences(profile)->system_language = enabled;
}

void tilefinch_settings_set_youtube_channel_switching(TilefinchSettings *profile, bool enabled)
{
    if (profile != NULL) site_preferences((TilefinchSettings *)profile)->channel_switching = enabled;
}

void tilefinch_settings_set_youtube_audio_only(
    TilefinchSettings *profile, bool enabled)
{
    if (profile != NULL) site_preferences((TilefinchSettings *)profile)->audio_only = enabled;
}

#ifndef TILEFINCH_SITE_PREFERENCES_H
#define TILEFINCH_SITE_PREFERENCES_H

#include "tilefinch/preferences.h"

/* Compatibility slots in the on-disk application profile. The core
   round-trips these even when no application provider is linked. */
typedef struct {
    unsigned quality;
    uint8_t login_policy;
    bool topics, compact_results, channel_banners_hidden;
    bool channel_switching, audio_only, system_language;
} SitePreferences;

static inline bool profile_valid_provider_quality(unsigned quality)
{
    return quality == 240u || quality == 360u;
}
#ifdef TILEFINCH_APP_PROVIDER
SitePreferences *site_preferences(TilefinchSettings *);
extern const char provider_search_name[], provider_search_prefix[];
extern const char provider_sign_in[], provider_refused[], provider_fetch_error[];
#endif
#endif

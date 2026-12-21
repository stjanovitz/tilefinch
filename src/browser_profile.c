#include "tilefinch/browser_profile.h"

#ifdef TILEFINCH_APP_PROVIDER
#define PROFILE_LEFT_DEFAULT QUICK_SEARCH_PROVIDER
#else
#define PROFILE_LEFT_DEFAULT QUICK_SEARCH_DEFAULT
#endif
#include "store_io.h"
#include "site_preferences.h"
#include "tilefinch/internal_url.h"
#include "tilefinch/platform.h"
#include "tilefinch/glyph_component_store.h"
#include "tilefinch/ui_language.h"
#include "tilefinch/url.h"
#include "tilefinch/viewport.h"
#include "tilefinch_compiler.h"

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define PROFILE_HTML_LIMIT (192u * 1024u)
#define PROFILE_ALLOWLIST_FILE_LIMIT (32u * 1024u)
#define PROFILE_ALLOWLIST_LINE_LIMIT 512u
#define PROFILE_FILE_LIMIT (2u * 1024u * 1024u)
#define PROFILE_FNV_OFFSET UINT32_C(2166136261)
#define PROFILE_FNV_PRIME UINT32_C(16777619)

typedef struct {
    char site[CONTENT_BLOCKER_HOST_LIMIT];
    unsigned percent;
    bool always;
} BrowserReaderSiteScale;

typedef struct {
    char origin[CONTENT_BLOCKER_HOST_LIMIT];
    BrowserSiteStoragePolicy policy;
} BrowserStorageSite;

/* A remembered microphone answer: GRANTED or DENIED (MIC records). */
typedef struct {
    char origin[CONTENT_BLOCKER_HOST_LIMIT];
    uint8_t permission;
} BrowserMicrophoneSite;

typedef struct {
    char host[96];
    uint8_t mode;
} ViewOverride;
#define VIEW_SITE_LIMIT 8u

struct TilefinchSettings {
    Budget *budget;
#ifdef TILEFINCH_HOST_VIEWS
    void *owner;
    bool (*activate)(void *);
#endif
    /* A newer on-disk profile may still exist (PROFILE_UNREAD_* bits).
       Backup/default settings are readable in this session, but must not
       replace it. */
    uint8_t unread;
    unsigned ui_scale;
    unsigned page_font_percent;
    unsigned page_zoom_percent;
    bool history_enabled;
    bool reading_enabled;
    ReadingPosition reading[BROWSER_PROFILE_RESUME_LIMIT];
    bool restore_last_page;
    bool tab_hibernation_enabled;
    bool custom_homepage_enabled;
    bool page_arrow_keys;
    bool hide_link_hint;
    bool experimental_voice_input;
    bool adaptive_voice_memory;
    bool analog_cursor_enabled;
    unsigned persistent_cache_mb;
    unsigned live_cache_kib;
    bool persist_local_storage;
    bool tls_session_persistence;
    bool custom_ca_bundle;
    bool save_diagnostic_reports;
    bool wifi_diagnostics;
    /* Preserve the application's MEDIA slots even without the provider. */
    SitePreferences provider;
#ifndef TILEFINCH_APP_PROVIDER
    char app_scalars[256];
    bool explicit_shortcuts;
#endif
    /* Off by default: compiled scripts stay in RAM for the session. */
    bool keep_compiled_scripts;
    bool javascript_enabled;
    uint32_t javascript_default_allow_mask;
    bool site_data_allowed;
    bool site_storage_offers;
    size_t storage_site_count;
    BrowserStorageSite storage_sites[BROWSER_PROFILE_STORAGE_SITE_LIMIT];
    size_t javascript_disabled_site_count;
    char javascript_disabled_sites[BROWSER_PROFILE_JAVASCRIPT_SITE_LIMIT]
                                  [CONTENT_BLOCKER_HOST_LIMIT];
    size_t third_party_cookie_allowed_site_count;
    char third_party_cookie_allowed_sites[BROWSER_PROFILE_SECURITY_SITE_LIMIT]
                                        [CONTENT_BLOCKER_HOST_LIMIT];
    size_t cookie_banner_visible_site_count;
    char cookie_banner_visible_sites[BROWSER_PROFILE_SECURITY_SITE_LIMIT]
                                    [CONTENT_BLOCKER_HOST_LIMIT];
    BrowserSearchEngine search_engine; /* last built-in; stable for old readers */
    bool use_search_url;
    char search_url[BROWSER_SEARCH_URL_MAX + 1u];
    uint8_t quick_search[2];
    uint8_t home_slots[BROWSER_PROFILE_BOOKMARK_LIMIT];
    BrowserColorMode color_mode;
    BrowserChromeTheme chrome_theme;
    char chrome_theme_file[BROWSER_PROFILE_THEME_FILE_LIMIT];
    BrowserVideoLanguage video_language;
    BrowserSubtitleLanguage subtitle_language;
    BrowserAlternateLanguage alternate_language;
    BrowserSubtitleSize subtitle_size;
    BrowserSubtitleBackground subtitle_background;
    bool resume_offline_downloads;
    bool save_playback_positions;
    /* Two-valued, so it is stored as the bool it is and lands in the padding
       the neighbouring bool already leaves. The public type stays an enum
       because callers should not have to know which way the flag points. */
    bool video_scaling_sharp;
    bool rotate_hint_always;
    bool video_startup_buffering;
    uint8_t screen_timeout_mode;
    BrowserTextEntryMode text_entry_mode;
    TilefinchGamepadFaceMapping gamepad_face_mapping;
    BrowserReaderFont reader_font;
    WebFontMode web_font_mode;
    FeedMode feed_mode;
    ViewOverride feed_sites[VIEW_SITE_LIMIT];
    PageImageMode image_mode;
    bool has_image_overrides;
    ViewOverride image_sites[VIEW_SITE_LIMIT];
    bool remember_reader_site_scale;
    bool reader_auto_mode;
    BrowserBasicFallbackMode basic_fallback_mode;
    BrowserHeavyPagesMode heavy_pages_mode;
    size_t heavy_site_count;
    char heavy_sites[BROWSER_PROFILE_HEAVY_SITE_LIMIT]
                    [CONTENT_BLOCKER_HOST_LIMIT];
    /* Sites whose page last stopped its scripts for memory, oldest first
       (SMEM records): the next visit offers to load without scripts. */
    size_t script_memory_site_count;
    char script_memory_sites[BROWSER_PROFILE_SCRIPT_MEMORY_SITE_LIMIT]
                            [CONTENT_BLOCKER_HOST_LIMIT];
    /* Sites whose script-free page Basic view would cut controls from
       (SMEMFULL records), oldest first: they load in full. */
    size_t script_memory_full_site_count;
    char script_memory_full_sites[BROWSER_PROFILE_SCRIPT_MEMORY_SITE_LIMIT]
                                 [CONTENT_BLOCKER_HOST_LIMIT];
    /* Origins the user answered the microphone prompt for with "Always
       allow" or "Block": only the origin and the answer. */
    size_t microphone_site_count;
    BrowserMicrophoneSite microphone_sites[BROWSER_PROFILE_SECURITY_SITE_LIMIT];
    bool update_check_enabled;
    BrowserUpdateChannel update_channel;
    BrowserGlyphLanguage glyph_language;
    uint8_t ui_language;
    bool color_emoji;
    uint16_t glyph_offer_declined_mask;
    bool glyph_offers_off;
    uint64_t update_check_last_unix;
    uint64_t update_check_available_sequence;
    size_t reader_site_count;
    BrowserReaderSiteScale reader_sites[BROWSER_PROFILE_READER_SITE_LIMIT];
    ContentBlockerMode content_blocker_mode;
    bool content_blocker_cosmetic_hiding;
    /* Basic also refuses paywall SDK hosts (opt-in; BLOCKPAY record). */
    bool content_blocker_paywall_scripts;
    uint64_t content_blocker_total_blocked;
    size_t content_blocker_allowed_site_count;
    char content_blocker_allowed_sites[CONTENT_BLOCKER_ALLOW_SITE_LIMIT]
                                      [CONTENT_BLOCKER_HOST_LIMIT];
    size_t bookmark_count;
    size_t history_count;
    size_t resume_count;
    TilefinchSettingsPage bookmarks[BROWSER_PROFILE_BOOKMARK_LIMIT];
    char bookmark_groups[BROWSER_PROFILE_BOOKMARK_LIMIT][BROWSER_PROFILE_BOOKMARK_GROUP_LIMIT];
    TilefinchSettingsPage history[BROWSER_PROFILE_HISTORY_LIMIT];
    TilefinchSettingsResume resumes[BROWSER_PROFILE_RESUME_LIMIT];
};

_Static_assert(BROWSER_VIDEO_LANGUAGE_SYSTEM == 0
               && BROWSER_VIDEO_LANGUAGE_ORIGINAL == 1
               && BROWSER_VIDEO_LANGUAGE_ENGLISH == 2
               && BROWSER_VIDEO_LANGUAGE_RUSSIAN == 12,
               "serialized audio-language values changed");
_Static_assert(BROWSER_SUBTITLE_LANGUAGE_RUSSIAN < 16
               && BROWSER_ALTERNATE_LANGUAGE_RUSSIAN < 16,
               "video language preferences exceed compact PSP storage");
_Static_assert((int) BROWSER_SUBTITLE_LANGUAGE_ENGLISH
                   == (int) BROWSER_VIDEO_LANGUAGE_ENGLISH
               && (int) BROWSER_SUBTITLE_LANGUAGE_RUSSIAN
                   == (int) BROWSER_VIDEO_LANGUAGE_RUSSIAN
               && (int) BROWSER_ALTERNATE_LANGUAGE_ENGLISH
                   == (int) BROWSER_VIDEO_LANGUAGE_ENGLISH
               && (int) BROWSER_ALTERNATE_LANGUAGE_RUSSIAN
                   == (int) BROWSER_VIDEO_LANGUAGE_RUSSIAN,
               "explicit language identities diverged");
_Static_assert(BROWSER_SUBTITLE_SIZE_COUNT <= 4
               && BROWSER_SUBTITLE_BACKGROUND_COUNT <= 4,
               "subtitle style exceeds compact PSP storage");

typedef struct {
    Budget *budget;
    char *data;
    size_t length;
    size_t capacity;
} ProfileHtml;

/* A desktop caller can keep two settings handles and alternate between
   them. Disk operations must select the right host storage context even if
   an unrelated view was used since the handle was obtained. */
#ifdef TILEFINCH_HOST_VIEWS
void browser_profile_bind(TilefinchSettings *profile, void *owner, bool (*activate)(void *))
{
    profile->owner = owner;
    profile->activate = activate;
}
#endif

static bool settings_active(const TilefinchSettings *profile)
{
    if (!profile) return false;
#ifdef TILEFINCH_HOST_VIEWS
    if (profile->activate) return profile->activate(profile->owner);
#endif
    return true;
}

static const unsigned page_font_steps[BROWSER_PAGE_FONT_STEP_COUNT] = {
    60u, 70u, 80u, 100u, 125u, 150u
};

const unsigned *tilefinch_settings_page_font_sizes(void)
{
    return page_font_steps;
}

bool tilefinch_settings_page_font_percent_valid(unsigned percent)
{
    for (size_t i = 0; i < BROWSER_PAGE_FONT_STEP_COUNT; i++)
        if (page_font_steps[i] == percent) return true;
    return false;
}

static bool profile_valid_percent(unsigned percent)
{
    return tilefinch_settings_page_font_percent_valid(percent);
}

static bool profile_valid_cache_mb(unsigned megabytes)
{
    return megabytes == 0u || megabytes == 1u
        || megabytes == 2u || megabytes == 4u;
}

static bool profile_valid_live_cache_kib(unsigned kibibytes)
{
    return kibibytes == 256u || kibibytes == 512u
        || kibibytes == 1024u || kibibytes == 2048u
        || kibibytes == 4096u;
}

static bool profile_valid_color_mode(BrowserColorMode mode)
{
    return mode >= BROWSER_COLOR_MODE_AUTO
        && mode <= BROWSER_COLOR_MODE_DARK;
}

static bool profile_valid_chrome_theme(BrowserChromeTheme theme)
{
    return theme >= BROWSER_CHROME_THEME_FINCH
        && theme < BROWSER_CHROME_THEME_COUNT;
}

static bool profile_valid_theme_filename(const char *filename)
{
    if (filename == NULL) return false;
    size_t length = strlen(filename);
    if (length == 0u) return true; /* Legacy data/theme.tfth selection. */
    if (length >= BROWSER_PROFILE_THEME_FILE_LIMIT || length <= 5u
        || strcmp(filename + length - 5u, ".tfth") != 0)
        return false;
    for (size_t at = 0; at < length; at++) {
        char byte = filename[at];
        bool alphanumeric = (byte >= 'a' && byte <= 'z')
            || (byte >= 'A' && byte <= 'Z')
            || (byte >= '0' && byte <= '9');
        if (!alphanumeric && byte != '-' && byte != '_' && byte != '.')
            return false;
    }
    return filename[0] != '.';
}

_Static_assert(BROWSER_CHROME_THEME_FINCH == 0
                   && BROWSER_CHROME_THEME_OCEAN == 1
                   && BROWSER_CHROME_THEME_PLUM == 2
                   && BROWSER_CHROME_THEME_EMBER == 3,
               "serialized chrome theme values changed");

static bool profile_valid_video_language(BrowserVideoLanguage language)
{
    return language >= BROWSER_VIDEO_LANGUAGE_SYSTEM
        && language < BROWSER_VIDEO_LANGUAGE_COUNT;
}

static bool profile_valid_subtitle_language(
    BrowserSubtitleLanguage language)
{
    return language >= BROWSER_SUBTITLE_LANGUAGE_SYSTEM
        && language < BROWSER_SUBTITLE_LANGUAGE_COUNT;
}

static bool profile_valid_alternate_language(
    BrowserAlternateLanguage language)
{
    return language == BROWSER_ALTERNATE_LANGUAGE_NONE
        || (language >= BROWSER_ALTERNATE_LANGUAGE_ENGLISH
            && language < BROWSER_ALTERNATE_LANGUAGE_COUNT);
}

static bool profile_valid_subtitle_size(BrowserSubtitleSize size)
{
    return size >= BROWSER_SUBTITLE_SIZE_STANDARD
        && size < BROWSER_SUBTITLE_SIZE_COUNT;
}

static bool profile_valid_subtitle_background(
    BrowserSubtitleBackground background)
{
    return background >= BROWSER_SUBTITLE_BACKGROUND_BOX
        && background < BROWSER_SUBTITLE_BACKGROUND_COUNT;
}

static bool profile_valid_language_tag(const char *language)
{
    if (language == NULL || language[0] == '\0') return false;
    size_t length = 0;
    for (const unsigned char *at = (const unsigned char *) language;
         *at != '\0'; at++, length++) {
        if (length >= 15u || (!isalnum(*at) && *at != '-')) return false;
    }
    return length >= 2u;
}

static bool profile_valid_video_scaling(BrowserVideoScaling scaling)
{
    return scaling == BROWSER_VIDEO_SCALING_SMOOTH
        || scaling == BROWSER_VIDEO_SCALING_SHARP;
}

static bool profile_valid_text_entry_mode(BrowserTextEntryMode mode)
{
    return mode == BROWSER_TEXT_ENTRY_OSK
        || mode == BROWSER_TEXT_ENTRY_DANZEFF;
}

static bool profile_valid_gamepad_face_mapping(
    TilefinchGamepadFaceMapping mapping)
{
    return mapping >= TILEFINCH_GAMEPAD_FACE_X_PRIMARY
        && mapping < TILEFINCH_GAMEPAD_FACE_MAPPING_COUNT;
}

static bool profile_valid_reader_font(BrowserReaderFont font)
{
    return font == BROWSER_READER_FONT_SANS
        || font == BROWSER_READER_FONT_SERIF;
}

static bool profile_valid_content_blocker_mode(ContentBlockerMode mode)
{
    return mode >= CONTENT_BLOCKER_OFF && mode <= CONTENT_BLOCKER_CUSTOM;
}

static bool profile_valid_update_channel(BrowserUpdateChannel channel)
{
    return channel >= BROWSER_UPDATE_CHANNEL_STABLE
        && channel <= BROWSER_UPDATE_CHANNEL_DEVELOPER;
}

static bool profile_valid_glyph_language(BrowserGlyphLanguage language)
{
    return language >= BROWSER_GLYPH_LANGUAGE_EMBEDDED
        && language < BROWSER_GLYPH_LANGUAGE_COUNT;
}

static bool profile_valid_block_site(const char *host)
{
    if (host == NULL || host[0] == '\0') return false;
    char url[CONTENT_BLOCKER_HOST_LIMIT + 16u];
    char normalized[CONTENT_BLOCKER_HOST_LIMIT];
    int length = snprintf(url, sizeof(url), "https://%s/", host);
    return length > 0 && (size_t) length < sizeof(url)
        && content_blocker_site_from_url(url, normalized)
        && strcmp(host, normalized) == 0;
}

static bool profile_javascript_site_from_url(
    const char *url, char site[CONTENT_BLOCKER_HOST_LIMIT])
{
    return content_blocker_site_from_url(url, site)
        && strcmp(site, "tilefinch.local") != 0;
}

/* Append-only bit assignments for built-in site defaults. Explicit enables
   live outside the bounded disabled-site list, so turning a default off does
   not consume a user exception slot. These are preferences, not URL rewrites. */
static uint32_t profile_javascript_default_bit(const char *site)
{
    return strcmp(site, "wikipedia.org") == 0 ? UINT32_C(1) : 0;
}

bool browser_recovery_url_supported(const char *url)
{
    return url != NULL && !browser_internal_url(url)
        && (strncmp(url, "https://", 8) == 0
            || strncmp(url, "http://", 7) == 0)
        && strlen(url) < BROWSER_PROFILE_URL_LIMIT;
}

static void profile_copy(char *output, size_t capacity, const char *input)
{
    if (output == NULL || capacity == 0) return;
    snprintf(output, capacity, "%s", input == NULL ? "" : input);
}

TilefinchSettings *browser_profile_create(Budget *budget)
{
    if (budget == NULL) return NULL;
    TilefinchSettings *profile = budget_calloc_category(
        budget, BUDGET_CATEGORY_SESSION, 1, sizeof(*profile));
    if (profile == NULL) return NULL;
    profile->budget = budget;
    profile->ui_scale = 1;
    profile->page_font_percent = 100;
    profile->page_zoom_percent = VIEWPORT_PAGE_ZOOM_DEFAULT;
    profile->web_font_mode = WEB_FONTS_SMART;
    /* The default search path must return useful server-rendered results on
       the PSP. Google remains an explicit persisted choice, but no longer
       provides a basic-HTML results document to non-JavaScript clients. */
    profile->search_engine = BROWSER_SEARCH_DUCKDUCKGO;
    profile->quick_search[0] = PROFILE_LEFT_DEFAULT;
    profile->quick_search[1] = QUICK_SEARCH_WIKIPEDIA;
    profile->analog_cursor_enabled = true;
    profile->live_cache_kib = BROWSER_PROFILE_TRANSIENT_CACHE_KIB;
    profile->provider.quality = 360u;
    profile->provider.topics = true;
    /* Compact rows are the default. A saved choice (MEDIA field 5) wins only
       next to a YTRESULTS record; see the load. */
    profile->provider.compact_results = true;
    profile->video_language = BROWSER_VIDEO_LANGUAGE_SYSTEM;
    profile->subtitle_language = BROWSER_SUBTITLE_LANGUAGE_SYSTEM;
    profile->alternate_language = BROWSER_ALTERNATE_LANGUAGE_NONE;
    profile->subtitle_size = BROWSER_SUBTITLE_SIZE_STANDARD;
    profile->subtitle_background = BROWSER_SUBTITLE_BACKGROUND_SHADOW;
    profile->video_startup_buffering = true;
    profile->content_blocker_mode = CONTENT_BLOCKER_BASIC;
    profile->content_blocker_cosmetic_hiding = true;
    profile->update_check_enabled = true;
    profile->tls_session_persistence = true;
    profile->javascript_enabled = true;
    profile->site_data_allowed = true;
    profile->site_storage_offers = true;
    return profile;
}

void browser_profile_destroy(TilefinchSettings *profile)
{
    if (profile == NULL) return;
    Budget *budget = profile->budget;
    memset(profile, 0, sizeof(*profile));
    budget_free(budget, profile);
}

static bool profile_encode(const char *input, char *output, size_t capacity)
{
    static const char hex[] = "0123456789ABCDEF";
    size_t used = 0;
    for (const unsigned char *at = (const unsigned char *)
             (input == NULL ? "" : input); *at != '\0'; at++) {
        if (isalnum(*at) || *at == '-' || *at == '_' || *at == '.'
            || *at == '~' || *at == '/' || *at == ':') {
            if (used >= capacity - 1u) return false;
            output[used++] = (char) *at;
        } else {
            if (used > capacity - 4u) return false;
            output[used++] = '%';
            output[used++] = hex[*at >> 4];
            output[used++] = hex[*at & 15u];
        }
    }
    output[used] = '\0';
    return true;
}

static int profile_hex(char value)
{
    if (value >= '0' && value <= '9') return value - '0';
    if (value >= 'a' && value <= 'f') return value - 'a' + 10;
    if (value >= 'A' && value <= 'F') return value - 'A' + 10;
    return -1;
}

static bool profile_decode(const char *input, char *output, size_t capacity)
{
    size_t used = 0;
    for (size_t at = 0; input != NULL && input[at] != '\0'; at++) {
        unsigned char byte = (unsigned char) input[at];
        if (byte == '%' && input[at + 1] != '\0'
            && input[at + 2] != '\0') {
            int high = profile_hex(input[at + 1]);
            int low = profile_hex(input[at + 2]);
            if (high < 0 || low < 0) return false;
            byte = (unsigned char) ((high << 4) | low);
            at += 2;
        }
        if (byte == '\0' || used >= capacity - 1u) return false;
        output[used++] = (char) byte;
    }
    output[used] = '\0';
    return true;
}

static bool profile_page_move_front(
    TilefinchSettingsPage *pages, size_t *count, size_t limit,
    const char *url, const char *title,
    char (*groups)[BROWSER_PROFILE_BOOKMARK_GROUP_LIMIT], uint8_t *home_slots)
{
    size_t found = *count;
    for (size_t i = 0; i < *count; i++) {
        if (strcmp(pages[i].url, url) == 0) {
            found = i;
            break;
        }
    }
    /* History rolls over; explicitly saved bookmarks never do. Copy inputs
       before moving rows: the caller may have borrowed them from this list. */
    if (groups && found == limit) return false;
    TilefinchSettingsPage page = {0};
    if (found < *count) page.visits = pages[found].visits;
    if (page.visits != UINT16_MAX) page.visits++;
    profile_copy(page.url, sizeof(page.url), url);
    profile_copy(
        page.title, sizeof(page.title),
        title == NULL || title[0] == '\0' ? url : title);
    if (groups) {
        char group[BROWSER_PROFILE_BOOKMARK_GROUP_LIMIT] = "";
        if (found < *count) memcpy(group, groups[found], sizeof(group));
        memmove(groups + 1, groups, found * sizeof(group));
        memcpy(groups[0], group, sizeof(group));
        uint8_t slot = found < *count ? home_slots[found] : 0;
        memmove(home_slots + 1, home_slots, found);
        home_slots[0] = slot;
    }
    size_t move = found < limit ? found : limit - 1u;
    memmove(pages + 1, pages, move * sizeof(*pages));
    if (found == *count && *count < limit) (*count)++;
    pages[0] = page;
    return true;
}

bool tilefinch_settings_add_bookmark(
    TilefinchSettings *profile, const char *url, const char *title)
{
    if (profile == NULL || url == NULL || url[0] == '\0'
        || strlen(url) >= BROWSER_PROFILE_URL_LIMIT) return false;
    return profile_page_move_front(
        profile->bookmarks, &profile->bookmark_count,
        BROWSER_PROFILE_BOOKMARK_LIMIT, url, title, profile->bookmark_groups, profile->home_slots);
}

unsigned tilefinch_settings_home_slot(const TilefinchSettings *profile, size_t bookmark)
{
    return profile && bookmark < profile->bookmark_count ? profile->home_slots[bookmark] : 0;
}

bool tilefinch_settings_set_home_slot(TilefinchSettings *profile, size_t bookmark, unsigned slot)
{
    if (!profile || bookmark >= profile->bookmark_count || slot > BROWSER_PROFILE_HOME_LIMIT)
        return false;
    if (slot) {
        for (size_t i = 0; i < profile->bookmark_count; i++)
            if (profile->home_slots[i] == slot)
                profile->home_slots[i] = profile->home_slots[bookmark];
    }
    profile->home_slots[bookmark] = (uint8_t)slot;
    return true;
}

size_t tilefinch_settings_home_order(const TilefinchSettings *profile,
                                  uint8_t order[BROWSER_PROFILE_BOOKMARK_LIMIT])
{
    if (!profile || !order) return 0;
    size_t count = 0;
    for (unsigned slot = 1; slot <= BROWSER_PROFILE_HOME_LIMIT; slot++)
        for (size_t i = 0; i < profile->bookmark_count; i++)
            if (profile->home_slots[i] == slot) order[count++] = (uint8_t)i;
    size_t pins = count;
    for (size_t i = 0; i < profile->bookmark_count; i++)
        if (!profile->home_slots[i]) order[count++] = (uint8_t)i;
    return pins ? pins : count < BROWSER_PROFILE_HOME_LIMIT ? count : BROWSER_PROFILE_HOME_LIMIT;
}

const char *tilefinch_settings_bookmark_group(const TilefinchSettings *profile, size_t index)
{
    return profile && index < profile->bookmark_count ? profile->bookmark_groups[index] : NULL;
}

bool tilefinch_settings_edit_bookmark(TilefinchSettings *profile, size_t index,
                                   const char *title, const char *group)
{
    if (!profile || index >= profile->bookmark_count
        || (title && (!*title || strlen(title) >= BROWSER_PROFILE_TITLE_LIMIT))
        || (group && strlen(group) >= BROWSER_PROFILE_BOOKMARK_GROUP_LIMIT)) return false;
    if (title) memmove(profile->bookmarks[index].title, title, strlen(title) + 1u);
    if (group) memmove(profile->bookmark_groups[index], group, strlen(group) + 1u);
    return true;
}

bool tilefinch_settings_has_bookmark(
    const TilefinchSettings *profile, const char *url)
{
    if (profile == NULL || url == NULL || url[0] == '\0') return false;
    for (size_t i = 0; i < profile->bookmark_count; i++) {
        if (strcmp(profile->bookmarks[i].url, url) == 0) return true;
    }
    return false;
}

bool tilefinch_settings_remove_bookmark(
    TilefinchSettings *profile, const char *url)
{
    if (profile == NULL || url == NULL || url[0] == '\0') return false;
    for (size_t i = 0; i < profile->bookmark_count; i++) {
        if (strcmp(profile->bookmarks[i].url, url) != 0) continue;
        size_t remaining = profile->bookmark_count - i - 1u;
        if (remaining != 0) {
            memmove(
                &profile->bookmarks[i], &profile->bookmarks[i + 1u],
                remaining * sizeof(profile->bookmarks[0]));
            memmove(profile->bookmark_groups[i], profile->bookmark_groups[i + 1u],
                    remaining * sizeof(profile->bookmark_groups[0]));
            memmove(profile->home_slots + i, profile->home_slots + i + 1, remaining);
        }
        profile->bookmark_count--;
        profile->home_slots[profile->bookmark_count] = 0;
        profile->bookmark_groups[profile->bookmark_count][0] = '\0';
        memset(
            &profile->bookmarks[profile->bookmark_count], 0,
            sizeof(profile->bookmarks[0]));
        return true;
    }
    return false;
}

bool tilefinch_settings_record_history(
    TilefinchSettings *profile, const char *url, const char *title)
{
    if (profile == NULL || !profile->history_enabled
        || url == NULL || url[0] == '\0'
        || strlen(url) >= BROWSER_PROFILE_URL_LIMIT) return false;
    return profile_page_move_front(
        profile->history, &profile->history_count,
        BROWSER_PROFILE_HISTORY_LIMIT, url, title, NULL, NULL);
}

/* Writes the profile body, accumulating the END footer's FNV-1a 32 and a
   64-bit fingerprint of exactly the bytes written, so the save never reads
   the file back. With no file it only fingerprints. */
typedef struct {
    FILE *file;
    uint32_t checksum;
    uint64_t fingerprint;
    size_t length;
    bool ok;
} ProfileWriter;

#define PROFILE_FINGERPRINT_OFFSET UINT64_C(14695981039346656037)
#define PROFILE_FINGERPRINT_PRIME UINT64_C(1099511628211)
/* The longest formatted line: a record key, an encoded host
   (CONTENT_BLOCKER_HOST_LIMIT * 3) and a few numbers. Page records, whose
   encoded URL is longer, are written in pieces. */
#define PROFILE_LINE_LIMIT 512u

static uint32_t profile_checksum_update(
    uint32_t checksum, const unsigned char *data, size_t length)
{
    for (size_t i = 0; i < length; i++) {
        checksum ^= data[i];
        checksum *= PROFILE_FNV_PRIME;
    }
    return checksum;
}

static void profile_writer_init(ProfileWriter *writer, FILE *file)
{
    *writer = (ProfileWriter) {
        .file = file,
        .checksum = PROFILE_FNV_OFFSET,
        .fingerprint = PROFILE_FINGERPRINT_OFFSET,
        .ok = true
    };
}

static bool profile_write_bytes(ProfileWriter *writer, const char *data,
                                size_t length)
{
    if (!writer->ok) return false;
    if (length > PROFILE_FILE_LIMIT - writer->length
        || (writer->file != NULL && length != 0
            && fwrite(data, 1, length, writer->file) != length)) {
        writer->ok = false;
        return false;
    }
    const unsigned char *bytes = (const unsigned char *) data;
    writer->checksum = profile_checksum_update(
        writer->checksum, bytes, length);
    for (size_t i = 0; i < length; i++) {
        writer->fingerprint ^= bytes[i];
        writer->fingerprint *= PROFILE_FINGERPRINT_PRIME;
    }
    writer->length += length;
    return true;
}

static bool profile_write_text(ProfileWriter *writer, const char *text)
{
    return profile_write_bytes(writer, text, strlen(text));
}

static bool profile_writef(ProfileWriter *writer, const char *format, ...)
    __attribute__((format(printf, 2, 3)));

static bool profile_writef(ProfileWriter *writer, const char *format, ...)
{
    if (!writer->ok) return false;
    char line[PROFILE_LINE_LIMIT];
    va_list arguments;
    va_start(arguments, format);
    int length = vsnprintf(line, sizeof(line), format, arguments);
    va_end(arguments);
    if (length < 0 || (size_t) length >= sizeof(line)) {
        writer->ok = false;
        return false;
    }
    return profile_write_bytes(writer, line, (size_t) length);
}

static bool profile_write_page(ProfileWriter *writer, char kind,
                               const TilefinchSettingsPage *page, const char *group, unsigned slot)
{
    char encoded_group[BROWSER_PROFILE_BOOKMARK_GROUP_LIMIT * 3u];
    char url[BROWSER_PROFILE_URL_LIMIT * 3u];
    char title[BROWSER_PROFILE_TITLE_LIMIT * 3u];
    char key[3] = {kind, '\t', '\0'};
    return profile_encode(page->url, url, sizeof(url))
        && profile_encode(page->title, title, sizeof(title))
        && profile_write_text(writer, key)
        && profile_write_text(writer, url)
        && profile_write_text(writer, "\t")
        && profile_write_text(writer, title)
        && profile_writef(writer, "\t%u", (unsigned) page->visits)
        && (!group || (!*group && !slot) || (profile_encode(group, encoded_group, sizeof(encoded_group))
            && profile_write_text(writer, "\t") && profile_write_text(writer, encoded_group)))
        && (!slot || profile_writef(writer, "\t%u", slot))
        && profile_write_text(writer, "\n");
}

/* Standalone boolean records only. The on-disk order and grammar are
   deliberately independent of the profile's in-memory field order. */
enum {
    PROFILE_BOOL_DECIMAL,      /* Historical nonzero-to-true parsing. */
    PROFILE_BOOL_OPTIONAL,     /* Same decimal grammar; omit when false. */
    PROFILE_BOOL_DIGIT,        /* Ignore values other than exact 0 or 1. */
    PROFILE_BOOL_EXACT_ONE     /* Only exact 1 is true; all else is false. */
};

typedef enum {
    PROFILE_BOOL_BLOCK_PAYWALL,
    PROFILE_BOOL_TABS,
    PROFILE_BOOL_TLS,
    PROFILE_BOOL_DIAGNOSTICS,
#ifdef TILEFINCH_APP_PROVIDER
    PROFILE_BOOL_DISCOVERY,
#endif
    PROFILE_BOOL_WIFI_DIAGNOSTICS,
#ifdef TILEFINCH_APP_PROVIDER
    PROFILE_BOOL_CHANNEL_BANNERS,
#endif
    PROFILE_BOOL_SCRIPT_CACHE,
    PROFILE_BOOL_STORAGE_OFFERS,
    PROFILE_BOOL_RESUME,
    PROFILE_BOOL_PAGE_ARROW_KEYS,
    PROFILE_BOOL_HIDE_LINK_HINT,
#ifdef TILEFINCH_APP_PROVIDER
    PROFILE_BOOL_PROVIDER_CHANNEL_SWITCHING,
    PROFILE_BOOL_PROVIDER_SYSTEM_LANGUAGE,
#endif
    PROFILE_BOOL_CUSTOM_CA_BUNDLE,
    PROFILE_BOOL_COUNT
} ProfileBoolId;

typedef struct {
    char key[12];
    uint8_t key_length;
    uint8_t grammar;
    size_t offset;
} ProfileBoolRecord;

#define PROFILE_BOOL_RECORD(name, field, format) \
    {name, sizeof(name) - 1u, PROFILE_BOOL_##format, offsetof(TilefinchSettings, field)}
static const ProfileBoolRecord profile_bool_records[PROFILE_BOOL_COUNT] = {
    [PROFILE_BOOL_BLOCK_PAYWALL] =
        PROFILE_BOOL_RECORD("BLOCKPAY", content_blocker_paywall_scripts, OPTIONAL),
    [PROFILE_BOOL_TABS] =
        PROFILE_BOOL_RECORD("TABS", tab_hibernation_enabled, DECIMAL),
    [PROFILE_BOOL_TLS] =
        PROFILE_BOOL_RECORD("TLSSESS", tls_session_persistence, DECIMAL),
    [PROFILE_BOOL_DIAGNOSTICS] =
        PROFILE_BOOL_RECORD("DIAG", save_diagnostic_reports, DIGIT),
#ifdef TILEFINCH_APP_PROVIDER
    [PROFILE_BOOL_DISCOVERY] =
        PROFILE_BOOL_RECORD("DISCOVERY", provider.topics, DIGIT),
#endif
    [PROFILE_BOOL_WIFI_DIAGNOSTICS] =
        PROFILE_BOOL_RECORD("WIFIDIAG", wifi_diagnostics, DIGIT),
#ifdef TILEFINCH_APP_PROVIDER
    [PROFILE_BOOL_CHANNEL_BANNERS] =
        PROFILE_BOOL_RECORD("YTBANNER", provider.channel_banners_hidden, DIGIT),
#endif
    [PROFILE_BOOL_SCRIPT_CACHE] =
        PROFILE_BOOL_RECORD("SCRIPTCACHE", keep_compiled_scripts, DIGIT),
    [PROFILE_BOOL_STORAGE_OFFERS] =
        PROFILE_BOOL_RECORD("STORE", site_storage_offers, DECIMAL),
    [PROFILE_BOOL_RESUME] =
        PROFILE_BOOL_RECORD("RESUME", save_playback_positions, EXACT_ONE),
    [PROFILE_BOOL_PAGE_ARROW_KEYS] =
        PROFILE_BOOL_RECORD("PAGEARROWS", page_arrow_keys, DIGIT),
    [PROFILE_BOOL_HIDE_LINK_HINT] =
        PROFILE_BOOL_RECORD("NOLINKHINT", hide_link_hint, DIGIT),
#ifdef TILEFINCH_APP_PROVIDER
    [PROFILE_BOOL_PROVIDER_CHANNEL_SWITCHING] =
        PROFILE_BOOL_RECORD("YTCHSWITCH", provider.channel_switching, DIGIT),
    [PROFILE_BOOL_PROVIDER_SYSTEM_LANGUAGE] =
        PROFILE_BOOL_RECORD("YTSYSLANG", provider.system_language, DIGIT),
#endif
    [PROFILE_BOOL_CUSTOM_CA_BUNDLE] =
        PROFILE_BOOL_RECORD("CUSTOMCA", custom_ca_bundle, DIGIT)
};
#undef PROFILE_BOOL_RECORD

static TILEFINCH_OUT_OF_LINE bool profile_write_booleans(
    ProfileWriter *writer, const TilefinchSettings *profile,
    ProfileBoolId first, ProfileBoolId last)
{
    for (unsigned i = first; i <= (unsigned) last; i++) {
        const ProfileBoolRecord *record = &profile_bool_records[i];
        bool enabled = *(const bool *) ((const char *) profile + record->offset);
        /* Appended opt-ins default to off; omit them from old profiles. */
        if (!enabled && (record->grammar == PROFILE_BOOL_OPTIONAL
                         || i >= PROFILE_BOOL_PAGE_ARROW_KEYS)) continue;
        char line[sizeof(record->key) + 3u];
        size_t length = record->key_length;
        memcpy(line, record->key, length);
        line[length++] = '\t';
        line[length++] = enabled ? '1' : '0';
        line[length++] = '\n';
        if (!profile_write_bytes(writer, line, length)) return false;
    }
    return true;
}

static TILEFINCH_OUT_OF_LINE bool profile_read_boolean(
    TilefinchSettings *profile, const char *key, const char *value)
{
    for (unsigned i = 0; i < PROFILE_BOOL_COUNT; i++) {
        const ProfileBoolRecord *record = &profile_bool_records[i];
        if (strcmp(key, record->key) != 0) continue;
        bool enabled;
        if (record->grammar == PROFILE_BOOL_DIGIT
            || record->grammar == PROFILE_BOOL_EXACT_ONE) {
            enabled = value[0] == '1' && value[1] == '\0';
            if (!enabled && record->grammar == PROFILE_BOOL_DIGIT
                && !(value[0] == '0' && value[1] == '\0')) return true;
        } else {
            enabled = strtoul(value, NULL, 10) != 0;
        }
        *(bool *) ((char *) profile + record->offset) = enabled;
        return true;
    }
    return false;
}

#ifndef TILEFINCH_APP_PROVIDER
/* A desktop build doesn't know the device provider's record names. Preserve
   its small numeric options without interpreting them or copying free text.
   A profile we cannot hold is unavailable, not damaged: never retire it. */
static bool profile_keep_scalar(TilefinchSettings *profile, const char *key, const char *value)
{
    if (value[0] < '0' || value[0] > '9' || value[1] || !key[0]
        || key[strspn(key, "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_")]) return true;
    size_t used = strlen(profile->app_scalars), length = strlen(key);
    if (sizeof(profile->app_scalars) - used < 4
        || length > sizeof(profile->app_scalars) - used - 4) return false;
    char *record = profile->app_scalars + used;
    memcpy(record, key, length);
    record[length++] = '\t';
    record[length++] = value[0];
    record[length++] = '\n';
    record[length] = '\0';
    return true;
}
#endif

/* The profile body: everything before the END footer. */
static bool profile_serialize(ProfileWriter *writer,
                              const TilefinchSettings *profile)
{
    /*
     * Compatibility contract: record kinds and existing field positions are
     * stable; new scalar fields are appended only. Readers accept missing
     * trailing fields and ignore unknown trailing fields/record kinds. This
     * lets an older A/B slot read a profile last written by a newer slot
     * after rollback without rejecting or shifting established settings.
     */
    bool ok = profile_writef(
        writer,
        "TILEFINCH_PROFILE\t1\n"
        "UI\t%u\t%u\t%u\t%u\t%u\t%u\t%u\t%u\t%u\t%u\t%u\n",
        profile->ui_scale, profile->page_font_percent,
        profile->history_enabled ? 1u : 0u,
        (unsigned) profile->search_engine,
        profile->restore_last_page ? 1u : 0u,
        profile->adaptive_voice_memory ? 1u : 0u,
        profile->analog_cursor_enabled ? 1u : 0u,
        (unsigned) profile->color_mode,
        profile->custom_homepage_enabled ? 1u : 0u,
        profile->experimental_voice_input ? 1u : 0u,
        (unsigned) profile->text_entry_mode);
    if (ok) {
        ok = profile_writef(
            writer, "THEME\t%u\n",
            (unsigned) profile->chrome_theme);
    }
    if (ok) {
        ok = profile_writef(
            writer, "THEME_FILE\t%s\n", profile->chrome_theme_file);
    }
    if (ok) {
        ok = profile_writef(
            writer, "DATA\t%u\t%u\t%u\n",
            profile->persistent_cache_mb,
            profile->persist_local_storage ? 1u : 0u,
            profile->live_cache_kib);
    }
    if (ok) {
        /* Fields are append-only: old binaries ignore a suffix and newer
           binaries supply defaults for a missing suffix. */
        ok = profile_writef(
            writer, "MEDIA\t%u\t%u\t%u\t%u\t%u\t%u\t%u\n",
            (unsigned) profile->provider.quality,
            profile->resume_offline_downloads ? 1u : 0u,
            profile->video_scaling_sharp ? 1u : 0u,
            profile->video_startup_buffering ? 1u : 0u,
            profile->provider.compact_results ? 1u : 0u,
            profile->provider.audio_only ? 1u : 0u,
            profile->rotate_hint_always ? 1u : 0u);
    }
    if (ok) {
        /* Separate append-only record: older A/B slots ignore it and retain
           their historical system-language behavior. */
        ok = profile_writef(writer, "VIDLANG\t%u\t%u\t%u\n",
                     (unsigned) profile->video_language,
                     (unsigned) profile->subtitle_language,
                     (unsigned) profile->alternate_language);
    }
    if (ok) {
        ok = profile_writef(writer, "SUBSTYLE\t%u\t%u\n",
                     (unsigned) profile->subtitle_size,
                     (unsigned) profile->subtitle_background);
    }
    if (ok) {
        /* Independent of browser input: this mapping is consulted only after
           the explicit page-control handoff. */
        ok = profile_writef(writer, "GAMEPAD\t%u\n",
                     (unsigned) profile->gamepad_face_mapping);
    }
    if (ok) {
        ok = profile_writef(
            writer, "BLOCK\t%u\t%u\n",
            (unsigned) profile->content_blocker_mode,
            profile->content_blocker_cosmetic_hiding ? 1u : 0u);
    }
    /* Its own record, written only when on: an older build reading a
       profile ignores it, and the default profile's bytes stay as they
       were. */
    if (ok) {
        ok = profile_write_booleans(
            writer, profile, PROFILE_BOOL_BLOCK_PAYWALL, PROFILE_BOOL_TABS);
    }
    if (ok) {
        ok = profile_writef(
            writer, "UPDCHK\t%u\t%llu\t%llu\n",
            profile->update_check_enabled ? 1u : 0u,
            (unsigned long long) profile->update_check_last_unix,
            (unsigned long long)
                profile->update_check_available_sequence);
    }
    if (ok) {
        /* Append-only: old builds ignore the channel and stay stable. */
        ok = profile_writef(writer, "UPDCHAN\t%u\n",
                     (unsigned) profile->update_channel);
    }
    if (ok) {
        /* Optional installed components are selected independently of their
           on-disk presence. Missing packs degrade to the embedded fallback. */
        ok = profile_writef(writer, "UILANG\t%u\n", (unsigned)profile->ui_language);
    }
    if (ok) {
        ok = profile_writef(writer, "GLYPHS\t%u\t%u\n",
                     (unsigned) profile->glyph_language,
                     profile->color_emoji ? 1u : 0u);
    }
    if (ok && (profile->glyph_offer_declined_mask != 0
               || profile->glyph_offers_off)) {
        /* Append-only, written only once an offer was declined or turned
           off: older builds ignore the key and never show the offer. */
        ok = profile_writef(writer, "GLYPHASK\t%u\t%u\n",
                     (unsigned) profile->glyph_offer_declined_mask,
                     profile->glyph_offers_off ? 1u : 0u);
    }
    if (ok) {
        /* Independent global page policies. This is a separate append-only
           record so older builds safely ignore it. */
        ok = profile_writef(
            writer, "POLICY\t%u\t%u\n",
            profile->javascript_enabled ? 1u : 0u,
            profile->site_data_allowed ? 1u : 0u);
    }
    if (ok) {
        ok = profile_write_booleans(
            writer, profile, PROFILE_BOOL_TLS, PROFILE_BOOL_WIFI_DIAGNOSTICS);
    }
#ifdef TILEFINCH_APP_PROVIDER
    if (ok) {
        /* Append-only; marks MEDIA field 5 as a choice made with Compact as
           the default, so the load keeps it. */
        ok = profile_writef(writer, "YTRESULTS\t1\n");
    }
    if (ok) {
        /* Append-only; a profile without it shows channel banners. */
        ok = profile_write_booleans(writer, profile,
            PROFILE_BOOL_CHANNEL_BANNERS, PROFILE_BOOL_CHANNEL_BANNERS);
    }
#endif
    if (ok) {
        /* Append-only; a profile without it reads as 100%. */
        ok = profile_writef(writer, "PAGEZOOM\t%u\n", profile->page_zoom_percent);
    }
    if (ok && profile->screen_timeout_mode != BROWSER_SCREEN_TIMEOUT_SMART)
        ok = profile_writef(writer, "SCREENTIMEOUT\t%u\n",
                            (unsigned) profile->screen_timeout_mode);
    if (ok) ok = profile_write_booleans(writer, profile,
        PROFILE_BOOL_PAGE_ARROW_KEYS, PROFILE_BOOL_COUNT - 1);
#ifdef TILEFINCH_APP_PROVIDER
    if (ok) {
        /* Append-only; Ask is the safe default for old profiles. */
        ok = profile_writef(writer, "YTLOGIN\t%u\n", (unsigned) profile->provider.login_policy);
    }
#endif
    if (ok) {
        /* Append-only and default-off, like DIAG. */
        ok = profile_write_booleans(writer, profile,
            PROFILE_BOOL_SCRIPT_CACHE, PROFILE_BOOL_SCRIPT_CACHE);
    }
    if (ok) {
        ok = profile_writef(writer, "JSDEFAULT\t%u\n",
                     (unsigned) profile->javascript_default_allow_mask);
    }
    for (size_t i = 0;
         ok && i < profile->javascript_disabled_site_count; i++) {
        char encoded[CONTENT_BLOCKER_HOST_LIMIT * 3u];
        ok = profile_encode(
                 profile->javascript_disabled_sites[i], encoded,
                 sizeof(encoded))
            && profile_writef(writer, "JSD\t%s\n", encoded);
    }
    if (ok) {
        ok = profile_write_booleans(writer, profile,
            PROFILE_BOOL_STORAGE_OFFERS, PROFILE_BOOL_STORAGE_OFFERS);
    }
    for (size_t i = 0; ok && i < profile->storage_site_count; i++) {
        char encoded[CONTENT_BLOCKER_HOST_LIMIT * 3u];
        ok = profile_encode(
                 profile->storage_sites[i].origin, encoded, sizeof(encoded))
            && profile_writef(writer, "SS\t%s\t%u\n", encoded,
                       (unsigned) profile->storage_sites[i].policy);
    }
    for (size_t i = 0;
         ok && i < profile->third_party_cookie_allowed_site_count; i++) {
        char encoded[CONTENT_BLOCKER_HOST_LIMIT * 3u];
        ok = profile_encode(
                 profile->third_party_cookie_allowed_sites[i], encoded,
                 sizeof(encoded))
            && profile_writef(writer, "TPC\t%s\n", encoded);
    }
    for (size_t i = 0;
         ok && i < profile->cookie_banner_visible_site_count; i++) {
        char encoded[CONTENT_BLOCKER_HOST_LIMIT * 3u];
        ok = profile_encode(
                 profile->cookie_banner_visible_sites[i], encoded,
                 sizeof(encoded))
            && profile_writef(writer, "CBV\t%s\n", encoded);
    }
    if (ok) {
        /* The fourth field (Basic view fallback) is newer; older readers
           take the leading digit of "auto\tbasic" for Auto Reader. */
        ok = profile_writef(
            writer, "READER\t%u\t%u\t%u\t%u\n",
            (unsigned) profile->reader_font,
            profile->remember_reader_site_scale ? 1u : 0u,
            profile->reader_auto_mode ? 1u : 0u,
            (unsigned) profile->basic_fallback_mode);
    }
    if (ok) {
        /* Append-only: older builds ignore WEB_FONTS, HEAVY and HS records. */
        ok = profile_writef(writer, "WEB_FONTS\t%u\nHEAVY\t%u\n",
                     (unsigned) profile->web_font_mode,
                     (unsigned) profile->heavy_pages_mode);
    }
    if (ok && profile->feed_mode != FEED_AVAILABLE)
        ok = profile_writef(writer, "FEED\t%u\n", (unsigned)profile->feed_mode);
    for (size_t i = 0; ok && i < VIEW_SITE_LIMIT; i++) {
        const ViewOverride *item = &profile->feed_sites[i];
        if (item->host[0]) ok = profile_writef(writer, "FHOST\t%u\t%s\n",
                                               (unsigned)item->mode, item->host);
    }
    if (ok && profile->reading_enabled) {
        ok = profile_writef(writer, "READING\t1\n");
        for (size_t i = 0; ok && i < BROWSER_PROFILE_RESUME_LIMIT; ++i) {
            const ReadingPosition *p = &profile->reading[i];
            if (p->key) ok = profile_writef(writer, "MARK\t%llu\t%d\t%d\n",
                (unsigned long long)p->key, p->y, p->maximum);
        }
    }
    if (ok && profile->image_mode == PAGE_IMAGES_MANUAL)
        ok = profile_writef(writer, "IMAGES\t1\n");
    for (size_t i = 0; ok && i < VIEW_SITE_LIMIT; i++) {
        const ViewOverride *item = &profile->image_sites[i];
        if (item->host[0]) ok = profile_writef(writer, "IHOST\t%u\t%s\n",
                                               (unsigned)item->mode, item->host);
    }
    for (size_t i = 0; ok && i < profile->heavy_site_count; i++) {
        char encoded[CONTENT_BLOCKER_HOST_LIMIT * 3u];
        ok = profile_encode(profile->heavy_sites[i], encoded,
                            sizeof(encoded))
            && profile_writef(writer, "HS\t%s\n", encoded);
    }
    /* Older builds ignore SMEM records. They name visited sites, so they
       are kept only while URL history is on. */
    for (size_t i = 0; ok && profile->history_enabled
         && i < profile->script_memory_site_count; i++) {
        char encoded[CONTENT_BLOCKER_HOST_LIMIT * 3u];
        ok = profile_encode(profile->script_memory_sites[i], encoded,
                            sizeof(encoded))
            && profile_writef(writer, "SMEM\t%s\n", encoded);
    }
    /* Older builds ignore SMEMFULL records; kept as SMEM records are. */
    for (size_t i = 0; ok && profile->history_enabled
         && i < profile->script_memory_full_site_count; i++) {
        char encoded[CONTENT_BLOCKER_HOST_LIMIT * 3u];
        ok = profile_encode(profile->script_memory_full_sites[i], encoded,
                            sizeof(encoded))
            && profile_writef(writer, "SMEMFULL\t%s\n", encoded);
    }
    /* Older builds ignore MIC records. */
    for (size_t i = 0; ok && i < profile->microphone_site_count; i++) {
        char encoded[CONTENT_BLOCKER_HOST_LIMIT * 3u];
        ok = profile_encode(profile->microphone_sites[i].origin, encoded,
                            sizeof(encoded))
            && profile_writef(writer, "MIC\t%s\t%u\n", encoded,
                              (unsigned) profile->microphone_sites[i]
                                  .permission);
    }
    for (size_t i = 0;
         ok && i < profile->reader_site_count; i++) {
        char encoded[CONTENT_BLOCKER_HOST_LIMIT * 3u];
        ok = profile_encode(
                 profile->reader_sites[i].site, encoded, sizeof(encoded))
            && profile_writef(
                   writer, "RS\t%s\t%u\t%u\n", encoded,
                   profile->reader_sites[i].percent,
                   profile->reader_sites[i].always ? 1u : 0u);
    }
    for (size_t i = 0;
         ok && i < profile->content_blocker_allowed_site_count; i++) {
        char encoded[CONTENT_BLOCKER_HOST_LIMIT * 3u];
        ok = profile_encode(
                 profile->content_blocker_allowed_sites[i], encoded,
                 sizeof(encoded))
            && profile_writef(writer, "A\t%s\n", encoded);
    }
    /* Already serialized ASCII; validation rejects all record delimiters. */
    if (ok && profile->search_url[0])
        ok = profile_writef(writer, "SEARCHURL\t%u\t", profile->use_search_url ? 1u : 0u)
            && profile_write_text(writer, profile->search_url)
            && profile_write_text(writer, "\n");
    bool write_shortcuts = profile->quick_search[0] != PROFILE_LEFT_DEFAULT
        || profile->quick_search[1] != QUICK_SEARCH_WIKIPEDIA;
#ifndef TILEFINCH_APP_PROVIDER
    if (ok && profile->app_scalars[0]) ok = profile_write_text(writer, profile->app_scalars);
    write_shortcuts |= profile->explicit_shortcuts;
#endif
    if (ok && write_shortcuts)
        ok = profile_writef(writer, "QUICKSEARCH\t%u\t%u\n",
                            (unsigned)profile->quick_search[0], (unsigned)profile->quick_search[1]);
    for (size_t i = 0; ok && i < profile->bookmark_count; i++)
        ok = profile_write_page(writer, 'B', &profile->bookmarks[i],
                                profile->bookmark_groups[i], profile->home_slots[i]);
    for (size_t i = 0; ok && i < profile->history_count; i++)
        ok = profile_write_page(writer, 'H', &profile->history[i], NULL, 0);
    if (ok) ok = profile_write_booleans(
        writer, profile, PROFILE_BOOL_RESUME, PROFILE_BOOL_RESUME);
    for (size_t i = 0; ok && profile->save_playback_positions
         && i < profile->resume_count; i++)
        ok = profile_writef(
            writer, "R\t%s\t%llu\t%llu\n", profile->resumes[i].video_id,
            (unsigned long long) profile->resumes[i].position_us,
            (unsigned long long) profile->resumes[i].duration_us);
    return ok && writer->ok;
}

bool browser_profile_fingerprint(const TilefinchSettings *profile,
                                 TilefinchSettingsFingerprint *fingerprint)
{
    if (fingerprint != NULL) *fingerprint = (TilefinchSettingsFingerprint) {0};
    if (profile == NULL || fingerprint == NULL) return false;
    ProfileWriter writer;
    profile_writer_init(&writer, NULL);
    if (!profile_serialize(&writer, profile)) return false;
    *fingerprint = (TilefinchSettingsFingerprint) {
        .hash = writer.fingerprint, .length = writer.length
    };
    return true;
}

bool browser_profile_save_fingerprinted(
    const TilefinchSettings *profile, const char *path,
    TilefinchSettingsFingerprint *written)
{
    if (written != NULL) *written = (TilefinchSettingsFingerprint) {0};
    if (!settings_active(profile) || profile->unread != 0
        || path == NULL || path[0] == '\0') return false;
    char temporary[1200], backup[1200];
    if (!tilefinch_platform_transaction_paths(
            path, temporary, backup, sizeof(temporary))) return false;
    FILE *file = store_open(temporary, "wb");
    if (file == NULL) return false;
    ProfileWriter writer;
    profile_writer_init(&writer, file);
    bool ok = profile_serialize(&writer, profile);
    TilefinchSettingsFingerprint body = {
        .hash = writer.fingerprint, .length = writer.length
    };
    /* The footer covers the body only; it is written through the same
       handle, so one create and one sequential write make the file. */
    if (ok) {
        char footer[64];
        int footer_length = snprintf(
            footer, sizeof(footer), "END\t%zu\t%08X\n", writer.length,
            (unsigned) writer.checksum);
        ok = footer_length > 0 && (size_t) footer_length < sizeof(footer)
            && fwrite(footer, 1, (size_t) footer_length, file)
                   == (size_t) footer_length;
    }
    if (!tilefinch_platform_finish_file(file, ok, temporary, path, backup))
        return false;
    if (written != NULL) *written = body;
    return true;
}

bool tilefinch_settings_save(const TilefinchSettings *profile, const char *path)
{
    return browser_profile_save_fingerprinted(profile, path, NULL);
}

/* Damage means the file was read and did not parse; an open, memory or
   read failure says nothing about its contents. */
typedef enum {
    PROFILE_READ_OK, PROFILE_READ_MISSING, PROFILE_READ_DAMAGED,
    PROFILE_READ_UNAVAILABLE
} ProfileRead;

/* Which generation could not be read; KEEP: one read intact later but was
   never adopted, so this run must not replace it. */
enum {
    PROFILE_UNREAD_PRIMARY = 1u, PROFILE_UNREAD_BACKUP = 2u,
    PROFILE_UNREAD_KEEP = 4u
};

/* adopt false only classifies the file and leaves *profile alone. */
static ProfileRead profile_load_internal(
    TilefinchSettings *profile, const char *path, bool load_allowed_sites,
    bool adopt)
{
    FILE *file = store_open(path, "rb");
    if (file == NULL) return errno == ENOENT
        ? PROFILE_READ_MISSING : PROFILE_READ_UNAVAILABLE;
    TilefinchSettings *loaded = budget_calloc_category(
        profile->budget, BUDGET_CATEGORY_SESSION, 1, sizeof(*loaded));
    if (loaded == NULL) {
        fclose(file);
        return PROFILE_READ_UNAVAILABLE;
    }
    *loaded = (TilefinchSettings) {
#ifdef TILEFINCH_HOST_VIEWS
        .owner = profile->owner,
        .activate = profile->activate,
#endif
        .budget = profile->budget,
        .ui_scale = 1,
        .page_font_percent = 100,
        .page_zoom_percent = VIEWPORT_PAGE_ZOOM_DEFAULT,
        .search_engine = BROWSER_SEARCH_DUCKDUCKGO,
        .quick_search = { PROFILE_LEFT_DEFAULT, QUICK_SEARCH_WIKIPEDIA },
        .analog_cursor_enabled = true,
        .live_cache_kib = BROWSER_PROFILE_TRANSIENT_CACHE_KIB,
        .provider.quality = 360u,
        .provider.compact_results = true,
        .subtitle_background = BROWSER_SUBTITLE_BACKGROUND_SHADOW,
        .video_startup_buffering = true,
        .content_blocker_mode = CONTENT_BLOCKER_BASIC,
        .content_blocker_cosmetic_hiding = true,
        .update_check_enabled = true,
        .tls_session_persistence = true,
        .javascript_enabled = true,
        .site_data_allowed = true,
        .site_storage_offers = true
    };
    char line[4096];
    bool header = false;
    bool complete = true;
    bool footer_seen = false;
#ifdef TILEFINCH_APP_PROVIDER
    bool results_choice_seen = false;
#endif
    uint32_t checksum = PROFILE_FNV_OFFSET;
    size_t checksum_length = 0;
    while (fgets(line, sizeof(line), file) != NULL) {
        size_t raw_length = strlen(line);
        bool terminated = raw_length != 0
            && (line[raw_length - 1u] == '\n'
                || line[raw_length - 1u] == '\r');
        if (!terminated) {
            /* Saves terminate every record. A full buffer or unterminated EOF
               is therefore a torn generation, not a shorter valid profile;
               accepting it would silently skip the intact backup. */
            complete = false;
            break;
        }
        if (footer_seen) {
            complete = false;
            break;
        }
        if (strncmp(line, "END\t", 4) == 0) {
            char footer[64];
            if (raw_length >= sizeof(footer)) {
                complete = false;
                break;
            }
            memcpy(footer, line, raw_length + 1u);
            footer[strcspn(footer, "\r\n")] = '\0';
            size_t expected_length = 0;
            unsigned expected_checksum = 0;
            char extra = '\0';
            if (sscanf(footer, "END\t%zu\t%8X%c", &expected_length,
                       &expected_checksum, &extra) != 2
                || expected_length != checksum_length
                || expected_checksum != checksum) {
                complete = false;
                break;
            }
            footer_seen = true;
            continue;
        }
        if (raw_length > PROFILE_FILE_LIMIT - checksum_length) {
            complete = false;
            break;
        }
        checksum = profile_checksum_update(
            checksum, (const unsigned char *) line, raw_length);
        checksum_length += raw_length;
        line[strcspn(line, "\r\n")] = '\0';
        if (!header) {
            header = strcmp(line, "TILEFINCH_PROFILE\t1") == 0;
            if (!header) break;
            continue;
        }
        char *first = strchr(line, '\t');
        if (first == NULL) continue;
        *first++ = '\0';
        char *second = strchr(first, '\t');
        if (second != NULL) *second++ = '\0';
        if (strcmp(line, "UI") == 0 && second != NULL) {
            char *third = strchr(second, '\t');
            if (third == NULL) continue;
            *third++ = '\0';
            char *fourth = strchr(third, '\t');
            if (fourth != NULL) *fourth++ = '\0';
            char *fifth = fourth == NULL ? NULL : strchr(fourth, '\t');
            if (fifth != NULL) *fifth++ = '\0';
            char *sixth = fifth == NULL ? NULL : strchr(fifth, '\t');
            if (sixth != NULL) *sixth++ = '\0';
            char *seventh = sixth == NULL ? NULL : strchr(sixth, '\t');
            if (seventh != NULL) *seventh++ = '\0';
            char *eighth =
                seventh == NULL ? NULL : strchr(seventh, '\t');
            if (eighth != NULL) *eighth++ = '\0';
            char *ninth =
                eighth == NULL ? NULL : strchr(eighth, '\t');
            if (ninth != NULL) *ninth++ = '\0';
            char *tenth =
                ninth == NULL ? NULL : strchr(ninth, '\t');
            if (tenth != NULL) *tenth++ = '\0';
            char *eleventh =
                tenth == NULL ? NULL : strchr(tenth, '\t');
            if (eleventh != NULL) *eleventh++ = '\0';
            unsigned scale = (unsigned) strtoul(first, NULL, 10);
            unsigned font = (unsigned) strtoul(second, NULL, 10);
            loaded->ui_scale = scale >= 2u ? 2u : 1u;
            loaded->page_font_percent =
                profile_valid_percent(font) ? font : 100u;
            loaded->history_enabled =
                strtoul(third, NULL, 10) != 0;
            if (fourth != NULL) {
                BrowserSearchEngine engine =
                    (BrowserSearchEngine) strtoul(fourth, NULL, 10);
                if (browser_search_engine_valid(engine) && engine != BROWSER_SEARCH_CUSTOM)
                    loaded->search_engine = engine;
            }
            if (fifth != NULL)
                loaded->restore_last_page =
                    strtoul(fifth, NULL, 10) != 0;
            if (sixth != NULL)
                loaded->adaptive_voice_memory =
                    strtoul(sixth, NULL, 10) != 0;
            if (seventh != NULL)
                loaded->analog_cursor_enabled =
                    strtoul(seventh, NULL, 10) != 0;
            if (eighth != NULL) {
                BrowserColorMode mode =
                    (BrowserColorMode) strtoul(eighth, NULL, 10);
                if (profile_valid_color_mode(mode))
                    loaded->color_mode = mode;
            }
            if (ninth != NULL)
                loaded->custom_homepage_enabled =
                    strtoul(ninth, NULL, 10) != 0;
            if (tenth != NULL)
                loaded->experimental_voice_input =
                    strtoul(tenth, NULL, 10) != 0;
            if (eleventh != NULL) {
                BrowserTextEntryMode mode =
                    (BrowserTextEntryMode) strtoul(eleventh, NULL, 10);
                if (profile_valid_text_entry_mode(mode))
                    loaded->text_entry_mode = mode;
            }
        } else if (strcmp(line, "THEME") == 0) {
            BrowserChromeTheme theme =
                (BrowserChromeTheme) strtoul(first, NULL, 10);
            if (profile_valid_chrome_theme(theme))
                loaded->chrome_theme = theme;
        } else if (strcmp(line, "THEME_FILE") == 0) {
            if (profile_valid_theme_filename(first))
                snprintf(loaded->chrome_theme_file,
                         sizeof(loaded->chrome_theme_file), "%s", first);
        } else if (strcmp(line, "DATA") == 0 && second != NULL) {
            char *third = strchr(second, '\t');
            if (third != NULL) *third++ = '\0';
            unsigned cache_mb = (unsigned) strtoul(first, NULL, 10);
            loaded->persistent_cache_mb =
                profile_valid_cache_mb(cache_mb) ? cache_mb : 0u;
            loaded->persist_local_storage =
                strtoul(second, NULL, 10) != 0;
            if (third != NULL) {
                unsigned live_kib = (unsigned) strtoul(third, NULL, 10);
                if (profile_valid_live_cache_kib(live_kib))
                    loaded->live_cache_kib = live_kib;
            }
        } else if (strcmp(line, "MEDIA") == 0) {
            char *third = second == NULL ? NULL : strchr(second, '\t');
            if (third != NULL) *third++ = '\0';
            char *fourth = third == NULL ? NULL : strchr(third, '\t');
            if (fourth != NULL) *fourth++ = '\0';
            char *fifth = fourth == NULL ? NULL : strchr(fourth, '\t');
            if (fifth != NULL) *fifth++ = '\0';
            char *sixth = fifth == NULL ? NULL : strchr(fifth, '\t');
            if (sixth != NULL) *sixth++ = '\0';
            char *seventh = sixth == NULL ? NULL : strchr(sixth, '\t');
            if (seventh != NULL) *seventh++ = '\0';
            unsigned quality =
                (unsigned) strtoul(first, NULL, 10);
            if (profile_valid_provider_quality(quality))
                loaded->provider.quality = quality;
            if (second != NULL)
                loaded->resume_offline_downloads =
                    strtoul(second, NULL, 10) != 0;
            if (third != NULL) {
                BrowserVideoScaling scaling =
                    (BrowserVideoScaling) strtoul(third, NULL, 10);
                if (profile_valid_video_scaling(scaling))
                    loaded->video_scaling_sharp =
                        scaling == BROWSER_VIDEO_SCALING_SHARP;
            }
            if (fourth != NULL)
                loaded->video_startup_buffering =
                    strtoul(fourth, NULL, 10) != 0;
            if (fifth != NULL)
                loaded->provider.compact_results =
                    strtoul(fifth, NULL, 10) != 0;
            if (sixth != NULL)
                loaded->provider.audio_only =
                    strtoul(sixth, NULL, 10) != 0;
            if (seventh != NULL)
                loaded->rotate_hint_always = strtoul(seventh, NULL, 10) != 0;
        } else if (strcmp(line, "VIDLANG") == 0) {
            BrowserVideoLanguage language =
                (BrowserVideoLanguage) strtoul(first, NULL, 10);
            if (profile_valid_video_language(language))
                loaded->video_language = language;
            if (second != NULL) {
                char *third = strchr(second, '\t');
                if (third != NULL) *third++ = '\0';
                BrowserSubtitleLanguage subtitle =
                    (BrowserSubtitleLanguage) strtoul(second, NULL, 10);
                if (profile_valid_subtitle_language(subtitle))
                    loaded->subtitle_language = subtitle;
                if (third != NULL) {
                    BrowserAlternateLanguage alternate =
                        (BrowserAlternateLanguage) strtoul(third, NULL, 10);
                    if (profile_valid_alternate_language(alternate))
                        loaded->alternate_language = alternate;
                }
            }
        } else if (strcmp(line, "GAMEPAD") == 0) {
            TilefinchGamepadFaceMapping mapping =
                (TilefinchGamepadFaceMapping) strtoul(first, NULL, 10);
            if (profile_valid_gamepad_face_mapping(mapping))
                loaded->gamepad_face_mapping = mapping;
        } else if (strcmp(line, "SUBSTYLE") == 0) {
            BrowserSubtitleSize size =
                (BrowserSubtitleSize) strtoul(first, NULL, 10);
            if (profile_valid_subtitle_size(size))
                loaded->subtitle_size = size;
            if (second != NULL) {
                BrowserSubtitleBackground background =
                    (BrowserSubtitleBackground) strtoul(second, NULL, 10);
                if (profile_valid_subtitle_background(background))
                    loaded->subtitle_background = background;
            }
        } else if (strcmp(line, "BLOCK") == 0) {
            ContentBlockerMode mode =
                (ContentBlockerMode) strtoul(first, NULL, 10);
            if (profile_valid_content_blocker_mode(mode))
                loaded->content_blocker_mode = mode;
            if (second != NULL)
                loaded->content_blocker_cosmetic_hiding =
                    strtoul(second, NULL, 10) != 0;
        } else if (strcmp(line, "STATS") == 0) {
            /* Older profiles persisted this cosmetic lifetime counter. It is
               now session-only so blocking a request never dirties the card. */
            continue;
#ifdef TILEFINCH_APP_PROVIDER
        } else if (strcmp(line, "YTRESULTS") == 0) {
            results_choice_seen = strcmp(first, "1") == 0;
#endif
        } else if (strcmp(line, "PAGEZOOM") == 0) {
            char *end = NULL;
            unsigned long zoom = strtoul(first, &end, 10);
            if (end != first && *end == '\0' && zoom <= UINT_MAX
                && viewport_page_zoom_valid((unsigned) zoom))
                loaded->page_zoom_percent = (unsigned) zoom;
        } else if (strcmp(line, "SCREENTIMEOUT") == 0) {
            if (first[0] >= '0' && first[0] < '0' + BROWSER_SCREEN_TIMEOUT_MODE_COUNT
                && first[1] == '\0')
                loaded->screen_timeout_mode = (uint8_t) (first[0] - '0');
        } else if (strcmp(line, "WAVE") == 0) {
            /* The retired wave background's record. Older profiles carry
               it; it is read and ignored, and no longer written. */
            continue;
        } else if (strcmp(line, "POLICY") == 0 && second != NULL) {
            loaded->javascript_enabled = strtoul(first, NULL, 10) != 0;
            loaded->site_data_allowed = strtoul(second, NULL, 10) != 0;
#ifdef TILEFINCH_APP_PROVIDER
        } else if (strcmp(line, "YTLOGIN") == 0) {
            if (strlen(first) == 1u && first[0] >= '0' && first[0] <= '2')
                loaded->provider.login_policy = (uint8_t) (first[0] - '0');
#endif
        } else if (strcmp(line, "JSDEFAULT") == 0) {
            /* Only the defined bit is admitted; malformed/future records
               retain the safe default rather than granting an exception. */
            if (strcmp(first, "0") == 0 || strcmp(first, "1") == 0)
                loaded->javascript_default_allow_mask = (uint32_t) (first[0] - '0');
        } else if (strcmp(line, "WEB_FONTS") == 0) {
            if (first[0] >= '0' && first[0] < '0' + WEB_FONTS_MODE_COUNT
                && first[1] == '\0')
                loaded->web_font_mode = (WebFontMode) (first[0] - '0');
        } else if (!strcmp(line, "READING")) {
            tilefinch_settings_set_reading_enabled(loaded, !strcmp(first, "1"));
        } else if (!strcmp(line, "MARK") && loaded->reading_enabled && second) {
            char *third = strchr(second, '\t');
            if (!third) continue;
            *third++ = '\0';
            char *end;
            uint64_t key = strtoull(first, &end, 10);
            if (!key || *end || *first == '-') continue;
            unsigned long y = strtoul(second, &end, 10);
            if (!y || *end || y > INT_MAX) continue;
            unsigned long maximum = strtoul(third, &end, 10);
            if (*end || maximum > INT_MAX || y >= maximum) continue;
            for (size_t i = 0; i < BROWSER_PROFILE_RESUME_LIMIT; i++) {
                if (loaded->reading[i].key == key) break;
                if (!loaded->reading[i].key) {
                    loaded->reading[i] = (ReadingPosition){key, (int)y, (int)maximum};
                    break;
                }
            }
        } else if (!strcmp(line, "IMAGES") || !strcmp(line, "IHOST")) {
            if ((first[0] == '0' || first[0] == '1') && !first[1]) {
                PageImageMode mode = (PageImageMode)(first[0] - '0');
                if (!strcmp(line, "IMAGES")) loaded->image_mode = mode;
                else if (second && strlen(second) < sizeof(loaded->image_sites[0].host)) {
                    char url[128];
                    snprintf(url, sizeof(url), "https://%s/", second);
                    (void)tilefinch_settings_set_image_mode(loaded, url, mode);
                }
            }
        } else if (!strcmp(line, "FEED") || !strcmp(line, "FHOST")) {
            if (first[0] >= '0' && first[0] <= '2' && !first[1]) {
                FeedMode mode = (FeedMode)(first[0] - '0');
                if (!strcmp(line, "FEED")) loaded->feed_mode = mode;
                else if (second && strlen(second) < sizeof(loaded->feed_sites[0].host)) {
                    char url[128];
                    snprintf(url, sizeof(url), "https://%s/", second);
                    (void)tilefinch_settings_set_feed_mode(loaded, url, mode);
                }
            }
        } else if (strcmp(line, "HEAVY") == 0) {
            unsigned long mode = strtoul(first, NULL, 10);
            if (mode < (unsigned long) BROWSER_HEAVY_PAGES_MODE_COUNT)
                loaded->heavy_pages_mode = (BrowserHeavyPagesMode) mode;
        } else if (strcmp(line, "HS") == 0
                   && loaded->heavy_site_count
                          < BROWSER_PROFILE_HEAVY_SITE_LIMIT) {
            char *site = loaded->heavy_sites[loaded->heavy_site_count];
            if (profile_decode(first, site, CONTENT_BLOCKER_HOST_LIMIT)
                && profile_valid_block_site(site)) {
                bool duplicate = false;
                for (size_t i = 0; i < loaded->heavy_site_count; i++) {
                    if (strcmp(loaded->heavy_sites[i], site) == 0) {
                        duplicate = true;
                        break;
                    }
                }
                if (!duplicate) loaded->heavy_site_count++;
                else memset(site, 0, CONTENT_BLOCKER_HOST_LIMIT);
            } else {
                memset(site, 0, CONTENT_BLOCKER_HOST_LIMIT);
            }
        } else if (strcmp(line, "MIC") == 0 && second != NULL
                   && loaded->microphone_site_count
                          < BROWSER_PROFILE_SECURITY_SITE_LIMIT) {
            BrowserMicrophoneSite *site =
                &loaded->microphone_sites[loaded->microphone_site_count];
            unsigned permission = (unsigned) strtoul(second, NULL, 10);
            char normalized[CONTENT_BLOCKER_HOST_LIMIT];
            bool kept = profile_decode(first, site->origin,
                                       sizeof(site->origin))
                && tilefinch_url_origin(site->origin, normalized,
                                        sizeof(normalized))
                && strcmp(normalized, site->origin) == 0
                && (permission == MEDIA_CAPTURE_PERMISSION_GRANTED
                    || permission == MEDIA_CAPTURE_PERMISSION_DENIED);
            for (size_t i = 0; kept && i < loaded->microphone_site_count; i++)
                kept = strcmp(loaded->microphone_sites[i].origin,
                              site->origin) != 0;
            if (kept) {
                site->permission = (uint8_t) permission;
                loaded->microphone_site_count++;
            } else {
                memset(site, 0, sizeof(*site));
            }
        } else if (strcmp(line, "SMEM") == 0
                   && loaded->script_memory_site_count
                          < BROWSER_PROFILE_SCRIPT_MEMORY_SITE_LIMIT) {
            char *site =
                loaded->script_memory_sites[loaded->script_memory_site_count];
            bool kept = profile_decode(first, site, CONTENT_BLOCKER_HOST_LIMIT)
                && profile_valid_block_site(site);
            for (size_t i = 0; kept && i < loaded->script_memory_site_count;
                 i++)
                kept = strcmp(loaded->script_memory_sites[i], site) != 0;
            if (kept) loaded->script_memory_site_count++;
            else memset(site, 0, CONTENT_BLOCKER_HOST_LIMIT);
        } else if (strcmp(line, "SMEMFULL") == 0
                   && loaded->script_memory_full_site_count
                          < BROWSER_PROFILE_SCRIPT_MEMORY_SITE_LIMIT) {
            char *site = loaded->script_memory_full_sites[
                loaded->script_memory_full_site_count];
            bool kept = profile_decode(first, site, CONTENT_BLOCKER_HOST_LIMIT)
                && profile_valid_block_site(site);
            for (size_t i = 0;
                 kept && i < loaded->script_memory_full_site_count; i++)
                kept = strcmp(loaded->script_memory_full_sites[i], site) != 0;
            if (kept) loaded->script_memory_full_site_count++;
            else memset(site, 0, CONTENT_BLOCKER_HOST_LIMIT);
        } else if (strcmp(line, "JSD") == 0
                   && loaded->javascript_disabled_site_count
                          < BROWSER_PROFILE_JAVASCRIPT_SITE_LIMIT) {
            char *site = loaded->javascript_disabled_sites[
                loaded->javascript_disabled_site_count];
            if (profile_decode(first, site, CONTENT_BLOCKER_HOST_LIMIT)
                && profile_valid_block_site(site)) {
                bool duplicate = false;
                for (size_t i = 0;
                     i < loaded->javascript_disabled_site_count; i++) {
                    if (strcmp(
                            loaded->javascript_disabled_sites[i], site)
                        == 0) {
                        duplicate = true;
                        break;
                    }
                }
                if (!duplicate) loaded->javascript_disabled_site_count++;
            }
        } else if (strcmp(line, "MIXED") == 0) {
            /* Legacy releases persisted this compatibility grant. It is now
               session-only, so accepting an old record must not silently
               restore a durable HTTPS downgrade exception. */
            continue;
        } else if (strcmp(line, "SS") == 0 && second != NULL
                   && loaded->storage_site_count
                          < BROWSER_PROFILE_STORAGE_SITE_LIMIT) {
            BrowserStorageSite *site =
                &loaded->storage_sites[loaded->storage_site_count];
            unsigned policy = (unsigned) strtoul(second, NULL, 10);
            char normalized[CONTENT_BLOCKER_HOST_LIMIT];
            if (profile_decode(first, site->origin, sizeof(site->origin))
                && tilefinch_url_origin(site->origin, normalized,
                                        sizeof(normalized))
                && strcmp(normalized, site->origin) == 0
                && (policy == BROWSER_SITE_STORAGE_STICK
                    || policy == BROWSER_SITE_STORAGE_MEMORY_ONLY)) {
                bool duplicate = false;
                for (size_t i = 0; i < loaded->storage_site_count; i++)
                    if (strcmp(loaded->storage_sites[i].origin,
                               site->origin) == 0) duplicate = true;
                if (!duplicate) {
                    site->policy = (BrowserSiteStoragePolicy) policy;
                    loaded->storage_site_count++;
                }
            }
        } else if (strcmp(line, "TPC") == 0) {
            char (*sites)[CONTENT_BLOCKER_HOST_LIMIT] =
                loaded->third_party_cookie_allowed_sites;
            size_t *count = &loaded->third_party_cookie_allowed_site_count;
            if (*count < BROWSER_PROFILE_SECURITY_SITE_LIMIT) {
                char site[CONTENT_BLOCKER_HOST_LIMIT];
                if (profile_decode(first, site, sizeof(site))
                    && profile_valid_block_site(site)) {
                    bool duplicate = false;
                    for (size_t i = 0; i < *count; i++)
                        if (strcmp(sites[i], site) == 0) duplicate = true;
                    if (!duplicate)
                        snprintf(sites[(*count)++], sizeof(sites[0]),
                                 "%s", site);
                }
            }
        } else if (strcmp(line, "CBV") == 0) {
            char (*sites)[CONTENT_BLOCKER_HOST_LIMIT] =
                loaded->cookie_banner_visible_sites;
            size_t *count = &loaded->cookie_banner_visible_site_count;
            if (*count < BROWSER_PROFILE_SECURITY_SITE_LIMIT) {
                char site[CONTENT_BLOCKER_HOST_LIMIT];
                if (profile_decode(first, site, sizeof(site))
                    && profile_valid_block_site(site)) {
                    bool duplicate = false;
                    for (size_t i = 0; i < *count; i++)
                        if (strcmp(sites[i], site) == 0) duplicate = true;
                    if (!duplicate)
                        snprintf(sites[(*count)++], sizeof(sites[0]),
                                 "%s", site);
                }
            }
        } else if (strcmp(line, "UPDCHK") == 0) {
            loaded->update_check_enabled =
                strtoul(first, NULL, 10) != 0;
            if (second != NULL) {
                char *third = strchr(second, '\t');
                if (third != NULL) *third++ = '\0';
                loaded->update_check_last_unix =
                    strtoull(second, NULL, 10);
                if (third != NULL)
                    loaded->update_check_available_sequence =
                        strtoull(third, NULL, 10);
            }
        } else if (strcmp(line, "UPDCHAN") == 0) {
            BrowserUpdateChannel channel =
                (BrowserUpdateChannel) strtoul(first, NULL, 10);
            if (profile_valid_update_channel(channel))
                loaded->update_channel = channel;
        } else if (strcmp(line, "UILANG") == 0) {
            unsigned long language = strtoul(first, NULL, 10);
            if (language < TILEFINCH_UI_LANGUAGE_COUNT)
                loaded->ui_language = (uint8_t)language;
        } else if (strcmp(line, "GLYPHS") == 0) {
            BrowserGlyphLanguage language =
                (BrowserGlyphLanguage) strtoul(first, NULL, 10);
            if (profile_valid_glyph_language(language))
                loaded->glyph_language = language;
            if (second != NULL)
                loaded->color_emoji = strtoul(second, NULL, 10) != 0;
        } else if (strcmp(line, "GLYPHASK") == 0) {
            unsigned long mask = strtoul(first, NULL, 10);
            loaded->glyph_offer_declined_mask = (uint16_t) (
                mask & ((1ul << TILEFINCH_GLYPH_PACK_COUNT) - 1ul));
            if (second != NULL)
                loaded->glyph_offers_off = strtoul(second, NULL, 10) != 0;
        } else if (strcmp(line, "READER") == 0 && second != NULL) {
            char *third = strchr(second, '\t');
            if (third != NULL) *third++ = '\0';
            BrowserReaderFont font =
                (BrowserReaderFont) strtoul(first, NULL, 10);
            if (profile_valid_reader_font(font)) loaded->reader_font = font;
            loaded->remember_reader_site_scale =
                strtoul(second, NULL, 10) != 0;
            char *fourth = third == NULL ? NULL : strchr(third, '\t');
            if (fourth != NULL) *fourth++ = '\0';
            if (third != NULL)
                loaded->reader_auto_mode = strtoul(third, NULL, 10) != 0;
            if (fourth != NULL) {
                unsigned long mode = strtoul(fourth, NULL, 10);
                if (mode < (unsigned long) BROWSER_BASIC_FALLBACK_MODE_COUNT)
                    loaded->basic_fallback_mode =
                        (BrowserBasicFallbackMode) mode;
            }
            if (!loaded->remember_reader_site_scale) {
                loaded->reader_site_count = 0;
                memset(loaded->reader_sites, 0, sizeof(loaded->reader_sites));
            }
        } else if (strcmp(line, "RS") == 0 && second != NULL
                   && loaded->reader_site_count
                          < BROWSER_PROFILE_READER_SITE_LIMIT) {
            BrowserReaderSiteScale *scale =
                &loaded->reader_sites[loaded->reader_site_count];
            char *always = strchr(second, '\t');
            if (always != NULL) *always++ = '\0';
            unsigned percent = (unsigned) strtoul(second, NULL, 10);
            if (profile_decode(first, scale->site, sizeof(scale->site))
                && profile_valid_block_site(scale->site)
                && profile_valid_percent(percent)) {
                bool duplicate = false;
                for (size_t i = 0; i < loaded->reader_site_count; i++) {
                    if (strcmp(loaded->reader_sites[i].site, scale->site) == 0) {
                        duplicate = true;
                        break;
                    }
                }
                if (!duplicate) {
                    scale->percent = percent;
                    scale->always = always != NULL
                        && strtoul(always, NULL, 10) != 0;
                    if (!loaded->remember_reader_site_scale
                        && !scale->always) continue;
                    loaded->reader_site_count++;
                }
            }
        } else if (load_allowed_sites && strcmp(line, "A") == 0
                   && loaded->content_blocker_allowed_site_count
                          < CONTENT_BLOCKER_ALLOW_SITE_LIMIT) {
            char *site = loaded->content_blocker_allowed_sites[
                loaded->content_blocker_allowed_site_count];
            if (profile_decode(first, site, CONTENT_BLOCKER_HOST_LIMIT)
                && profile_valid_block_site(site)) {
                bool duplicate = false;
                for (size_t i = 0;
                     i < loaded->content_blocker_allowed_site_count; i++) {
                    if (strcmp(
                            loaded->content_blocker_allowed_sites[i], site)
                            == 0) {
                        duplicate = true;
                        break;
                    }
                }
                if (!duplicate)
                    loaded->content_blocker_allowed_site_count++;
            }
        } else if (!strcmp(line, "SEARCHURL") && second) {
            if ((!strcmp(first, "0") || !strcmp(first, "1"))
                && tilefinch_settings_set_search_url(loaded, second))
                loaded->use_search_url = *second && first[0] == '1';
        } else if (!strcmp(line, "QUICKSEARCH") && second) {
            if (first[0] && !first[1] && second[0] && !second[1]) {
#ifndef TILEFINCH_APP_PROVIDER
                loaded->explicit_shortcuts = true;
#endif
                tilefinch_settings_set_quick_search(loaded, false, (BrowserQuickSearch)(first[0] - '0'));
                tilefinch_settings_set_quick_search(loaded, true, (BrowserQuickSearch)(second[0] - '0'));
            }
        } else if ((strcmp(line, "B") == 0
                    || strcmp(line, "H") == 0)
                   && second != NULL) {
            TilefinchSettingsPage page = {0};
            char *visits = strchr(second, '\t');
            if (visits != NULL) *visits++ = '\0';
            if (!profile_decode(
                    first, page.url, sizeof(page.url))
                || !profile_decode(
                    second, page.title, sizeof(page.title)))
                continue;
            unsigned parsed_visits = visits == NULL
                ? 1u : (unsigned) strtoul(visits, NULL, 10);
            page.visits = (uint16_t) (parsed_visits == 0 ? 1u
                : (parsed_visits > UINT16_MAX ? UINT16_MAX
                                              : parsed_visits));
            if (line[0] == 'B'
                && loaded->bookmark_count
                       < BROWSER_PROFILE_BOOKMARK_LIMIT) {
                /* Older writers end at the visit count. An invalid optional
                   group must never cause a saved address to disappear. */
                char *group = visits ? strchr(visits, '\t') : NULL;
                if (group) {
                    char *extra = strchr(++group, '\t');
                    if (extra) {
                        *extra++ = '\0';
                        if (*extra >= '1' && *extra <= '0' + BROWSER_PROFILE_HOME_LIMIT && !extra[1]
                            && !memchr(loaded->home_slots, *extra - '0', loaded->bookmark_count))
                            loaded->home_slots[loaded->bookmark_count] = (uint8_t)(*extra - '0');
                    }
                    char *name = loaded->bookmark_groups[loaded->bookmark_count];
                    if (!profile_decode(group, name, BROWSER_PROFILE_BOOKMARK_GROUP_LIMIT))
                        name[0] = '\0';
                }
                loaded->bookmarks[loaded->bookmark_count++] = page;
            } else if (line[0] == 'H'
                       && loaded->history_count
                              < BROWSER_PROFILE_HISTORY_LIMIT) {
                loaded->history[loaded->history_count++] = page;
            }
        } else if (strcmp(line, "R") == 0 && second != NULL
                   && loaded->resume_count
                          < BROWSER_PROFILE_RESUME_LIMIT) {
            char *third = strchr(second, '\t');
            if (third == NULL) continue;
            *third++ = '\0';
            TilefinchSettingsResume *resume =
                &loaded->resumes[loaded->resume_count];
            profile_copy(
                resume->video_id, sizeof(resume->video_id), first);
            resume->position_us = strtoull(second, NULL, 10);
            resume->duration_us = strtoull(third, NULL, 10);
            loaded->resume_count++;
        } else if (!profile_read_boolean(loaded, line, first)) {
#ifndef TILEFINCH_APP_PROVIDER
            if (!second && !profile_keep_scalar(loaded, line, first)) {
                fclose(file);
                budget_free(profile->budget, loaded);
                return PROFILE_READ_UNAVAILABLE;
            }
#endif
        }
    }
    bool read_ok = !ferror(file);
    bool closed = fclose(file) == 0;
    bool ok = closed && header && complete && footer_seen && read_ok;
    if (ok && adopt) {
#ifdef TILEFINCH_APP_PROVIDER
        /* Builds before Compact became the default always wrote Detailed
           into MEDIA field 5, so it is a choice only once YTRESULTS says so;
           without it the profile moves to Compact. */
        if (!results_choice_seen) loaded->provider.compact_results = true;
#endif
        if (!loaded->save_playback_positions)
            (void) tilefinch_settings_clear_playback_positions(loaded);
        *profile = *loaded;
    }
    budget_free(profile->budget, loaded);
    return ok ? PROFILE_READ_OK : closed && read_ok
        ? PROFILE_READ_DAMAGED : PROFILE_READ_UNAVAILABLE;
}

static bool profile_backup_path(char backup[1200], const char *path)
{
    return tilefinch_platform_transaction_paths(path, NULL, backup, 1200);
}

static bool profile_load_with_backup(
    TilefinchSettings *profile, const char *path, bool load_allowed_sites)
{
    if (!settings_active(profile) || path == NULL || path[0] == '\0') return false;
    ProfileRead primary = profile_load_internal(
        profile, path, load_allowed_sites, true);
    if (primary == PROFILE_READ_OK) return true;
    profile->unread = primary == PROFILE_READ_UNAVAILABLE
        ? PROFILE_UNREAD_PRIMARY : 0u;
    char backup[1200];
    if (!profile_backup_path(backup, path)) return false;
    ProfileRead restored = profile_load_internal(
        profile, backup, load_allowed_sites, true);
    /*
     * The backup carried the settings. Drop a primary that was read and
     * does not parse so the next save's rotation cannot promote it over the
     * recovered generation. One that only failed to open or read (a
     * transient card error) may be the newer, valid generation: keep both
     * copies and refuse writes until a fresh load establishes the winner,
     * or browser_profile_recheck_unread finds nothing left to lose.
     */
    profile->unread = (uint8_t) (
        (primary == PROFILE_READ_UNAVAILABLE ? PROFILE_UNREAD_PRIMARY : 0u)
        | (restored == PROFILE_READ_UNAVAILABLE ? PROFILE_UNREAD_BACKUP
                                                : 0u));
    if (primary == PROFILE_READ_DAMAGED && restored == PROFILE_READ_OK
        && store_remove(path) != 0 && errno != ENOENT)
        profile->unread |= PROFILE_UNREAD_PRIMARY;
    return restored == PROFILE_READ_OK;
}

bool tilefinch_settings_save_blocked(const TilefinchSettings *profile)
{
    return profile != NULL && profile->unread != 0;
}

bool browser_profile_recheck_unread(
    TilefinchSettings *profile, const char *path)
{
    if (profile == NULL || path == NULL || path[0] == '\0') return false;
    char backup[1200];
    if ((profile->unread & PROFILE_UNREAD_KEEP) != 0
        || !profile_backup_path(backup, path)) return profile->unread == 0;
    for (unsigned bit = PROFILE_UNREAD_PRIMARY;
         bit <= PROFILE_UNREAD_BACKUP; bit <<= 1) {
        if ((profile->unread & bit) == 0) continue;
        const char *file = bit == PROFILE_UNREAD_PRIMARY ? path : backup;
        ProfileRead read = profile_load_internal(profile, file, true, false);
        if (read == PROFILE_READ_OK) {
            profile->unread = PROFILE_UNREAD_KEEP;
            return false;
        }
        /* A damaged primary goes, as at load, so a rotation cannot promote
           it over the backup. */
        if (read == PROFILE_READ_MISSING
            || (read == PROFILE_READ_DAMAGED
                && (bit == PROFILE_UNREAD_BACKUP || store_remove(file) == 0
                    || errno == ENOENT)))
            profile->unread &= (uint8_t) ~bit;
    }
    return profile->unread == 0;
}

bool tilefinch_settings_checkpoint(TilefinchSettings *profile, const char *path,
                                   TilefinchSettingsCheckpoint *checkpoint)
{
    if (!settings_active(profile) || !path || !*path || !checkpoint) return false;
    /* A failed read may represent a generation newer than the one in RAM.
       Resolve it before trusting either the receipt or a new write. */
    if (tilefinch_settings_save_blocked(profile)
        && !browser_profile_recheck_unread(profile, path)) return false;
    TilefinchSettingsFingerprint current;
    if (checkpoint->known && browser_profile_fingerprint(profile, &current)
        && current.hash == checkpoint->saved.hash
        && current.length == checkpoint->saved.length) return true;
    if (!browser_profile_save_fingerprinted(profile, path, &current)) return false;
    *checkpoint = (TilefinchSettingsCheckpoint){.saved = current, .known = true};
    return true;
}

bool tilefinch_settings_load(TilefinchSettings *profile, const char *path)
{
    return profile_load_with_backup(profile, path, true);
}

bool tilefinch_settings_load_without_content_blocker_sites(
    TilefinchSettings *profile, const char *path)
{
    return profile_load_with_backup(profile, path, false);
}

unsigned tilefinch_settings_ui_scale(const TilefinchSettings *profile)
{
    return profile == NULL ? 1u : profile->ui_scale;
}

unsigned tilefinch_settings_page_font_percent(const TilefinchSettings *profile)
{
    return profile == NULL ? 100u : profile->page_font_percent;
}

bool tilefinch_settings_history_enabled(const TilefinchSettings *profile)
{
    return profile != NULL && profile->history_enabled;
}

bool tilefinch_settings_restore_last_page(const TilefinchSettings *profile)
{
    return profile != NULL && profile->restore_last_page;
}

bool tilefinch_settings_tab_hibernation_enabled(const TilefinchSettings *profile)
{
    return profile != NULL && profile->tab_hibernation_enabled;
}

bool tilefinch_settings_custom_homepage_enabled(
    const TilefinchSettings *profile)
{
    return profile != NULL && profile->custom_homepage_enabled;
}

bool tilefinch_settings_adaptive_voice_memory(const TilefinchSettings *profile)
{
    return profile != NULL && profile->adaptive_voice_memory;
}

bool tilefinch_settings_experimental_voice_input(
    const TilefinchSettings *profile)
{
    return profile != NULL && profile->experimental_voice_input;
}

bool tilefinch_settings_analog_cursor_enabled(const TilefinchSettings *profile)
{
    return profile == NULL || profile->analog_cursor_enabled;
}

bool tilefinch_settings_link_hint(const TilefinchSettings *profile)
{
    return !profile || !profile->hide_link_hint;
}

void tilefinch_settings_set_link_hint(TilefinchSettings *profile, bool enabled)
{
    if (profile) profile->hide_link_hint = !enabled;
}

bool tilefinch_settings_page_arrow_keys(const TilefinchSettings *profile)
{
    return profile != NULL && profile->page_arrow_keys;
}

void tilefinch_settings_set_page_arrow_keys(TilefinchSettings *profile, bool enabled)
{
    if (profile != NULL) profile->page_arrow_keys = enabled;
}

unsigned tilefinch_settings_persistent_cache_mb(
    const TilefinchSettings *profile)
{
    return profile == NULL ? 0u : profile->persistent_cache_mb;
}

unsigned tilefinch_settings_live_cache_kib(
    const TilefinchSettings *profile)
{
    return profile == NULL || profile->live_cache_kib == 0
        ? BROWSER_PROFILE_TRANSIENT_CACHE_KIB : profile->live_cache_kib;
}

bool tilefinch_settings_persist_local_storage(
    const TilefinchSettings *profile)
{
    return profile != NULL && profile->persist_local_storage;
}

bool tilefinch_settings_tls_session_persistence(
    const TilefinchSettings *profile)
{
    return profile == NULL || profile->tls_session_persistence;
}

bool tilefinch_settings_custom_ca_bundle(const TilefinchSettings *profile)
{
    return profile != NULL && profile->custom_ca_bundle;
}

bool tilefinch_settings_save_diagnostic_reports(
    const TilefinchSettings *profile)
{
    return profile != NULL && profile->save_diagnostic_reports;
}

bool tilefinch_settings_keep_compiled_scripts(const TilefinchSettings *profile)
{
    return profile != NULL && profile->keep_compiled_scripts;
}

bool tilefinch_settings_wifi_diagnostics(const TilefinchSettings *profile)
{
    return profile != NULL && profile->wifi_diagnostics;
}

#ifdef TILEFINCH_APP_PROVIDER
SitePreferences *site_preferences(TilefinchSettings *profile)
{
    return &profile->provider;
}
#endif

void tilefinch_settings_set_wifi_diagnostics(TilefinchSettings *profile, bool enabled)
{
    if (profile != NULL) profile->wifi_diagnostics = enabled;
}


bool tilefinch_settings_javascript_enabled(const TilefinchSettings *profile)
{
    return profile == NULL || profile->javascript_enabled;
}

bool tilefinch_settings_site_javascript_enabled(
    const TilefinchSettings *profile, const char *url)
{
    char site[CONTENT_BLOCKER_HOST_LIMIT];
    if (!profile_javascript_site_from_url(url, site)) return true;
    for (size_t i = 0; profile != NULL
         && i < profile->javascript_disabled_site_count; i++) {
        if (strcmp(profile->javascript_disabled_sites[i], site) == 0)
            return false;
    }
    uint32_t bit = profile_javascript_default_bit(site);
    return bit == 0 || (profile != NULL
        && (profile->javascript_default_allow_mask & bit) != 0);
}

bool tilefinch_settings_javascript_allowed_for_url(
    const TilefinchSettings *profile, const char *url)
{
    return tilefinch_settings_javascript_enabled(profile)
        && tilefinch_settings_site_javascript_enabled(profile, url);
}

bool tilefinch_settings_site_data_allowed(const TilefinchSettings *profile)
{
    return profile == NULL || profile->site_data_allowed;
}

bool tilefinch_settings_site_storage_offers(const TilefinchSettings *profile)
{
    return profile == NULL || profile->site_storage_offers;
}

static bool profile_storage_origin(const char *url,
                                   char origin[CONTENT_BLOCKER_HOST_LIMIT])
{
    return url != NULL
        && tilefinch_url_origin(url, origin, CONTENT_BLOCKER_HOST_LIMIT)
        && strcmp(origin, "null") != 0;
}

BrowserSiteStoragePolicy tilefinch_settings_site_storage_policy(
    const TilefinchSettings *profile, const char *url)
{
    char origin[CONTENT_BLOCKER_HOST_LIMIT];
    if (profile == NULL || !profile_storage_origin(url, origin))
        return BROWSER_SITE_STORAGE_ASK;
    for (size_t i = 0; i < profile->storage_site_count; i++)
        if (strcmp(profile->storage_sites[i].origin, origin) == 0)
            return profile->storage_sites[i].policy;
    return BROWSER_SITE_STORAGE_ASK;
}

size_t tilefinch_settings_site_storage_count(const TilefinchSettings *profile)
{
    return profile == NULL ? 0 : profile->storage_site_count;
}

bool tilefinch_settings_site_storage_entry(
    const TilefinchSettings *profile, size_t index, const char **origin,
    BrowserSiteStoragePolicy *policy)
{
    if (profile == NULL || index >= profile->storage_site_count)
        return false;
    if (origin != NULL) *origin = profile->storage_sites[index].origin;
    if (policy != NULL) *policy = profile->storage_sites[index].policy;
    return true;
}

BrowserQuickSearch tilefinch_settings_quick_search(const TilefinchSettings *profile, bool right)
{
    BrowserQuickSearch target = profile ? (BrowserQuickSearch)profile->quick_search[right] : QUICK_SEARCH_OFF;
#ifndef TILEFINCH_APP_PROVIDER
    if (target == QUICK_SEARCH_PROVIDER) return QUICK_SEARCH_DEFAULT;
#endif
    return target;
}

void tilefinch_settings_set_quick_search(TilefinchSettings *profile, bool right, BrowserQuickSearch target)
{
    if (profile && (unsigned)target < QUICK_SEARCH_COUNT)
        profile->quick_search[right] = (uint8_t)target;
}

const char *tilefinch_settings_search_url(const TilefinchSettings *profile)
{
    return profile ? profile->search_url : "";
}

bool tilefinch_settings_set_search_url(TilefinchSettings *profile, const char *url)
{
    if (!profile || !url || (*url && !browser_search_url_valid(url))) return false;
    memmove(profile->search_url, url, strlen(url) + 1u);
    profile->use_search_url = profile->search_url[0] != '\0';
    return true;
}

BrowserSearchEngine tilefinch_settings_search_engine(
    const TilefinchSettings *profile)
{
    if (!profile) return BROWSER_SEARCH_DUCKDUCKGO;
    return profile->use_search_url ? BROWSER_SEARCH_CUSTOM : profile->search_engine;
}

BrowserColorMode tilefinch_settings_color_mode(
    const TilefinchSettings *profile)
{
    return profile == NULL
        ? BROWSER_COLOR_MODE_AUTO : profile->color_mode;
}

BrowserChromeTheme tilefinch_settings_chrome_theme(
    const TilefinchSettings *profile)
{
    return profile == NULL
        ? BROWSER_CHROME_THEME_FINCH : profile->chrome_theme;
}

const char *tilefinch_settings_chrome_theme_file(
    const TilefinchSettings *profile)
{
    return profile == NULL ? "" : profile->chrome_theme_file;
}


BrowserVideoLanguage tilefinch_settings_video_language(
    const TilefinchSettings *profile)
{
    return profile == NULL
        ? BROWSER_VIDEO_LANGUAGE_SYSTEM : profile->video_language;
}

BrowserSubtitleLanguage tilefinch_settings_subtitle_language(
    const TilefinchSettings *profile)
{
    return profile == NULL
        ? BROWSER_SUBTITLE_LANGUAGE_SYSTEM : profile->subtitle_language;
}

BrowserAlternateLanguage tilefinch_settings_alternate_language(
    const TilefinchSettings *profile)
{
    return profile == NULL
        ? BROWSER_ALTERNATE_LANGUAGE_NONE : profile->alternate_language;
}

BrowserSubtitleSize tilefinch_settings_subtitle_size(
    const TilefinchSettings *profile)
{
    return profile == NULL
        ? BROWSER_SUBTITLE_SIZE_STANDARD : profile->subtitle_size;
}

BrowserSubtitleBackground tilefinch_settings_subtitle_background(
    const TilefinchSettings *profile)
{
    return profile == NULL
        ? BROWSER_SUBTITLE_BACKGROUND_SHADOW : profile->subtitle_background;
}

static const char *profile_explicit_video_language_tag(unsigned language)
{
    static const char *const tags[BROWSER_VIDEO_LANGUAGE_COUNT] = {
        [BROWSER_VIDEO_LANGUAGE_ENGLISH] = "en",
        [BROWSER_VIDEO_LANGUAGE_SPANISH] = "es",
        [BROWSER_VIDEO_LANGUAGE_FRENCH] = "fr",
        [BROWSER_VIDEO_LANGUAGE_GERMAN] = "de",
        [BROWSER_VIDEO_LANGUAGE_ITALIAN] = "it",
        [BROWSER_VIDEO_LANGUAGE_PORTUGUESE] = "pt",
        [BROWSER_VIDEO_LANGUAGE_JAPANESE] = "ja",
        [BROWSER_VIDEO_LANGUAGE_KOREAN] = "ko",
        [BROWSER_VIDEO_LANGUAGE_CHINESE_SIMPLIFIED] = "zh-CN",
        [BROWSER_VIDEO_LANGUAGE_CHINESE_TRADITIONAL] = "zh-TW",
        [BROWSER_VIDEO_LANGUAGE_RUSSIAN] = "ru"
    };
    return language < BROWSER_VIDEO_LANGUAGE_COUNT ? tags[language] : NULL;
}

const char *tilefinch_settings_video_language_tag(
    BrowserVideoLanguage language, const char *system_language)
{
    if (!profile_valid_video_language(language)) language =
        BROWSER_VIDEO_LANGUAGE_SYSTEM;
    if (language == BROWSER_VIDEO_LANGUAGE_ORIGINAL) return NULL;
    if (language == BROWSER_VIDEO_LANGUAGE_SYSTEM)
        return profile_valid_language_tag(system_language)
            ? system_language : "en";
    const char *tag = profile_explicit_video_language_tag((unsigned) language);
    return tag == NULL ? "en" : tag;
}

const char *tilefinch_settings_subtitle_language_tag(
    BrowserSubtitleLanguage language, const char *system_language,
    const char *audio_language)
{
    if (!profile_valid_subtitle_language(language))
        language = BROWSER_SUBTITLE_LANGUAGE_SYSTEM;
    if (language == BROWSER_SUBTITLE_LANGUAGE_SYSTEM)
        return profile_valid_language_tag(system_language)
            ? system_language : "en";
    if (language == BROWSER_SUBTITLE_LANGUAGE_SAME_AS_AUDIO)
        return profile_valid_language_tag(audio_language)
            ? audio_language : NULL;
    return profile_explicit_video_language_tag((unsigned) language);
}

const char *tilefinch_settings_alternate_language_tag(
    BrowserAlternateLanguage language)
{
    if (!profile_valid_alternate_language(language)
        || language == BROWSER_ALTERNATE_LANGUAGE_NONE) return NULL;
    return profile_explicit_video_language_tag((unsigned) language);
}


BrowserVideoScaling tilefinch_settings_video_scaling(
    const TilefinchSettings *profile)
{
    return profile != NULL && profile->video_scaling_sharp
        ? BROWSER_VIDEO_SCALING_SHARP : BROWSER_VIDEO_SCALING_SMOOTH;
}

bool tilefinch_settings_rotate_hint_always(const TilefinchSettings *profile)
{
    return profile != NULL && profile->rotate_hint_always;
}

BrowserScreenTimeoutMode tilefinch_settings_screen_timeout(
    const TilefinchSettings *profile)
{
    return profile != NULL ? (BrowserScreenTimeoutMode) profile->screen_timeout_mode
                           : BROWSER_SCREEN_TIMEOUT_SMART;
}

bool tilefinch_settings_video_startup_buffering(
    const TilefinchSettings *profile)
{
    return profile == NULL || profile->video_startup_buffering;
}

bool tilefinch_settings_resume_offline_downloads(
    const TilefinchSettings *profile)
{
    return profile != NULL && profile->resume_offline_downloads;
}

BrowserTextEntryMode tilefinch_settings_text_entry_mode(
    const TilefinchSettings *profile)
{
    return profile == NULL
        ? BROWSER_TEXT_ENTRY_OSK : profile->text_entry_mode;
}

TilefinchGamepadFaceMapping tilefinch_settings_gamepad_face_mapping(
    const TilefinchSettings *profile)
{
    return profile == NULL ? TILEFINCH_GAMEPAD_FACE_X_PRIMARY
                           : profile->gamepad_face_mapping;
}

ContentBlockerMode tilefinch_settings_content_blocker_mode(
    const TilefinchSettings *profile)
{
    return profile == NULL
        ? CONTENT_BLOCKER_BASIC : profile->content_blocker_mode;
}

bool tilefinch_settings_content_blocker_cosmetic_hiding(
    const TilefinchSettings *profile)
{
    return profile == NULL || profile->content_blocker_cosmetic_hiding;
}

bool tilefinch_settings_content_blocker_paywall_scripts(
    const TilefinchSettings *profile)
{
    return profile != NULL && profile->content_blocker_paywall_scripts;
}

uint64_t tilefinch_settings_content_blocker_total_blocked(
    const TilefinchSettings *profile)
{
    return profile == NULL ? 0 : profile->content_blocker_total_blocked;
}

BrowserReaderFont tilefinch_settings_reader_font(const TilefinchSettings *profile)
{
    return profile == NULL ? BROWSER_READER_FONT_SANS : profile->reader_font;
}

bool tilefinch_settings_remember_reader_site_scale(
    const TilefinchSettings *profile)
{
    return profile != NULL && profile->remember_reader_site_scale;
}

bool tilefinch_settings_reader_auto_mode(const TilefinchSettings *profile)
{
    return profile != NULL && profile->reader_auto_mode;
}

BrowserHeavyPagesMode tilefinch_settings_heavy_pages_mode(
    const TilefinchSettings *profile)
{
    return profile == NULL ? BROWSER_HEAVY_PAGES_ASK
                           : profile->heavy_pages_mode;
}

bool tilefinch_settings_site_script_memory_stopped(
    const TilefinchSettings *profile, const char *url)
{
    char site[CONTENT_BLOCKER_HOST_LIMIT];
    /* An older build's notes loaded with URL history off are not used, and
       the next save drops them. */
    if (profile == NULL || !profile->history_enabled
        || !content_blocker_site_from_url(url, site))
        return false;
    for (size_t i = 0; i < profile->script_memory_site_count; i++) {
        if (strcmp(profile->script_memory_sites[i], site) == 0) return true;
    }
    return false;
}

bool tilefinch_settings_site_loads_in_full(const TilefinchSettings *profile,
                                        const char *url)
{
    char site[CONTENT_BLOCKER_HOST_LIMIT];
    if (profile == NULL || !profile->history_enabled
        || !content_blocker_site_from_url(url, site))
        return false;
    for (size_t i = 0; i < profile->script_memory_full_site_count; i++) {
        if (strcmp(profile->script_memory_full_sites[i], site) == 0)
            return true;
    }
    return false;
}

bool tilefinch_settings_heavy_site_allowed(const TilefinchSettings *profile,
                                        const char *url)
{
    char site[CONTENT_BLOCKER_HOST_LIMIT];
    if (profile == NULL || !content_blocker_site_from_url(url, site))
        return false;
    for (size_t i = 0; i < profile->heavy_site_count; i++) {
        if (strcmp(profile->heavy_sites[i], site) == 0) return true;
    }
    return false;
}

WebFontMode tilefinch_settings_web_font_mode(const TilefinchSettings *profile)
{
    return profile == NULL ? WEB_FONTS_SMART : profile->web_font_mode;
}

bool tilefinch_settings_set_web_font_mode(TilefinchSettings *profile, WebFontMode mode)
{
    if (profile == NULL || mode < WEB_FONTS_ON || mode >= WEB_FONTS_MODE_COUNT) return false;
    profile->web_font_mode = mode;
    return true;
}

BrowserBasicFallbackMode tilefinch_settings_basic_fallback_mode(
    const TilefinchSettings *profile)
{
    return profile == NULL ? BROWSER_BASIC_FALLBACK_AUTOMATIC
                           : profile->basic_fallback_mode;
}

bool tilefinch_settings_update_check_enabled(const TilefinchSettings *profile)
{
    return profile == NULL || profile->update_check_enabled;
}

BrowserUpdateChannel tilefinch_settings_update_channel(
    const TilefinchSettings *profile)
{
    return profile == NULL
        ? BROWSER_UPDATE_CHANNEL_STABLE : profile->update_channel;
}

unsigned tilefinch_settings_ui_language(const TilefinchSettings *profile)
{
    return profile ? profile->ui_language : TILEFINCH_UI_LANGUAGE_ENGLISH;
}

void tilefinch_settings_set_ui_language(TilefinchSettings *profile, unsigned language)
{
    if (profile && language < TILEFINCH_UI_LANGUAGE_COUNT)
        profile->ui_language = (uint8_t)language;
}

BrowserGlyphLanguage tilefinch_settings_glyph_language(
    const TilefinchSettings *profile)
{
    return profile == NULL ? BROWSER_GLYPH_LANGUAGE_EMBEDDED
                           : profile->glyph_language;
}

bool tilefinch_settings_color_emoji(const TilefinchSettings *profile)
{
    return profile != NULL && profile->color_emoji;
}

uint16_t tilefinch_settings_glyph_offer_declined_mask(
    const TilefinchSettings *profile)
{
    return profile == NULL ? 0 : profile->glyph_offer_declined_mask;
}

bool tilefinch_settings_glyph_offers_enabled(const TilefinchSettings *profile)
{
    return profile != NULL && !profile->glyph_offers_off;
}

uint64_t tilefinch_settings_update_check_last_unix(
    const TilefinchSettings *profile)
{
    return profile == NULL ? 0 : profile->update_check_last_unix;
}

uint64_t tilefinch_settings_update_check_available_sequence(
    const TilefinchSettings *profile)
{
    return profile == NULL ? 0 : profile->update_check_available_sequence;
}

bool tilefinch_settings_update_check_due(
    const TilefinchSettings *profile, uint64_t now_unix_seconds)
{
    if (!tilefinch_settings_update_check_enabled(profile)) return false;
    /* No usable wall clock: a completed check could not be recorded, so
       the cadence promise could not be kept. Stay silent instead. */
    if (now_unix_seconds == 0) return false;
    uint64_t last = tilefinch_settings_update_check_last_unix(profile);
    if (last == 0) return true;
    /* A last check recorded in the future means the RTC moved backwards;
       treat it as never-checked rather than blocking until that date. */
    if (last > now_unix_seconds) return true;
    return now_unix_seconds - last
        >= BROWSER_PROFILE_UPDATE_CHECK_INTERVAL_SECONDS;
}

void tilefinch_settings_set_ui_scale(TilefinchSettings *profile, unsigned scale)
{
    if (profile != NULL) profile->ui_scale = scale >= 2u ? 2u : 1u;
}

void tilefinch_settings_set_page_font_percent(
    TilefinchSettings *profile, unsigned percent)
{
    if (profile != NULL && profile_valid_percent(percent))
        profile->page_font_percent = percent;
}

unsigned tilefinch_settings_page_zoom_percent(const TilefinchSettings *profile)
{
    return profile == NULL ? VIEWPORT_PAGE_ZOOM_DEFAULT
                           : profile->page_zoom_percent;
}

void tilefinch_settings_set_page_zoom_percent(
    TilefinchSettings *profile, unsigned percent)
{
    if (profile != NULL && viewport_page_zoom_valid(percent))
        profile->page_zoom_percent = percent;
}

void tilefinch_settings_set_history_enabled(
    TilefinchSettings *profile, bool enabled)
{
    if (profile == NULL) return;
    profile->history_enabled = enabled;
    /* The script-memory notes name sites the reader visited. */
    if (!enabled) {
        memset(profile->script_memory_sites, 0,
               sizeof(profile->script_memory_sites));
        profile->script_memory_site_count = 0;
        memset(profile->script_memory_full_sites, 0,
               sizeof(profile->script_memory_full_sites));
        profile->script_memory_full_site_count = 0;
    }
}

void tilefinch_settings_set_update_check_enabled(
    TilefinchSettings *profile, bool enabled)
{
    if (profile != NULL) profile->update_check_enabled = enabled;
}

void tilefinch_settings_set_update_channel(
    TilefinchSettings *profile, BrowserUpdateChannel channel)
{
    if (profile != NULL && profile_valid_update_channel(channel))
        profile->update_channel = channel;
}

void tilefinch_settings_set_glyph_language(
    TilefinchSettings *profile, BrowserGlyphLanguage language)
{
    if (profile != NULL && profile_valid_glyph_language(language))
        profile->glyph_language = language;
}

void tilefinch_settings_set_color_emoji(
    TilefinchSettings *profile, bool enabled)
{
    if (profile != NULL) profile->color_emoji = enabled;
}

void tilefinch_settings_set_glyph_offers_enabled(
    TilefinchSettings *profile, bool enabled)
{
    if (profile != NULL) profile->glyph_offers_off = !enabled;
}

void tilefinch_settings_set_glyph_offer_declined_mask(
    TilefinchSettings *profile, uint16_t mask)
{
    if (profile != NULL)
        profile->glyph_offer_declined_mask = (uint16_t) (
            mask & ((1u << TILEFINCH_GLYPH_PACK_COUNT) - 1u));
}

void tilefinch_settings_set_update_check_last_unix(
    TilefinchSettings *profile, uint64_t unix_seconds)
{
    if (profile != NULL) profile->update_check_last_unix = unix_seconds;
}

void tilefinch_settings_set_update_check_available_sequence(
    TilefinchSettings *profile, uint64_t sequence)
{
    if (profile != NULL)
        profile->update_check_available_sequence = sequence;
}

void tilefinch_settings_set_restore_last_page(
    TilefinchSettings *profile, bool enabled)
{
    if (profile != NULL) profile->restore_last_page = enabled;
}

void tilefinch_settings_set_tab_hibernation_enabled(
    TilefinchSettings *profile, bool enabled)
{
    if (profile != NULL) profile->tab_hibernation_enabled = enabled;
}

void tilefinch_settings_set_custom_homepage_enabled(
    TilefinchSettings *profile, bool enabled)
{
    if (profile != NULL) profile->custom_homepage_enabled = enabled;
}

void tilefinch_settings_set_adaptive_voice_memory(
    TilefinchSettings *profile, bool enabled)
{
    if (profile != NULL) profile->adaptive_voice_memory = enabled;
}

void tilefinch_settings_set_experimental_voice_input(
    TilefinchSettings *profile, bool enabled)
{
    if (profile != NULL) profile->experimental_voice_input = enabled;
}

void tilefinch_settings_set_analog_cursor_enabled(
    TilefinchSettings *profile, bool enabled)
{
    if (profile != NULL) profile->analog_cursor_enabled = enabled;
}

void tilefinch_settings_set_persistent_cache_mb(
    TilefinchSettings *profile, unsigned megabytes)
{
    if (profile != NULL && profile_valid_cache_mb(megabytes))
        profile->persistent_cache_mb = megabytes;
}

void tilefinch_settings_set_live_cache_kib(
    TilefinchSettings *profile, unsigned kibibytes)
{
    if (profile != NULL && profile_valid_live_cache_kib(kibibytes))
        profile->live_cache_kib = kibibytes;
}

void tilefinch_settings_set_persist_local_storage(
    TilefinchSettings *profile, bool enabled)
{
    if (profile != NULL) profile->persist_local_storage = enabled;
}

void tilefinch_settings_set_tls_session_persistence(
    TilefinchSettings *profile, bool enabled)
{
    if (profile != NULL) profile->tls_session_persistence = enabled;
}

void tilefinch_settings_set_custom_ca_bundle(
    TilefinchSettings *profile, bool enabled)
{
    if (profile != NULL) profile->custom_ca_bundle = enabled;
}

void tilefinch_settings_set_save_diagnostic_reports(
    TilefinchSettings *profile, bool enabled)
{
    if (profile != NULL) profile->save_diagnostic_reports = enabled;
}

void tilefinch_settings_set_keep_compiled_scripts(TilefinchSettings *profile,
                                               bool enabled)
{
    if (profile != NULL) profile->keep_compiled_scripts = enabled;
}

void tilefinch_settings_set_javascript_enabled(
    TilefinchSettings *profile, bool enabled)
{
    if (profile != NULL) profile->javascript_enabled = enabled;
}

bool tilefinch_settings_set_site_javascript_enabled(
    TilefinchSettings *profile, const char *url, bool enabled)
{
    if (profile == NULL) return false;
    char site[CONTENT_BLOCKER_HOST_LIMIT];
    if (!profile_javascript_site_from_url(url, site)) return false;
    uint32_t bit = profile_javascript_default_bit(site);
    bool changed = false;
    if (bit != 0) {
        uint32_t previous = profile->javascript_default_allow_mask;
        if (enabled) profile->javascript_default_allow_mask |= bit;
        else profile->javascript_default_allow_mask &= ~bit;
        changed = previous != profile->javascript_default_allow_mask;
    }
    size_t found = profile->javascript_disabled_site_count;
    for (size_t i = 0; i < profile->javascript_disabled_site_count; i++) {
        if (strcmp(profile->javascript_disabled_sites[i], site) == 0) {
            found = i;
            break;
        }
    }
    if (enabled) {
        if (found == profile->javascript_disabled_site_count) return changed;
        size_t last = --profile->javascript_disabled_site_count;
        if (found != last) {
            memcpy(profile->javascript_disabled_sites[found],
                   profile->javascript_disabled_sites[last],
                   CONTENT_BLOCKER_HOST_LIMIT);
        }
        memset(profile->javascript_disabled_sites[last], 0,
               CONTENT_BLOCKER_HOST_LIMIT);
        return true;
    }
    if (bit != 0) return changed;
    if (found != profile->javascript_disabled_site_count) return false;
    if (profile->javascript_disabled_site_count
        >= BROWSER_PROFILE_JAVASCRIPT_SITE_LIMIT) return false;
    snprintf(profile->javascript_disabled_sites[
                 profile->javascript_disabled_site_count++],
             CONTENT_BLOCKER_HOST_LIMIT, "%s", site);
    return true;
}

static void profile_remove_exact_site(
    char (*sites)[CONTENT_BLOCKER_HOST_LIMIT], size_t *count,
    const char *site)
{
    if (sites == NULL || count == NULL || site == NULL) return;
    for (size_t at = 0; at < *count; at++) {
        if (strcmp(sites[at], site) != 0) continue;
        if (at + 1u < *count)
            memmove(sites[at], sites[at + 1u],
                    (*count - at - 1u) * sizeof(sites[0]));
        memset(sites[--*count], 0, sizeof(sites[0]));
        return;
    }
}

bool tilefinch_settings_reset_site_permissions(
    TilefinchSettings *profile, const char *url)
{
    char site[CONTENT_BLOCKER_HOST_LIMIT];
    if (profile == NULL || !content_blocker_site_from_url(url, site))
        return false;
    (void)tilefinch_settings_set_feed_mode(profile, url, FEED_INHERIT);
    (void)tilefinch_settings_set_image_mode(profile, url, PAGE_IMAGES_INHERIT);
    profile->javascript_default_allow_mask &= ~profile_javascript_default_bit(site);
    profile_remove_exact_site(
        profile->javascript_disabled_sites,
        &profile->javascript_disabled_site_count, site);
    profile_remove_exact_site(
        profile->third_party_cookie_allowed_sites,
        &profile->third_party_cookie_allowed_site_count, site);
    profile_remove_exact_site(
        profile->cookie_banner_visible_sites,
        &profile->cookie_banner_visible_site_count, site);
    profile_remove_exact_site(profile->heavy_sites,
                              &profile->heavy_site_count, site);
    profile_remove_exact_site(profile->script_memory_sites,
                              &profile->script_memory_site_count, site);
    profile_remove_exact_site(profile->script_memory_full_sites,
                              &profile->script_memory_full_site_count, site);
    (void) tilefinch_settings_set_microphone_site(
        profile, url, MEDIA_CAPTURE_PERMISSION_PROMPT);
    profile_remove_exact_site(
        profile->content_blocker_allowed_sites,
        &profile->content_blocker_allowed_site_count, site);
    for (size_t at = 0; at < profile->reader_site_count; at++) {
        if (strcmp(profile->reader_sites[at].site, site) != 0) continue;
        if (profile->remember_reader_site_scale) {
            profile->reader_sites[at].always = false;
            break;
        }
        if (at + 1u < profile->reader_site_count)
            memmove(&profile->reader_sites[at],
                    &profile->reader_sites[at + 1u],
                    (profile->reader_site_count - at - 1u)
                        * sizeof(profile->reader_sites[0]));
        memset(&profile->reader_sites[--profile->reader_site_count], 0,
               sizeof(profile->reader_sites[0]));
        break;
    }
    return true;
}

MediaCapturePermission tilefinch_settings_microphone_site(
    const TilefinchSettings *profile, const char *url)
{
    char origin[CONTENT_BLOCKER_HOST_LIMIT];
    if (profile == NULL || !profile_storage_origin(url, origin))
        return MEDIA_CAPTURE_PERMISSION_PROMPT;
    for (size_t i = 0; i < profile->microphone_site_count; i++)
        if (strcmp(profile->microphone_sites[i].origin, origin) == 0)
            return (MediaCapturePermission)
                profile->microphone_sites[i].permission;
    return MEDIA_CAPTURE_PERMISSION_PROMPT;
}

bool tilefinch_settings_microphone_site_room(const TilefinchSettings *profile,
                                          const char *url)
{
    char origin[CONTENT_BLOCKER_HOST_LIMIT];
    return profile != NULL && profile_storage_origin(url, origin)
        && (profile->microphone_site_count
                < BROWSER_PROFILE_SECURITY_SITE_LIMIT
            || tilefinch_settings_microphone_site(profile, url)
                   != MEDIA_CAPTURE_PERMISSION_PROMPT);
}

bool tilefinch_settings_set_microphone_site(
    TilefinchSettings *profile, const char *url,
    MediaCapturePermission permission)
{
    char origin[CONTENT_BLOCKER_HOST_LIMIT];
    if (profile == NULL || !profile_storage_origin(url, origin)
        || (permission != MEDIA_CAPTURE_PERMISSION_PROMPT
            && permission != MEDIA_CAPTURE_PERMISSION_GRANTED
            && permission != MEDIA_CAPTURE_PERMISSION_DENIED))
        return false;
    size_t found = profile->microphone_site_count;
    for (size_t i = 0; i < profile->microphone_site_count; i++)
        if (strcmp(profile->microphone_sites[i].origin, origin) == 0)
            found = i;
    if (permission == MEDIA_CAPTURE_PERMISSION_PROMPT) {
        if (found == profile->microphone_site_count) return true;
        memmove(&profile->microphone_sites[found],
                &profile->microphone_sites[found + 1u],
                (profile->microphone_site_count - found - 1u)
                    * sizeof(profile->microphone_sites[0]));
        memset(&profile->microphone_sites[--profile->microphone_site_count],
               0, sizeof(profile->microphone_sites[0]));
        return true;
    }
    if (found == profile->microphone_site_count) {
        if (found >= BROWSER_PROFILE_SECURITY_SITE_LIMIT) return false;
        snprintf(profile->microphone_sites[found].origin,
                 sizeof(profile->microphone_sites[found].origin), "%s",
                 origin);
        profile->microphone_site_count++;
    }
    profile->microphone_sites[found].permission = (uint8_t) permission;
    return true;
}

void tilefinch_settings_set_site_data_allowed(
    TilefinchSettings *profile, bool allowed)
{
    if (profile != NULL) profile->site_data_allowed = allowed;
}

void tilefinch_settings_set_site_storage_offers(TilefinchSettings *profile,
                                            bool enabled)
{
    if (profile != NULL) profile->site_storage_offers = enabled;
}

bool tilefinch_settings_set_site_storage_policy(
    TilefinchSettings *profile, const char *url,
    BrowserSiteStoragePolicy policy)
{
    char origin[CONTENT_BLOCKER_HOST_LIMIT];
    if (profile == NULL || !profile_storage_origin(url, origin)) return false;
    size_t found = profile->storage_site_count;
    for (size_t i = 0; i < profile->storage_site_count; i++)
        if (strcmp(profile->storage_sites[i].origin, origin) == 0) found = i;
    if (policy == BROWSER_SITE_STORAGE_ASK) {
        if (found == profile->storage_site_count) return true;
        memmove(&profile->storage_sites[found],
                &profile->storage_sites[found + 1u],
                (profile->storage_site_count - found - 1u)
                    * sizeof(profile->storage_sites[0]));
        memset(&profile->storage_sites[--profile->storage_site_count], 0,
               sizeof(profile->storage_sites[0]));
        return true;
    }
    if (found == profile->storage_site_count) {
        if (found >= BROWSER_PROFILE_STORAGE_SITE_LIMIT) return false;
        snprintf(profile->storage_sites[found].origin,
                 sizeof(profile->storage_sites[found].origin), "%s", origin);
        profile->storage_site_count++;
    }
    profile->storage_sites[found].policy = policy;
    return true;
}

void tilefinch_settings_set_search_engine(
    TilefinchSettings *profile, BrowserSearchEngine engine)
{
    if (!profile || !browser_search_engine_valid(engine)) return;
    if (engine == BROWSER_SEARCH_CUSTOM) {
        if (profile->search_url[0]) profile->use_search_url = true;
    } else {
        profile->use_search_url = false;
        profile->search_engine = engine;
    }
}

void tilefinch_settings_set_color_mode(
    TilefinchSettings *profile, BrowserColorMode mode)
{
    if (profile != NULL && profile_valid_color_mode(mode))
        profile->color_mode = mode;
}

void tilefinch_settings_set_chrome_theme(
    TilefinchSettings *profile, BrowserChromeTheme theme)
{
    if (profile != NULL && profile_valid_chrome_theme(theme))
        profile->chrome_theme = theme;
}

bool tilefinch_settings_set_chrome_theme_file(
    TilefinchSettings *profile, const char *filename)
{
    if (profile == NULL || !profile_valid_theme_filename(filename))
        return false;
    snprintf(profile->chrome_theme_file, sizeof(profile->chrome_theme_file),
             "%s", filename);
    return true;
}

void tilefinch_settings_set_video_scaling(
    TilefinchSettings *profile, BrowserVideoScaling scaling)
{
    if (profile != NULL && profile_valid_video_scaling(scaling))
        profile->video_scaling_sharp =
            scaling == BROWSER_VIDEO_SCALING_SHARP;
}

void tilefinch_settings_set_rotate_hint_always(TilefinchSettings *profile, bool always)
{
    if (profile != NULL) profile->rotate_hint_always = always;
}

bool tilefinch_settings_set_screen_timeout(
    TilefinchSettings *profile, BrowserScreenTimeoutMode mode)
{
    if (profile == NULL || (unsigned) mode >= BROWSER_SCREEN_TIMEOUT_MODE_COUNT)
        return false;
    profile->screen_timeout_mode = (uint8_t) mode;
    return true;
}


void tilefinch_settings_set_video_language(
    TilefinchSettings *profile, BrowserVideoLanguage language)
{
    if (profile != NULL && profile_valid_video_language(language))
        profile->video_language = language;
}

void tilefinch_settings_set_subtitle_language(
    TilefinchSettings *profile, BrowserSubtitleLanguage language)
{
    if (profile != NULL && profile_valid_subtitle_language(language))
        profile->subtitle_language = language;
}

void tilefinch_settings_set_alternate_language(
    TilefinchSettings *profile, BrowserAlternateLanguage language)
{
    if (profile != NULL && profile_valid_alternate_language(language))
        profile->alternate_language = language;
}

void tilefinch_settings_set_subtitle_size(
    TilefinchSettings *profile, BrowserSubtitleSize size)
{
    if (profile != NULL && profile_valid_subtitle_size(size))
        profile->subtitle_size = size;
}

void tilefinch_settings_set_subtitle_background(
    TilefinchSettings *profile, BrowserSubtitleBackground background)
{
    if (profile != NULL && profile_valid_subtitle_background(background))
        profile->subtitle_background = background;
}


void tilefinch_settings_set_video_startup_buffering(
    TilefinchSettings *profile, bool enabled)
{
    if (profile != NULL) profile->video_startup_buffering = enabled;
}

void tilefinch_settings_set_resume_offline_downloads(
    TilefinchSettings *profile, bool enabled)
{
    if (profile != NULL) profile->resume_offline_downloads = enabled;
}

void tilefinch_settings_set_text_entry_mode(
    TilefinchSettings *profile, BrowserTextEntryMode mode)
{
    if (profile != NULL && profile_valid_text_entry_mode(mode))
        profile->text_entry_mode = mode;
}

void tilefinch_settings_set_gamepad_face_mapping(
    TilefinchSettings *profile, TilefinchGamepadFaceMapping mapping)
{
    if (profile != NULL && profile_valid_gamepad_face_mapping(mapping))
        profile->gamepad_face_mapping = mapping;
}

void tilefinch_settings_set_content_blocker_mode(
    TilefinchSettings *profile, ContentBlockerMode mode)
{
    if (profile != NULL && profile_valid_content_blocker_mode(mode))
        profile->content_blocker_mode = mode;
}

void tilefinch_settings_set_content_blocker_cosmetic_hiding(
    TilefinchSettings *profile, bool enabled)
{
    if (profile != NULL) profile->content_blocker_cosmetic_hiding = enabled;
}

void tilefinch_settings_set_content_blocker_paywall_scripts(
    TilefinchSettings *profile, bool blocked)
{
    if (profile != NULL) profile->content_blocker_paywall_scripts = blocked;
}

void tilefinch_settings_record_content_blocked(
    TilefinchSettings *profile, uint64_t count)
{
    if (profile == NULL || count == 0) return;
    if (count > UINT64_MAX - profile->content_blocker_total_blocked)
        profile->content_blocker_total_blocked = UINT64_MAX;
    else
        profile->content_blocker_total_blocked += count;
}

void tilefinch_settings_set_reader_font(
    TilefinchSettings *profile, BrowserReaderFont font)
{
    if (profile != NULL && profile_valid_reader_font(font))
        profile->reader_font = font;
}

void tilefinch_settings_set_remember_reader_site_scale(
    TilefinchSettings *profile, bool enabled)
{
    if (profile == NULL) return;
    profile->remember_reader_site_scale = enabled;
    if (!enabled) {
        size_t kept = 0;
        for (size_t i = 0; i < profile->reader_site_count; i++) {
            if (!profile->reader_sites[i].always) continue;
            profile->reader_sites[i].percent = 100;
            profile->reader_sites[kept++] = profile->reader_sites[i];
        }
        memset(&profile->reader_sites[kept], 0,
               (BROWSER_PROFILE_READER_SITE_LIMIT - kept)
                   * sizeof(profile->reader_sites[0]));
        profile->reader_site_count = kept;
    }
}

static size_t view_site(const ViewOverride *sites, const char *host)
{
    size_t empty = VIEW_SITE_LIMIT;
    for (size_t i = 0; i < VIEW_SITE_LIMIT; i++) {
        if (!strcmp(sites[i].host, host)) return i;
        if (!sites[i].host[0]) empty = i;
    }
    return empty;
}

static unsigned view_override(const ViewOverride *sites, const char *url, unsigned inherit)
{
    char host[CONTENT_BLOCKER_HOST_LIMIT];
    if (!sites || !url || !content_blocker_site_from_url(url, host)) return inherit;
    size_t i = view_site(sites, host);
    return i < VIEW_SITE_LIMIT && sites[i].host[0] ? sites[i].mode : inherit;
}

static bool set_view_override(ViewOverride *sites, const char *url, unsigned mode,
                              unsigned inherit)
{
    char host[CONTENT_BLOCKER_HOST_LIMIT];
    if (!content_blocker_site_from_url(url, host)
        || strlen(host) >= sizeof(sites[0].host)) return false;
    size_t i = view_site(sites, host);
    if (i == VIEW_SITE_LIMIT) return mode == inherit;
    sites[i] = (ViewOverride){0};
    if (mode != inherit) {
        strcpy(sites[i].host, host);
        sites[i].mode = (uint8_t)mode;
    }
    return true;
}

FeedMode tilefinch_settings_feed_override(const TilefinchSettings *profile, const char *url)
{
    return (FeedMode)view_override(profile ? profile->feed_sites : NULL, url, FEED_INHERIT);
}

FeedMode tilefinch_settings_feed_mode(const TilefinchSettings *profile, const char *url)
{
    FeedMode mode = tilefinch_settings_feed_override(profile, url);
    if (mode != FEED_INHERIT) return mode;
    return profile ? profile->feed_mode : FEED_AVAILABLE;
}

bool tilefinch_settings_set_feed_mode(TilefinchSettings *profile, const char *url, FeedMode mode)
{
    if (!profile || (unsigned)mode > FEED_INHERIT) return false;
    if (url) return set_view_override(profile->feed_sites, url, mode, FEED_INHERIT);
    if (mode == FEED_INHERIT) return false;
    profile->feed_mode = mode;
    return true;
}

PageImageMode tilefinch_settings_image_override(const TilefinchSettings *profile, const char *url)
{
    return (PageImageMode)view_override(profile ? profile->image_sites : NULL, url, PAGE_IMAGES_INHERIT);
}

PageImageMode tilefinch_settings_image_mode(const TilefinchSettings *profile, const char *url)
{
    PageImageMode mode = tilefinch_settings_image_override(profile, url);
    if (mode != PAGE_IMAGES_INHERIT) return mode;
    return profile ? profile->image_mode : PAGE_IMAGES_AUTO;
}

bool tilefinch_settings_set_image_mode(TilefinchSettings *profile, const char *url, PageImageMode mode)
{
    if (!profile || (unsigned)mode > PAGE_IMAGES_INHERIT) return false;
    if (url) {
        if (!set_view_override(profile->image_sites, url, mode, PAGE_IMAGES_INHERIT))
            return false;
        profile->has_image_overrides = false;
        for (size_t i = 0; i < VIEW_SITE_LIMIT; i++)
            if (profile->image_sites[i].host[0]) profile->has_image_overrides = true;
        return true;
    }
    if (mode == PAGE_IMAGES_INHERIT) return false;
    profile->image_mode = mode;
    return true;
}

bool tilefinch_settings_images_automatic(const void *profile, const char *url)
{
    const TilefinchSettings *p = profile;
    /* No site parsing in the ordinary per-image path. */
    return !p || (p->has_image_overrides ? tilefinch_settings_image_mode(p, url)
                                        : p->image_mode) == PAGE_IMAGES_AUTO;
}

bool tilefinch_settings_set_heavy_pages_mode(
    TilefinchSettings *profile, BrowserHeavyPagesMode mode)
{
    if (profile == NULL || (unsigned) mode
            >= (unsigned) BROWSER_HEAVY_PAGES_MODE_COUNT) return false;
    profile->heavy_pages_mode = mode;
    return true;
}

bool tilefinch_settings_set_heavy_site_allowed(
    TilefinchSettings *profile, const char *url, bool allowed)
{
    char site[CONTENT_BLOCKER_HOST_LIMIT];
    if (profile == NULL || !content_blocker_site_from_url(url, site))
        return false;
    bool present = tilefinch_settings_heavy_site_allowed(profile, url);
    if (!allowed) {
        profile_remove_exact_site(profile->heavy_sites,
                                  &profile->heavy_site_count, site);
        return true;
    }
    if (present) return true;
    if (profile->heavy_site_count >= BROWSER_PROFILE_HEAVY_SITE_LIMIT)
        return false;
    snprintf(profile->heavy_sites[profile->heavy_site_count++],
             CONTENT_BLOCKER_HOST_LIMIT, "%s", site);
    return true;
}

bool tilefinch_settings_set_site_script_memory_stopped(
    TilefinchSettings *profile, const char *url, bool stopped)
{
    char site[CONTENT_BLOCKER_HOST_LIMIT];
    if (profile == NULL || !content_blocker_site_from_url(url, site))
        return false;
    bool present = tilefinch_settings_site_script_memory_stopped(profile, url);
    if (!stopped) {
        profile_remove_exact_site(profile->script_memory_sites,
                                  &profile->script_memory_site_count, site);
        return present;
    }
    /* A note names a visited site: none is kept with URL history off. */
    if (present || !profile->history_enabled) return false;
    if (profile->script_memory_site_count
            >= BROWSER_PROFILE_SCRIPT_MEMORY_SITE_LIMIT) {
        char oldest[CONTENT_BLOCKER_HOST_LIMIT];
        memcpy(oldest, profile->script_memory_sites[0], sizeof(oldest));
        profile_remove_exact_site(profile->script_memory_sites,
                                  &profile->script_memory_site_count, oldest);
    }
    snprintf(profile->script_memory_sites[profile->script_memory_site_count++],
             CONTENT_BLOCKER_HOST_LIMIT, "%s", site);
    return true;
}

bool tilefinch_settings_set_site_loads_in_full(
    TilefinchSettings *profile, const char *url, bool full)
{
    char site[CONTENT_BLOCKER_HOST_LIMIT];
    if (profile == NULL || !content_blocker_site_from_url(url, site))
        return false;
    bool present = tilefinch_settings_site_loads_in_full(profile, url);
    if (!full) {
        profile_remove_exact_site(profile->script_memory_full_sites,
                                  &profile->script_memory_full_site_count,
                                  site);
        return present;
    }
    if (present || !profile->history_enabled) return false;
    if (profile->script_memory_full_site_count
            >= BROWSER_PROFILE_SCRIPT_MEMORY_SITE_LIMIT) {
        char oldest[CONTENT_BLOCKER_HOST_LIMIT];
        memcpy(oldest, profile->script_memory_full_sites[0], sizeof(oldest));
        profile_remove_exact_site(profile->script_memory_full_sites,
                                  &profile->script_memory_full_site_count,
                                  oldest);
    }
    snprintf(profile->script_memory_full_sites[
                 profile->script_memory_full_site_count++],
             CONTENT_BLOCKER_HOST_LIMIT, "%s", site);
    return true;
}

bool tilefinch_settings_set_basic_fallback_mode(
    TilefinchSettings *profile, BrowserBasicFallbackMode mode)
{
    if (profile == NULL || (unsigned) mode
            >= (unsigned) BROWSER_BASIC_FALLBACK_MODE_COUNT) return false;
    profile->basic_fallback_mode = mode;
    return true;
}

void tilefinch_settings_set_reader_auto_mode(
    TilefinchSettings *profile, bool enabled)
{
    if (profile != NULL) profile->reader_auto_mode = enabled;
}

bool tilefinch_settings_reader_site_font_percent(
    const TilefinchSettings *profile, const char *url, unsigned *percent)
{
    if (profile == NULL || url == NULL || percent == NULL
        || !profile->remember_reader_site_scale) return false;
    char site[CONTENT_BLOCKER_HOST_LIMIT];
    if (!content_blocker_site_from_url(url, site)) return false;
    for (size_t i = 0; i < profile->reader_site_count; i++) {
        if (strcmp(profile->reader_sites[i].site, site) == 0) {
            *percent = profile->reader_sites[i].percent;
            return true;
        }
    }
    return false;
}

bool tilefinch_settings_record_reader_site_font_percent(
    TilefinchSettings *profile, const char *url, unsigned percent)
{
    if (profile == NULL || url == NULL
        || !profile->remember_reader_site_scale
        || !profile_valid_percent(percent)) return false;
    char site[CONTENT_BLOCKER_HOST_LIMIT];
    if (!content_blocker_site_from_url(url, site)) return false;
    size_t found = profile->reader_site_count;
    for (size_t i = 0; i < profile->reader_site_count; i++) {
        if (strcmp(profile->reader_sites[i].site, site) == 0) {
            found = i;
            break;
        }
    }
    BrowserReaderSiteScale replacement = { .percent = percent };
    if (found < profile->reader_site_count)
        replacement.always = profile->reader_sites[found].always;
    snprintf(replacement.site, sizeof(replacement.site), "%s", site);
    if (found < profile->reader_site_count) {
        memmove(&profile->reader_sites[1], &profile->reader_sites[0],
                found * sizeof(profile->reader_sites[0]));
    } else {
        size_t retained = profile->reader_site_count;
        if (retained >= BROWSER_PROFILE_READER_SITE_LIMIT)
            retained = BROWSER_PROFILE_READER_SITE_LIMIT - 1u;
        memmove(&profile->reader_sites[1], &profile->reader_sites[0],
                retained * sizeof(profile->reader_sites[0]));
        if (profile->reader_site_count < BROWSER_PROFILE_READER_SITE_LIMIT)
            profile->reader_site_count++;
    }
    profile->reader_sites[0] = replacement;
    return true;
}

bool tilefinch_settings_reader_site_always(
    const TilefinchSettings *profile, const char *url)
{
    if (profile == NULL || url == NULL) return false;
    char site[CONTENT_BLOCKER_HOST_LIMIT];
    if (!content_blocker_site_from_url(url, site)) return false;
    for (size_t i = 0; i < profile->reader_site_count; i++)
        if (strcmp(profile->reader_sites[i].site, site) == 0)
            return profile->reader_sites[i].always;
    return false;
}

bool tilefinch_settings_set_reader_site_always(
    TilefinchSettings *profile, const char *url, bool enabled)
{
    if (profile == NULL || url == NULL) return false;
    char site[CONTENT_BLOCKER_HOST_LIMIT];
    if (!content_blocker_site_from_url(url, site)) return false;
    size_t found = profile->reader_site_count;
    for (size_t i = 0; i < profile->reader_site_count; i++)
        if (strcmp(profile->reader_sites[i].site, site) == 0) {
            found = i;
            break;
        }
    if (!enabled && found == profile->reader_site_count) return true;
    if (!enabled && !profile->remember_reader_site_scale) {
        if (found + 1u < profile->reader_site_count)
            memmove(&profile->reader_sites[found],
                    &profile->reader_sites[found + 1u],
                    (profile->reader_site_count - found - 1u)
                        * sizeof(profile->reader_sites[0]));
        memset(&profile->reader_sites[--profile->reader_site_count], 0,
               sizeof(profile->reader_sites[0]));
        return true;
    }
    if (found < profile->reader_site_count) {
        profile->reader_sites[found].always = enabled;
        return true;
    }
    BrowserReaderSiteScale added = {.percent = 100, .always = true};
    snprintf(added.site, sizeof(added.site), "%s", site);
    size_t retained = profile->reader_site_count;
    if (retained >= BROWSER_PROFILE_READER_SITE_LIMIT)
        retained = BROWSER_PROFILE_READER_SITE_LIMIT - 1u;
    memmove(&profile->reader_sites[1], &profile->reader_sites[0],
            retained * sizeof(profile->reader_sites[0]));
    profile->reader_sites[0] = added;
    if (profile->reader_site_count < BROWSER_PROFILE_READER_SITE_LIMIT)
        profile->reader_site_count++;
    return true;
}

size_t tilefinch_settings_reader_site_count(const TilefinchSettings *profile)
{
    return profile == NULL ? 0u : profile->reader_site_count;
}

bool tilefinch_settings_content_blocker_site_allowed(
    const TilefinchSettings *profile, const char *url)
{
    if (profile == NULL || url == NULL) return false;
    char site[CONTENT_BLOCKER_HOST_LIMIT];
    if (!content_blocker_site_from_url(url, site)) return false;
    for (size_t i = 0;
         i < profile->content_blocker_allowed_site_count; i++) {
        if (strcmp(profile->content_blocker_allowed_sites[i], site) == 0)
            return true;
    }
    return false;
}

static bool profile_security_site_allowed(
    const char (*sites)[CONTENT_BLOCKER_HOST_LIMIT], size_t count,
    const char *url)
{
    char site[CONTENT_BLOCKER_HOST_LIMIT];
    if (sites == NULL || url == NULL
        || !content_blocker_site_from_url(url, site)) return false;
    for (size_t i = 0; i < count; i++)
        if (strcmp(sites[i], site) == 0) return true;
    return false;
}

static bool profile_security_site_set(
    char (*sites)[CONTENT_BLOCKER_HOST_LIMIT], size_t *count,
    const char *url, bool allowed)
{
    char site[CONTENT_BLOCKER_HOST_LIMIT];
    if (sites == NULL || count == NULL || url == NULL
        || !content_blocker_site_from_url(url, site)) return false;
    size_t found = *count;
    for (size_t i = 0; i < *count; i++)
        if (strcmp(sites[i], site) == 0) { found = i; break; }
    if (allowed) {
        if (found < *count) return true;
        if (*count >= BROWSER_PROFILE_SECURITY_SITE_LIMIT) return false;
        snprintf(sites[(*count)++], sizeof(sites[0]), "%s", site);
        return true;
    }
    if (found == *count) return true;
    if (found + 1u < *count)
        memmove(sites[found], sites[found + 1u],
                (*count - found - 1u) * sizeof(sites[0]));
    memset(sites[--*count], 0, sizeof(sites[0]));
    return true;
}

bool tilefinch_settings_third_party_cookie_site_allowed(
    const TilefinchSettings *profile, const char *url)
{
    return profile != NULL && profile_security_site_allowed(
        profile->third_party_cookie_allowed_sites,
        profile->third_party_cookie_allowed_site_count, url);
}

bool tilefinch_settings_set_third_party_cookie_site_allowed(
    TilefinchSettings *profile, const char *url, bool allowed)
{
    return profile != NULL && profile_security_site_set(
        profile->third_party_cookie_allowed_sites,
        &profile->third_party_cookie_allowed_site_count, url, allowed);
}

bool tilefinch_settings_cookie_banner_hidden(
    const TilefinchSettings *profile, const char *url)
{
    if (profile == NULL || url == NULL) return false;
    char site[CONTENT_BLOCKER_HOST_LIMIT];
    if (!content_blocker_site_from_url(url, site)
        || strcmp(site, "tilefinch.local") == 0) return false;
    return !profile_security_site_allowed(
        profile->cookie_banner_visible_sites,
        profile->cookie_banner_visible_site_count, url);
}

bool tilefinch_settings_set_cookie_banner_hidden(
    TilefinchSettings *profile, const char *url, bool hidden)
{
    char site[CONTENT_BLOCKER_HOST_LIMIT];
    if (profile == NULL || !content_blocker_site_from_url(url, site)
        || strcmp(site, "tilefinch.local") == 0) return false;
    /* The table stores exceptions (visible banners), so the public API keeps
       the common/default case positive while persistence stays sparse. */
    return profile_security_site_set(
        profile->cookie_banner_visible_sites,
        &profile->cookie_banner_visible_site_count, url, !hidden);
}

bool tilefinch_settings_set_content_blocker_site_allowed(
    TilefinchSettings *profile, const char *url, bool allowed)
{
    if (profile == NULL || url == NULL) return false;
    char site[CONTENT_BLOCKER_HOST_LIMIT];
    if (!content_blocker_site_from_url(url, site)) return false;
    size_t found = profile->content_blocker_allowed_site_count;
    for (size_t i = 0;
         i < profile->content_blocker_allowed_site_count; i++) {
        if (strcmp(profile->content_blocker_allowed_sites[i], site) == 0) {
            found = i;
            break;
        }
    }
    if (allowed) {
        if (found < profile->content_blocker_allowed_site_count) return true;
        if (profile->content_blocker_allowed_site_count
                >= CONTENT_BLOCKER_ALLOW_SITE_LIMIT) return false;
        snprintf(
            profile->content_blocker_allowed_sites[
                profile->content_blocker_allowed_site_count++],
            CONTENT_BLOCKER_HOST_LIMIT, "%s", site);
        return true;
    }
    if (found == profile->content_blocker_allowed_site_count) return true;
    size_t remaining = profile->content_blocker_allowed_site_count
                       - found - 1u;
    if (remaining != 0) {
        memmove(
            &profile->content_blocker_allowed_sites[found],
            &profile->content_blocker_allowed_sites[found + 1u],
            remaining * sizeof(profile->content_blocker_allowed_sites[0]));
    }
    profile->content_blocker_allowed_site_count--;
    memset(
        profile->content_blocker_allowed_sites[
            profile->content_blocker_allowed_site_count],
        0, CONTENT_BLOCKER_HOST_LIMIT);
    return true;
}

size_t tilefinch_settings_content_blocker_allowed_site_count(
    const TilefinchSettings *profile)
{
    return profile == NULL ? 0
        : profile->content_blocker_allowed_site_count;
}

const char *tilefinch_settings_content_blocker_allowed_site(
    const TilefinchSettings *profile, size_t index)
{
    return profile == NULL
        || index >= profile->content_blocker_allowed_site_count
        ? NULL : profile->content_blocker_allowed_sites[index];
}

bool tilefinch_settings_import_content_blocker_allowed_sites(
    TilefinchSettings *profile, const char *path,
    TilefinchSettingsAllowlistImport *result)
{
    TilefinchSettingsAllowlistImport local = {0};
    if (result != NULL) *result = local;
    if (!settings_active(profile) || path == NULL || path[0] == '\0') return false;
    FILE *file = store_open(path, "rb");
    if (file == NULL) return false;
    char line[PROFILE_ALLOWLIST_LINE_LIMIT];
    size_t bytes = 0;
    bool profile_records = false;
    bool first_line = true;
    while (fgets(line, sizeof(line), file) != NULL) {
        size_t physical = strlen(line);
        bytes += physical;
        if (bytes > PROFILE_ALLOWLIST_FILE_LIMIT) {
            local.truncated = true;
            break;
        }
        bool complete = physical != 0
            && (line[physical - 1u] == '\n' || feof(file));
        if (!complete) {
            int byte;
            while ((byte = fgetc(file)) != EOF && byte != '\n') {
                if (++bytes > PROFILE_ALLOWLIST_FILE_LIMIT) break;
            }
            local.ignored++;
            if (bytes > PROFILE_ALLOWLIST_FILE_LIMIT) {
                local.truncated = true;
                break;
            }
            first_line = false;
            continue;
        }
        line[strcspn(line, "\r\n")] = '\0';
        if (first_line && strcmp(line, "TILEFINCH_PROFILE\t1") == 0) {
            profile_records = true;
            first_line = false;
            continue;
        }
        first_line = false;
        char decoded[CONTENT_BLOCKER_HOST_LIMIT];
        const char *candidate = line;
        if (profile_records) {
            if (strncmp(line, "A\t", 2) != 0) continue;
            if (!profile_decode(
                    line + 2, decoded, sizeof(decoded))) {
                local.ignored++;
                continue;
            }
            candidate = decoded;
        } else {
            while (*candidate == ' ' || *candidate == '\t') candidate++;
            char *end = (char *) candidate + strlen(candidate);
            while (end > candidate
                   && isspace((unsigned char) end[-1])) *--end = '\0';
            if (*candidate == '\0' || *candidate == '!' || *candidate == '#')
                continue;
        }
        char url[CONTENT_BLOCKER_HOST_LIMIT + 16u];
        const char *site_url = candidate;
        if (strncmp(candidate, "https://", 8) == 0
            || strncmp(candidate, "http://", 7) == 0) {
        } else {
            if (!profile_valid_block_site(candidate)
                || snprintf(url, sizeof(url), "https://%s/", candidate)
                       >= (int) sizeof(url)) {
                local.ignored++;
                continue;
            }
            site_url = url;
        }
        if (tilefinch_settings_content_blocker_site_allowed(profile, site_url)) {
            local.duplicate++;
            continue;
        }
        if (profile->content_blocker_allowed_site_count
                >= CONTENT_BLOCKER_ALLOW_SITE_LIMIT) {
            local.resident_full = true;
            break;
        }
        if (!tilefinch_settings_set_content_blocker_site_allowed(
                profile, site_url, true)) {
            local.ignored++;
            continue;
        }
        local.added++;
    }
    bool okay = fclose(file) == 0;
    if (result != NULL) *result = local;
    return okay;
}

size_t tilefinch_settings_bookmark_count(const TilefinchSettings *profile)
{
    return profile == NULL ? 0 : profile->bookmark_count;
}

const TilefinchSettingsPage *tilefinch_settings_bookmark(
    const TilefinchSettings *profile, size_t index)
{
    return profile == NULL || index >= profile->bookmark_count
        ? NULL : &profile->bookmarks[index];
}

size_t tilefinch_settings_history_count(const TilefinchSettings *profile)
{
    return profile == NULL ? 0 : profile->history_count;
}

const TilefinchSettingsPage *tilefinch_settings_history(
    const TilefinchSettings *profile, size_t index)
{
    return profile == NULL || index >= profile->history_count
        ? NULL : &profile->history[index];
}

/*
 * Forgetting one address. History is a recency-ordered list, so an entry is
 * removed by closing the gap rather than tombstoning it. On a successful
 * save the new primary omits it; the earlier generation may still be in
 * the profile's recovery backup.
 */
bool tilefinch_settings_forget_history(TilefinchSettings *profile, const char *url)
{
    if (profile == NULL || url == NULL || url[0] == '\0') return false;
    /* Forgetting where the reader went forgets the site's script-memory
       note too. */
    (void) tilefinch_settings_set_site_script_memory_stopped(profile, url, false);
    (void) tilefinch_settings_set_site_loads_in_full(profile, url, false);
    for (size_t i = 0; i < profile->history_count; i++) {
        if (strcmp(profile->history[i].url, url) != 0) continue;
        size_t remaining = profile->history_count - i - 1u;
        if (remaining != 0) {
            memmove(
                &profile->history[i], &profile->history[i + 1u],
                remaining * sizeof(profile->history[0]));
        }
        profile->history_count--;
        memset(
            &profile->history[profile->history_count], 0,
            sizeof(profile->history[0]));
        return true;
    }
    return false;
}

static unsigned char profile_ascii_lower(unsigned char value)
{
    return value >= 'A' && value <= 'Z'
        ? (unsigned char) (value + ('a' - 'A')) : value;
}

static bool profile_ascii_prefix(const char *text, const char *query)
{
    if (text == NULL || query == NULL) return false;
    while (*query != '\0') {
        if (*text == '\0'
            || profile_ascii_lower((unsigned char) *text++)
                   != profile_ascii_lower((unsigned char) *query++))
            return false;
    }
    return true;
}

static bool profile_ascii_contains(
    const char *text, const char *query, bool word_prefix)
{
    if (text == NULL || query == NULL || query[0] == '\0') return false;
    for (size_t at = 0; text[at] != '\0'; at++) {
        if (word_prefix && at != 0
            && (isalnum((unsigned char) text[at - 1u])
                || text[at - 1u] == '_')) continue;
        if (profile_ascii_prefix(text + at, query)) return true;
    }
    return false;
}

bool tilefinch_settings_bookmark_matches(const TilefinchSettings *profile, size_t index,
                                      const char *query)
{
    const TilefinchSettingsPage *page = tilefinch_settings_bookmark(profile, index);
    return page && (!query || !*query || profile_ascii_contains(page->title, query, false)
        || profile_ascii_contains(page->url, query, false)
        || profile_ascii_contains(profile->bookmark_groups[index], query, false));
}

static const char *profile_searchable_url(const char *url)
{
    if (url == NULL) return "";
    if (strncasecmp(url, "https://", 8) == 0) url += 8;
    else if (strncasecmp(url, "http://", 7) == 0) url += 7;
    if (strncasecmp(url, "www.", 4) == 0) url += 4;
    return url;
}

static unsigned profile_suggestion_rank(
    const TilefinchSettingsPage *page, const char *query)
{
    const char *url = profile_searchable_url(page->url);
    if (profile_ascii_prefix(page->title, query)) return 0;
    if (profile_ascii_prefix(url, query)) return 1;
    if (profile_ascii_contains(page->title, query, true)) return 2;
    if (profile_ascii_contains(page->title, query, false)) return 3;
    if (profile_ascii_contains(url, query, false)) return 4;
    return UINT_MAX;
}

static void profile_suggestion_consider(
    const TilefinchSettingsPage *page, bool bookmark, size_t recency,
    const char *query, TilefinchSettingsSuggestion *suggestions,
    unsigned scores[BROWSER_PROFILE_SUGGESTION_LIMIT], size_t *count,
    size_t capacity)
{
    unsigned rank = profile_suggestion_rank(page, query);
    if (rank == UINT_MAX) return;
    for (size_t i = 0; i < *count; i++) {
        if (strcmp(suggestions[i].url, page->url) == 0) return;
    }
    unsigned recency_score =
        (unsigned) (recency > 99u ? 99u : recency) * 10u;
    unsigned visit_credit = page->visits > 99u ? 495u
                                               : page->visits * 5u;
    unsigned score = rank * 10000u + (bookmark ? 0u : 1000u)
        + (recency_score > visit_credit
               ? recency_score - visit_credit : 0u);
    size_t insert = 0;
    while (insert < *count && scores[insert] <= score) insert++;
    if (insert >= capacity) return;
    size_t move = *count < capacity ? *count - insert
                                    : capacity - insert - 1u;
    if (move != 0) {
        memmove(suggestions + insert + 1u, suggestions + insert,
                move * sizeof(*suggestions));
        memmove(scores + insert + 1u, scores + insert,
                move * sizeof(*scores));
    }
    suggestions[insert] = (TilefinchSettingsSuggestion) {
        .url = page->url,
        .title = page->title,
        .bookmark = bookmark
    };
    scores[insert] = score;
    if (*count < capacity) (*count)++;
}

size_t tilefinch_settings_suggest(
    const TilefinchSettings *profile, const char *query,
    TilefinchSettingsSuggestion *suggestions, size_t capacity)
{
    if (profile == NULL || query == NULL || query[0] == '\0'
        || suggestions == NULL || capacity == 0) return 0;
    query = profile_searchable_url(query);
    if (query[0] == '\0') return 0;
    if (capacity > BROWSER_PROFILE_SUGGESTION_LIMIT)
        capacity = BROWSER_PROFILE_SUGGESTION_LIMIT;
    memset(suggestions, 0, capacity * sizeof(*suggestions));
    unsigned scores[BROWSER_PROFILE_SUGGESTION_LIMIT] = {0};
    size_t count = 0;
    for (size_t i = 0; i < profile->bookmark_count; i++) {
        profile_suggestion_consider(
            &profile->bookmarks[i], true, i, query,
            suggestions, scores, &count, capacity);
    }
    if (profile->history_enabled) {
        for (size_t i = 0; i < profile->history_count; i++) {
            profile_suggestion_consider(
                &profile->history[i], false, i, query,
                suggestions, scores, &count, capacity);
        }
    }
    return count;
}

bool tilefinch_settings_reading_enabled(const TilefinchSettings *profile)
{
    return profile && profile->reading_enabled;
}

void tilefinch_settings_set_reading_enabled(TilefinchSettings *profile, bool enabled)
{
    if (!profile) return;
    profile->reading_enabled = enabled;
    if (!enabled) memset(profile->reading, 0, sizeof(profile->reading));
}

ReadingPosition tilefinch_settings_reading(const TilefinchSettings *profile, uint64_t key)
{
    if (key && tilefinch_settings_reading_enabled(profile))
        for (size_t i = 0; i < BROWSER_PROFILE_RESUME_LIMIT; i++)
            if (profile->reading[i].key == key) return profile->reading[i];
    return (ReadingPosition){0};
}

bool tilefinch_settings_record_reading(TilefinchSettings *profile, ReadingPosition p)
{
    if (!tilefinch_settings_reading_enabled(profile) || !p.key
        || p.maximum <= 0 || p.y < 0 || p.y > p.maximum) return false;
    ReadingPosition *list = profile->reading;
    size_t i = 0;
    while (i < BROWSER_PROFILE_RESUME_LIMIT && list[i].key != p.key) i++;
    if (p.y == 0 || p.y == p.maximum) {
        if (i == BROWSER_PROFILE_RESUME_LIMIT) return false;
        memmove(list + i, list + i + 1, (BROWSER_PROFILE_RESUME_LIMIT - i - 1) * sizeof(*list));
        list[BROWSER_PROFILE_RESUME_LIMIT - 1] = (ReadingPosition){0};
    } else {
        if (i == 0 && list[0].y == p.y && list[0].maximum == p.maximum) return false;
        if (i == BROWSER_PROFILE_RESUME_LIMIT) i--;
        memmove(list + 1, list, i * sizeof(*list));
        list[0] = p;
    }
    return true;
}

bool tilefinch_settings_save_playback_positions(const TilefinchSettings *profile)
{
    return profile != NULL && profile->save_playback_positions;
}

bool tilefinch_settings_clear_playback_positions(TilefinchSettings *profile)
{
    if (profile == NULL) return false;
    bool changed = profile->resume_count != 0;
    memset(profile->resumes, 0, sizeof(profile->resumes));
    profile->resume_count = 0;
    return changed;
}

void tilefinch_settings_set_save_playback_positions(
    TilefinchSettings *profile, bool enabled)
{
    if (profile == NULL) return;
    profile->save_playback_positions = enabled;
    if (!enabled) (void) tilefinch_settings_clear_playback_positions(profile);
}

bool tilefinch_settings_record_resume(
    TilefinchSettings *profile, const char *video_id,
    uint64_t position_us, uint64_t duration_us)
{
    if (!tilefinch_settings_save_playback_positions(profile)
        || video_id == NULL || video_id[0] == '\0'
        || strlen(video_id) >= sizeof(profile->resumes[0].video_id))
        return false;
    size_t found = profile->resume_count;
    for (size_t i = 0; i < profile->resume_count; i++) {
        if (strcmp(profile->resumes[i].video_id, video_id) == 0) {
            found = i;
            break;
        }
    }
    if (found < profile->resume_count) {
        TilefinchSettingsResume existing = profile->resumes[found];
        if (found == 0
            && existing.position_us == position_us
            && existing.duration_us == duration_us) return false;
        memmove(
            &profile->resumes[1], &profile->resumes[0],
            found * sizeof(*profile->resumes));
        profile->resumes[0] = existing;
    } else {
        size_t move = profile->resume_count < BROWSER_PROFILE_RESUME_LIMIT
            ? profile->resume_count : BROWSER_PROFILE_RESUME_LIMIT - 1u;
        memmove(
            &profile->resumes[1], &profile->resumes[0],
            move * sizeof(*profile->resumes));
        if (profile->resume_count < BROWSER_PROFILE_RESUME_LIMIT)
            profile->resume_count++;
        memset(&profile->resumes[0], 0, sizeof(profile->resumes[0]));
        profile_copy(
            profile->resumes[0].video_id,
            sizeof(profile->resumes[0].video_id), video_id);
    }
    profile->resumes[0].position_us = position_us;
    profile->resumes[0].duration_us = duration_us;
    return true;
}

bool tilefinch_settings_resume(
    const TilefinchSettings *profile, const char *video_id,
    TilefinchSettingsResume *resume)
{
    if (!tilefinch_settings_save_playback_positions(profile)
        || video_id == NULL || resume == NULL) return false;
    for (size_t i = 0; i < profile->resume_count; i++) {
        if (strcmp(profile->resumes[i].video_id, video_id) == 0) {
            *resume = profile->resumes[i];
            return true;
        }
    }
    return false;
}

static uint32_t recovery_checksum(const char *url, int scroll_y)
{
    uint32_t hash = UINT32_C(2166136261);
    const unsigned char *at = (const unsigned char *) url;
    while (at != NULL && *at != '\0') {
        hash ^= *at++;
        hash *= UINT32_C(16777619);
    }
    for (unsigned shift = 0; shift < 32; shift += 8) {
        hash ^= (uint32_t) scroll_y >> shift;
        hash *= UINT32_C(16777619);
    }
    return hash;
}

bool browser_recovery_save(
    const char *path, const char *url, int scroll_y)
{
    if (path == NULL || path[0] == '\0'
        || !browser_recovery_url_supported(url)) return false;
    if (scroll_y < 0) scroll_y = 0;
    char temporary[1200];
    char encoded[BROWSER_PROFILE_URL_LIMIT * 3u];
    if (!tilefinch_platform_transaction_paths(path, temporary, NULL, sizeof(temporary))
        || !profile_encode(url, encoded, sizeof(encoded))) return false;
    FILE *file = store_open(temporary, "wb");
    if (file == NULL) return false;
    uint32_t checksum = recovery_checksum(url, scroll_y);
    bool ok = fputs("TILEFINCH_RECOVERY\t1\nN\t", file) >= 0
        && fputs(encoded, file) >= 0
        && tilefinch_platform_file_printf(
               file, "\t%d\t%08x\n", scroll_y, (unsigned) checksum) > 0;
    return tilefinch_platform_finish_file(file, ok, temporary, path, NULL);
}

bool browser_recovery_load(
    const char *path, TilefinchRecoveryCheckpoint *checkpoint)
{
    if (path == NULL || path[0] == '\0' || checkpoint == NULL)
        return false;
    memset(checkpoint, 0, sizeof(*checkpoint));
    FILE *file = tilefinch_platform_open_committed(path);
    if (file == NULL) return false;
    char header[64] = {0};
    char line[BROWSER_PROFILE_URL_LIMIT * 3u + 64u];
    bool ok = fgets(header, sizeof(header), file) != NULL;
    header[strcspn(header, "\r\n")] = '\0';
    ok = ok && strcmp(header, "TILEFINCH_RECOVERY\t1") == 0
        && fgets(line, sizeof(line), file) != NULL;
    ok = fclose(file) == 0 && ok;
    if (!ok) return false;
    line[strcspn(line, "\r\n")] = '\0';
    char *encoded = strchr(line, '\t');
    if (encoded == NULL || strncmp(line, "N\t", 2) != 0) return false;
    encoded++;
    char *scroll_text = strchr(encoded, '\t');
    if (scroll_text == NULL) return false;
    *scroll_text++ = '\0';
    char *checksum_text = strchr(scroll_text, '\t');
    if (checksum_text == NULL) return false;
    *checksum_text++ = '\0';
    char *scroll_end = NULL;
    long parsed_scroll = strtol(scroll_text, &scroll_end, 10);
    char *checksum_end = NULL;
    unsigned long parsed_checksum =
        strtoul(checksum_text, &checksum_end, 16);
    if (scroll_end == scroll_text || *scroll_end != '\0'
        || parsed_scroll < 0 || parsed_scroll > INT_MAX
        || checksum_end == checksum_text || *checksum_end != '\0'
        || parsed_checksum > UINT32_MAX
        || !profile_decode(
               encoded, checkpoint->url, sizeof(checkpoint->url))
        || !browser_recovery_url_supported(checkpoint->url)) {
        memset(checkpoint, 0, sizeof(*checkpoint));
        return false;
    }
    checkpoint->scroll_y = (int) parsed_scroll;
    if ((uint32_t) parsed_checksum
            != recovery_checksum(checkpoint->url, checkpoint->scroll_y)) {
        memset(checkpoint, 0, sizeof(*checkpoint));
        return false;
    }
    return true;
}

bool browser_recovery_clear(const char *path)
{
    if (path == NULL || path[0] == '\0') return false;
    char sidecar[1200];
    return tilefinch_platform_clear_transaction(path, false, sidecar, sizeof(sidecar));
}

static bool profile_html_reserve(ProfileHtml *html, size_t addition)
{
    if (addition > PROFILE_HTML_LIMIT
        || html->length > PROFILE_HTML_LIMIT - addition) return false;
    size_t needed = html->length + addition + 1u;
    if (needed <= html->capacity) return true;
    size_t capacity = html->capacity == 0 ? 4096u : html->capacity;
    while (capacity < needed && capacity < PROFILE_HTML_LIMIT + 1u)
        capacity *= 2u;
    if (capacity > PROFILE_HTML_LIMIT + 1u)
        capacity = PROFILE_HTML_LIMIT + 1u;
    char *grown = budget_realloc_category(
        html->budget, BUDGET_CATEGORY_RESOURCE, html->data, capacity);
    if (grown == NULL) return false;
    html->data = grown;
    html->capacity = capacity;
    return true;
}

static bool profile_html_text(ProfileHtml *html, const char *text)
{
    size_t length = strlen(text);
    if (!profile_html_reserve(html, length)) return false;
    memcpy(html->data + html->length, text, length + 1u);
    html->length += length;
    return true;
}

static bool profile_html_escape(ProfileHtml *html, const char *text)
{
    for (const unsigned char *at = (const unsigned char *)
             (text == NULL ? "" : text); *at != '\0'; at++) {
        const char *escaped = NULL;
        if (*at == '&') escaped = "&amp;";
        else if (*at == '<') escaped = "&lt;";
        else if (*at == '>') escaped = "&gt;";
        else if (*at == '"') escaped = "&quot;";
        if (escaped != NULL) {
            if (!profile_html_text(html, escaped)) return false;
        } else {
            char byte[2] = {(char) *at, '\0'};
            if (!profile_html_text(html, byte)) return false;
        }
    }
    return true;
}

bool tilefinch_settings_document(TilefinchSettings *profile,
                                 TilefinchSettingsCollection collection,
                                 TilefinchSettingsDocument *document)
{
    if (!document) return false;
    *document = (TilefinchSettingsDocument){0};
    if (!settings_active(profile)) return false;
    const char *url;
    switch (collection) {
    case TILEFINCH_SETTINGS_HOME: url = BROWSER_PROFILE_HOMEPAGE_URL; break;
    case TILEFINCH_SETTINGS_BOOKMARKS: url = "https://tilefinch.local/bookmarks"; break;
    case TILEFINCH_SETTINGS_HISTORY: url = "https://tilefinch.local/history"; break;
    default: return false;
    }
    char *html;
    size_t length;
    bool ok = collection == TILEFINCH_SETTINGS_HOME
        ? browser_profile_build_homepage(profile, &html, &length)
        : browser_profile_build_page(profile, collection == TILEFINCH_SETTINGS_HISTORY,
                                     &html, &length);
    if (ok) *document = (TilefinchSettingsDocument){url, html, length};
    return ok;
}

void tilefinch_settings_release_document(TilefinchSettings *profile,
                                         TilefinchSettingsDocument *document)
{
    if (!profile || !document) return;
    budget_free(profile->budget, (void *)document->html);
    *document = (TilefinchSettingsDocument){0};
}

bool browser_profile_build_page(
    TilefinchSettings *profile, bool history,
    char **html, size_t *length)
{
    if (profile == NULL || html == NULL || length == NULL) return false;
    *html = NULL;
    *length = 0;
    ProfileHtml out = {.budget = profile->budget};
    const TilefinchSettingsPage *pages =
        history ? profile->history : profile->bookmarks;
    size_t count = history ? profile->history_count : profile->bookmark_count;
    bool ok = profile_html_text(
        &out, "<!doctype html><meta name=viewport content=\"width=device-width"
              ",initial-scale=1\"><style>*{box-sizing:border-box}body{margin:"
              "0;padding:14px;background:#f7f8f8;color:#17212b;font-family:"
              "sans-serif}h1{font-size:22px}.item{display:block;padding:12px;"
              "margin:8px 0;background:white;border:1px solid #ccd4d8;border-"
              "radius:8px;color:#17212b;text-decoration:none}.url{display:"
              "block;color:#60727e;font-size:12px;margin-top:4px;overflow-wrap:"
              "anywhere}.empty{padding:20px;background:#fff;border-radius:8px}"
              "</style><title>");
    ok = ok && profile_html_text(
        &out, history ? "History" : "Bookmarks")
        && profile_html_text(&out, "</title><h1>")
        && profile_html_text(&out, history ? "URL history" : "Bookmarks")
        && profile_html_text(&out, "</h1>");
    if (ok && history && !profile->history_enabled)
        ok = profile_html_text(
            &out, "<p class=empty>URL history is off. Enable it in Settings."
                  "</p>");
    else if (ok && count == 0)
        ok = profile_html_text(
            &out, "<p class=empty>No saved pages yet.</p>");
    for (size_t i = 0; ok && i < count; i++) {
        ok = profile_html_text(&out, "<a class=item href=\"")
            && profile_html_escape(&out, pages[i].url)
            && profile_html_text(&out, "\">")
            && profile_html_escape(&out, pages[i].title)
            && profile_html_text(&out, "<span class=url>")
            && profile_html_escape(&out, pages[i].url)
            && profile_html_text(&out, "</span></a>");
    }
    if (!ok) {
        budget_free(profile->budget, out.data);
        return false;
    }
    *html = out.data;
    *length = out.length;
    return true;
}

bool browser_profile_build_homepage(
    TilefinchSettings *profile, char **html, size_t *length)
{
    if (profile == NULL || html == NULL || length == NULL) return false;
    *html = NULL;
    *length = 0;
    ProfileHtml out = {.budget = profile->budget};
    bool ok = profile_html_text(
        &out, "<!doctype html><meta name=viewport content=\"width=device-width"
              ",initial-scale=1\"><title>My homepage</title><style>"
              "*{box-sizing:border-box}body{margin:0;padding:14px;background:"
              "#edf3f4;color:#17212b;font-family:sans-serif}h1{font-size:"
              "23px;margin:0 0 4px}.intro{color:#52646d;margin:0 0 12px;"
              "font-size:13px}.grid{display:grid;grid-template-columns:"
              "repeat(2,minmax(0,1fr));gap:9px}.item{display:block;min-height:"
              "68px;padding:11px;background:#fff;border:1px solid #c8d4d8;"
              "border-radius:9px;color:#17212b;text-decoration:none;font-"
              "weight:bold;overflow-wrap:anywhere}.url{display:block;color:"
              "#60727e;font-size:10px;font-weight:normal;margin-top:5px;"
              "overflow:hidden}.empty{padding:18px;background:#fff;border:"
              "1px solid #c8d4d8;border-radius:9px;line-height:1.35}</style>"
              "<h1>My homepage</h1><p class=intro>Your saved pages</p>");
    if (ok && profile->bookmark_count == 0) {
        ok = profile_html_text(
            &out, "<p class=empty>No homepage links yet. Open a page and choose "
                  "Page tools &gt; Add/remove bookmark.</p>");
    } else if (ok) {
        ok = profile_html_text(&out, "<div class=grid>");
        uint8_t order[BROWSER_PROFILE_BOOKMARK_LIMIT];
        tilefinch_settings_home_order(profile, order);
        for (size_t i = 0; ok && i < profile->bookmark_count; i++) {
            const TilefinchSettingsPage *page = &profile->bookmarks[order[i]];
            ok = profile_html_text(&out, "<a class=item href=\"")
                && profile_html_escape(&out, page->url)
                && profile_html_text(&out, "\">")
                && profile_html_escape(&out, page->title)
                && profile_html_text(&out, "<span class=url>")
                && profile_html_escape(&out, page->url)
                && profile_html_text(&out, "</span></a>");
        }
        ok = ok && profile_html_text(&out, "</div>");
    }
    if (!ok) {
        budget_free(profile->budget, out.data);
        return false;
    }
    *html = out.data;
    *length = out.length;
    return true;
}

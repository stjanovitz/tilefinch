/* Tilefinch Community License 1.0 — see LICENSE, Part A. */
#ifndef TILEFINCH_PREFERENCES_H
#define TILEFINCH_PREFERENCES_H

#include "tilefinch/preference_types.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Open a profile on the view before requesting settings. This capability is
   owned by that view, not a snapshot: never free it or use it after destroy.
   Use only on the view's thread, outside callbacks. Borrowed strings and
   records expire on the next mutation. Edits stay in memory until saved. */
struct TilefinchView;
typedef struct TilefinchSettings TilefinchSettings;
TilefinchSettings *tilefinch_view_settings(struct TilefinchView *view);
/* Remove stored site data. Retire any corresponding setting only if this
   operation succeeds; a failed deletion remains recoverable. */
bool tilefinch_view_forget_site_storage(struct TilefinchView *view, const char *origin);

#define BROWSER_PROFILE_BOOKMARK_LIMIT 32
#define BROWSER_PROFILE_HOME_LIMIT 6
#define BROWSER_PROFILE_BOOKMARK_GROUP_LIMIT 40
#define BROWSER_PROFILE_HISTORY_LIMIT 100
#define BROWSER_PROFILE_RESUME_LIMIT 16
#define BROWSER_PROFILE_READER_SITE_LIMIT 16
#define BROWSER_PROFILE_JAVASCRIPT_SITE_LIMIT 16
#define BROWSER_PROFILE_SECURITY_SITE_LIMIT 16
#define BROWSER_PROFILE_STORAGE_SITE_LIMIT 16
#define BROWSER_PROFILE_SUGGESTION_LIMIT 4
#define BROWSER_PROFILE_URL_LIMIT 1024
#define BROWSER_PROFILE_TITLE_LIMIT 128
#define BROWSER_PROFILE_THEME_FILE_LIMIT 48
#define BROWSER_PROFILE_TRANSIENT_CACHE_KIB 512u
#define BROWSER_PROFILE_HOMEPAGE_URL \
    "https://tilefinch.local/my-home"
/* At most two background update-metadata checks per week. */
#define BROWSER_PROFILE_UPDATE_CHECK_INTERVAL_SECONDS UINT64_C(604800)

typedef struct {
    char url[BROWSER_PROFILE_URL_LIMIT];
    int scroll_y;
} TilefinchRecoveryCheckpoint;

/* Optional last-page recovery: only an HTTP(S) URL and scroll offset.
   Start tracking after startup, poll with a monotonic microsecond clock
   while idle, or checkpoint immediately on navigation / suspension.
   Each successful checkpoint resets the view's tracking baseline. */
bool tilefinch_view_read_recovery(struct TilefinchView *, const char *path,
                                 TilefinchRecoveryCheckpoint *);
void tilefinch_view_track_recovery(struct TilefinchView *, uint64_t now_us);
bool tilefinch_view_poll_recovery(struct TilefinchView *, const char *path, uint64_t now_us);
bool tilefinch_view_checkpoint_recovery(struct TilefinchView *, const char *path, uint64_t now_us);
bool tilefinch_view_clear_recovery(struct TilefinchView *, const char *path);

/* Activate this profile's image preferences for requests in its context.
   Changes are read live. Destroying the active owner detaches its policy. */
bool tilefinch_view_use_image_preferences(struct TilefinchView *);
/* Startup falls back to Basic without overwriting the user's choice.
   Runtime changes only edit the preference if the new rules took effect.
   Apply allowlist exceptions separately after loading their settings. */
ContentBlockerMode tilefinch_view_start_blocker(struct TilefinchView *, const char *custom_path);
bool tilefinch_view_set_blocker(struct TilefinchView *, ContentBlockerMode, const char *custom_path);
bool tilefinch_view_blocker_stats(const struct TilefinchView *, ContentBlockerMetrics *);
bool tilefinch_view_set_paywall_scripts(struct TilefinchView *, bool blocked);

typedef struct {
    char url[BROWSER_PROFILE_URL_LIMIT];
    char title[BROWSER_PROFILE_TITLE_LIMIT];
    uint16_t visits;
} TilefinchSettingsPage;

typedef struct {
    char video_id[24];
    uint64_t position_us;
    uint64_t duration_us;
} TilefinchSettingsResume;

typedef enum {
    PAGE_IMAGES_AUTO, PAGE_IMAGES_MANUAL, PAGE_IMAGES_INHERIT
} PageImageMode;
PageImageMode tilefinch_settings_image_mode(const TilefinchSettings *, const char *url);
PageImageMode tilefinch_settings_image_override(const TilefinchSettings *, const char *url);
bool tilefinch_settings_set_image_mode(TilefinchSettings *, const char *url, PageImageMode);
bool tilefinch_settings_images_automatic(const void *profile, const char *url);
bool tilefinch_settings_reading_enabled(const TilefinchSettings *profile);
void tilefinch_settings_set_reading_enabled(TilefinchSettings *profile, bool enabled);
bool tilefinch_settings_record_reading(TilefinchSettings *profile, ReadingPosition position);
ReadingPosition tilefinch_settings_reading(const TilefinchSettings *profile, uint64_t key);

typedef enum {
    FEED_AVAILABLE, FEED_PREFER, FEED_OFF, FEED_INHERIT
} FeedMode;
/* NULL url selects the global default. */
FeedMode tilefinch_settings_feed_mode(const TilefinchSettings *profile, const char *url);
FeedMode tilefinch_settings_feed_override(const TilefinchSettings *profile, const char *url);
bool tilefinch_settings_set_feed_mode(TilefinchSettings *profile, const char *url, FeedMode mode);

typedef struct {
    size_t added;
    size_t duplicate;
    size_t ignored;
    bool resident_full;
    bool truncated;
} TilefinchSettingsAllowlistImport;

typedef enum {
    BROWSER_COLOR_MODE_AUTO = 0,
    BROWSER_COLOR_MODE_LIGHT,
    BROWSER_COLOR_MODE_DARK
} BrowserColorMode;

typedef enum {
    BROWSER_CHROME_THEME_FINCH = 0,
    BROWSER_CHROME_THEME_OCEAN,
    BROWSER_CHROME_THEME_PLUM,
    BROWSER_CHROME_THEME_EMBER,
    /* Serialized values are append-only. */
    BROWSER_CHROME_THEME_LIGHT,
    BROWSER_CHROME_THEME_CUSTOM,
    BROWSER_CHROME_THEME_COUNT
} BrowserChromeTheme;



/* Audio-language preference for provider video. SYSTEM follows the PSP
   setting lazily; ORIGINAL asks the provider to retain the authored default.
   Values are serialized, so append without reordering. */
typedef enum {
    BROWSER_VIDEO_LANGUAGE_SYSTEM = 0,
    BROWSER_VIDEO_LANGUAGE_ORIGINAL,
    BROWSER_VIDEO_LANGUAGE_ENGLISH,
    BROWSER_VIDEO_LANGUAGE_SPANISH,
    BROWSER_VIDEO_LANGUAGE_FRENCH,
    BROWSER_VIDEO_LANGUAGE_GERMAN,
    BROWSER_VIDEO_LANGUAGE_ITALIAN,
    BROWSER_VIDEO_LANGUAGE_PORTUGUESE,
    BROWSER_VIDEO_LANGUAGE_JAPANESE,
    BROWSER_VIDEO_LANGUAGE_KOREAN,
    BROWSER_VIDEO_LANGUAGE_CHINESE_SIMPLIFIED,
    BROWSER_VIDEO_LANGUAGE_CHINESE_TRADITIONAL,
    BROWSER_VIDEO_LANGUAGE_RUSSIAN,
    BROWSER_VIDEO_LANGUAGE_COUNT
} BrowserVideoLanguage;

/* Subtitle ranking is independent of whether captions are enabled. Values
   deliberately mirror the explicit BrowserVideoLanguage values, while the
   first two entries describe subtitle-specific sources. */
typedef enum {
    BROWSER_SUBTITLE_LANGUAGE_SYSTEM = 0,
    BROWSER_SUBTITLE_LANGUAGE_SAME_AS_AUDIO,
    BROWSER_SUBTITLE_LANGUAGE_ENGLISH,
    BROWSER_SUBTITLE_LANGUAGE_SPANISH,
    BROWSER_SUBTITLE_LANGUAGE_FRENCH,
    BROWSER_SUBTITLE_LANGUAGE_GERMAN,
    BROWSER_SUBTITLE_LANGUAGE_ITALIAN,
    BROWSER_SUBTITLE_LANGUAGE_PORTUGUESE,
    BROWSER_SUBTITLE_LANGUAGE_JAPANESE,
    BROWSER_SUBTITLE_LANGUAGE_KOREAN,
    BROWSER_SUBTITLE_LANGUAGE_CHINESE_SIMPLIFIED,
    BROWSER_SUBTITLE_LANGUAGE_CHINESE_TRADITIONAL,
    BROWSER_SUBTITLE_LANGUAGE_RUSSIAN,
    BROWSER_SUBTITLE_LANGUAGE_COUNT
} BrowserSubtitleLanguage;

/* Zero means no alternate. Explicit entries retain the same numeric language
   identities used by the audio and subtitle preferences. */
typedef enum {
    BROWSER_ALTERNATE_LANGUAGE_NONE = 0,
    BROWSER_ALTERNATE_LANGUAGE_ENGLISH = 2,
    BROWSER_ALTERNATE_LANGUAGE_SPANISH,
    BROWSER_ALTERNATE_LANGUAGE_FRENCH,
    BROWSER_ALTERNATE_LANGUAGE_GERMAN,
    BROWSER_ALTERNATE_LANGUAGE_ITALIAN,
    BROWSER_ALTERNATE_LANGUAGE_PORTUGUESE,
    BROWSER_ALTERNATE_LANGUAGE_JAPANESE,
    BROWSER_ALTERNATE_LANGUAGE_KOREAN,
    BROWSER_ALTERNATE_LANGUAGE_CHINESE_SIMPLIFIED,
    BROWSER_ALTERNATE_LANGUAGE_CHINESE_TRADITIONAL,
    BROWSER_ALTERNATE_LANGUAGE_RUSSIAN,
    BROWSER_ALTERNATE_LANGUAGE_COUNT
} BrowserAlternateLanguage;

/* Native-player caption presentation. Values are serialized; append rather
   than reorder. The deliberately small set keeps the player compositor and
   480x272 settings surface bounded. */
typedef enum {
    BROWSER_SUBTITLE_SIZE_STANDARD = 0,
    BROWSER_SUBTITLE_SIZE_SMALL,
    BROWSER_SUBTITLE_SIZE_COUNT
} BrowserSubtitleSize;

typedef enum {
    BROWSER_SUBTITLE_BACKGROUND_BOX = 0,
    BROWSER_SUBTITLE_BACKGROUND_SHADOW,
    BROWSER_SUBTITLE_BACKGROUND_COUNT
} BrowserSubtitleBackground;

/*
 * How a decoded video frame is scaled onto the panel.
 *
 * Smooth is bilinear, drawn by the graphics engine, and is the default: it
 * was chosen on measured PSNR/SSIM and side-by-sides of real frames, and it
 * costs the main CPU almost nothing because the GE does the work. Sharp is
 * the software scaler's nearest neighbour -- a genuinely different pipeline,
 * not the same filter with a flag flipped -- kept because some viewers prefer
 * hard pixel edges on low-resolution sources, and because it is what runs
 * whenever the graphics engine is unavailable.
 */
typedef enum {
    BROWSER_VIDEO_SCALING_SMOOTH = 0,
    BROWSER_VIDEO_SCALING_SHARP = 1
} BrowserVideoScaling;

/* Zero so a fresh or older profile uses the Smart default. */
typedef enum {
    BROWSER_SCREEN_TIMEOUT_SMART = 0,
    BROWSER_SCREEN_TIMEOUT_SYSTEM,
    BROWSER_SCREEN_TIMEOUT_ALWAYS_ON,
    BROWSER_SCREEN_TIMEOUT_MODE_COUNT
} BrowserScreenTimeoutMode;

typedef enum {
    BROWSER_TEXT_ENTRY_OSK = 0,
    BROWSER_TEXT_ENTRY_DANZEFF
} BrowserTextEntryMode;

typedef enum {
    BROWSER_READER_FONT_SANS = 0,
    BROWSER_READER_FONT_SERIF
} BrowserReaderFont;

/* What Tilefinch does by itself when page scripts stop or fail and leave the
   page blank or without a usable action (docs/BASIC_VIEW.md). Zero is the
   default, so a profile without the field keeps the automatic switch. */
typedef enum {
    BROWSER_BASIC_FALLBACK_AUTOMATIC = 0,
    BROWSER_BASIC_FALLBACK_ASK,
    BROWSER_BASIC_FALLBACK_OFF,
    BROWSER_BASIC_FALLBACK_MODE_COUNT
} BrowserBasicFallbackMode;

/* What Tilefinch does when a page needs a lot of script to start (the
   heavy-page classes in include/tilefinch/script_admission.h): ask before
   an app shell's big scripts run, run them, or show Basic view instead.
   Zero is the default. */
typedef enum {
    BROWSER_HEAVY_PAGES_ASK = 0,
    BROWSER_HEAVY_PAGES_RUN,
    BROWSER_HEAVY_PAGES_BASIC,
    BROWSER_HEAVY_PAGES_MODE_COUNT
} BrowserHeavyPagesMode;

/* Sites whose heavy app the user chose to always run. */
#define BROWSER_PROFILE_HEAVY_SITE_LIMIT 16u
/* Sites remembered for a script-memory stop; the oldest goes first. */
#define BROWSER_PROFILE_SCRIPT_MEMORY_SITE_LIMIT 8u

typedef enum {
    BROWSER_UPDATE_CHANNEL_STABLE = 0,
    BROWSER_UPDATE_CHANNEL_BETA,
    BROWSER_UPDATE_CHANNEL_DEVELOPER
} BrowserUpdateChannel;

/* Optional packs never replace the embedded fallback. OFF means the
   zero-install built-in CJK/emoji path and, importantly, performs no font
   component I/O during startup. */
typedef enum {
    BROWSER_GLYPH_LANGUAGE_EMBEDDED = 0,
    BROWSER_GLYPH_LANGUAGE_JAPANESE,
    BROWSER_GLYPH_LANGUAGE_CHINESE_SIMPLIFIED,
    BROWSER_GLYPH_LANGUAGE_CHINESE_TRADITIONAL,
    BROWSER_GLYPH_LANGUAGE_KOREAN,
    BROWSER_GLYPH_LANGUAGE_CYRILLIC,
    BROWSER_GLYPH_LANGUAGE_LATIN_EXTENDED,
    BROWSER_GLYPH_LANGUAGE_ARABIC,
    BROWSER_GLYPH_LANGUAGE_HEBREW,
    BROWSER_GLYPH_LANGUAGE_DEVANAGARI,
    BROWSER_GLYPH_LANGUAGE_BENGALI_ASSAMESE,
    BROWSER_GLYPH_LANGUAGE_COUNT
} BrowserGlyphLanguage;

/* Pointers remain owned by the profile and are valid until it is mutated. */
typedef struct {
    const char *url;
    const char *title;
    bool bookmark;
} TilefinchSettingsSuggestion;

/* Native interface locale; independent of page glyphs and Accept-Language. */
unsigned tilefinch_settings_ui_language(const TilefinchSettings *profile);
void tilefinch_settings_set_ui_language(TilefinchSettings *profile, unsigned language);
bool tilefinch_settings_load(TilefinchSettings *profile, const char *path);
bool tilefinch_settings_load_without_content_blocker_sites(
    TilefinchSettings *profile, const char *path);
bool tilefinch_settings_save(const TilefinchSettings *profile, const char *path);
/* A load that could not read a profile generation (open, read or memory
   failure) refuses every save, because that file may be newer than what
   this run holds. */
bool tilefinch_settings_save_blocked(const TilefinchSettings *profile);

/* Zero-initialize one checkpoint per settings object and destination. Reset
   it if replacing or reloading the file. A checkpoint rechecks unread
   generations, skips identical durable content, and updates the receipt only
   after a successful commit. Do not mix it with independent saves. */
typedef struct {
    uint64_t hash;
    size_t length;
} TilefinchSettingsFingerprint;
typedef struct {
    TilefinchSettingsFingerprint saved;
    bool known;
} TilefinchSettingsCheckpoint;
bool tilefinch_settings_checkpoint(TilefinchSettings *settings, const char *path,
                                   TilefinchSettingsCheckpoint *checkpoint);

unsigned tilefinch_settings_ui_scale(const TilefinchSettings *profile);
unsigned tilefinch_settings_page_font_percent(const TilefinchSettings *profile);
/* Settings -> Appearance -> Web pages text sizes, smallest first. */
#define BROWSER_PAGE_FONT_STEP_COUNT 6u
const unsigned *tilefinch_settings_page_font_sizes(void);
bool tilefinch_settings_page_font_percent_valid(unsigned percent);
/* Settings -> Appearance -> Page zoom: a viewport_page_zoom_steps value,
   100 for a profile without a PAGEZOOM record. */
unsigned tilefinch_settings_page_zoom_percent(const TilefinchSettings *profile);
bool tilefinch_settings_history_enabled(const TilefinchSettings *profile);
bool tilefinch_settings_restore_last_page(const TilefinchSettings *profile);
bool tilefinch_settings_tab_hibernation_enabled(const TilefinchSettings *profile);
bool tilefinch_settings_custom_homepage_enabled(
    const TilefinchSettings *profile);
bool tilefinch_settings_experimental_voice_input(
    const TilefinchSettings *profile);
bool tilefinch_settings_adaptive_voice_memory(const TilefinchSettings *profile);
bool tilefinch_settings_analog_cursor_enabled(const TilefinchSettings *profile);
bool tilefinch_settings_page_arrow_keys(const TilefinchSettings *profile);
bool tilefinch_settings_link_hint(const TilefinchSettings *profile);
void tilefinch_settings_set_link_hint(TilefinchSettings *profile, bool enabled);
void tilefinch_settings_set_page_arrow_keys(TilefinchSettings *profile, bool enabled);
unsigned tilefinch_settings_persistent_cache_mb(
    const TilefinchSettings *profile);
unsigned tilefinch_settings_live_cache_kib(
    const TilefinchSettings *profile);
bool tilefinch_settings_persist_local_storage(
    const TilefinchSettings *profile);
/* Cross-boot TLS ticket persistence. Same-process TLS reuse remains a
   transport concern and is not controlled by this preference. */
bool tilefinch_settings_tls_session_persistence(
    const TilefinchSettings *profile);
/* Opt-in user-supplied root CA bundle (data/custom-roots.pem). Off by default;
   falling back to the signed bundled roots if missing or invalid. */
bool tilefinch_settings_custom_ca_bundle(const TilefinchSettings *profile);
/* Ordinary failure details stay in the live UI unless this explicit storage
   preference is enabled. Fatal startup failures retain a one-shot fallback. */
bool tilefinch_settings_save_diagnostic_reports(
    const TilefinchSettings *profile);
bool tilefinch_settings_wifi_diagnostics(const TilefinchSettings *profile);

/* Settings > Device & storage > Site data & storage > Keep compiled
   scripts: the persistent compiled-script tier. Off by default. */
bool tilefinch_settings_keep_compiled_scripts(const TilefinchSettings *profile);
/* Global page policy. Both default to enabled for legacy profiles. */
bool tilefinch_settings_javascript_enabled(const TilefinchSettings *profile);
/* The site preference is independent of the global switch. The effective
   policy requires both to be enabled. Internal/non-network URLs are not
   persisted as site exceptions. */
bool tilefinch_settings_site_javascript_enabled(
    const TilefinchSettings *profile, const char *url);
bool tilefinch_settings_javascript_allowed_for_url(
    const TilefinchSettings *profile, const char *url);
bool tilefinch_settings_site_data_allowed(const TilefinchSettings *profile);
/* Offer the Memory Stick when a site's storage outgrows RAM (default on). */
bool tilefinch_settings_site_storage_offers(const TilefinchSettings *profile);
/* Standing per-origin storage choices; ASK is the default and not stored. */
BrowserSiteStoragePolicy tilefinch_settings_site_storage_policy(
    const TilefinchSettings *profile, const char *url);
size_t tilefinch_settings_site_storage_count(const TilefinchSettings *profile);
bool tilefinch_settings_site_storage_entry(
    const TilefinchSettings *profile, size_t index, const char **origin,
    BrowserSiteStoragePolicy *policy);
bool tilefinch_settings_third_party_cookie_site_allowed(
    const TilefinchSettings *profile, const char *url);
/* Cookie notices are hidden by default. A bounded per-site exception lets a
   user restore the page's own consent UI without changing ad blocking. */
bool tilefinch_settings_cookie_banner_hidden(
    const TilefinchSettings *profile, const char *url);
BrowserQuickSearch tilefinch_settings_quick_search(const TilefinchSettings *profile, bool right);
void tilefinch_settings_set_quick_search(TilefinchSettings *profile, bool right, BrowserQuickSearch target);
/* Saving a nonempty URL selects Custom. Clearing it restores the last
   built-in provider. A rejected edit leaves both selections intact. */
const char *tilefinch_settings_search_url(const TilefinchSettings *profile);
bool tilefinch_settings_set_search_url(TilefinchSettings *profile, const char *url);
BrowserSearchEngine tilefinch_settings_search_engine(
    const TilefinchSettings *profile);
BrowserColorMode tilefinch_settings_color_mode(
    const TilefinchSettings *profile);
BrowserChromeTheme tilefinch_settings_chrome_theme(
    const TilefinchSettings *profile);
const char *tilefinch_settings_chrome_theme_file(
    const TilefinchSettings *profile);

BrowserVideoLanguage tilefinch_settings_video_language(
    const TilefinchSettings *profile);
BrowserSubtitleLanguage tilefinch_settings_subtitle_language(
    const TilefinchSettings *profile);
BrowserAlternateLanguage tilefinch_settings_alternate_language(
    const TilefinchSettings *profile);
BrowserSubtitleSize tilefinch_settings_subtitle_size(
    const TilefinchSettings *profile);
BrowserSubtitleBackground tilefinch_settings_subtitle_background(
    const TilefinchSettings *profile);
/* NULL means the authored/original track. SYSTEM uses system_language after
   validation and falls back to English; every other result is static. */
const char *tilefinch_settings_video_language_tag(
    BrowserVideoLanguage language, const char *system_language);
const char *tilefinch_settings_subtitle_language_tag(
    BrowserSubtitleLanguage language, const char *system_language,
    const char *audio_language);
const char *tilefinch_settings_alternate_language_tag(
    BrowserAlternateLanguage language);

BrowserVideoScaling tilefinch_settings_video_scaling(
    const TilefinchSettings *profile);
bool tilefinch_settings_rotate_hint_always(const TilefinchSettings *profile);
BrowserScreenTimeoutMode tilefinch_settings_screen_timeout(
    const TilefinchSettings *profile);
/* Hold the presentation clock briefly at playback start until the existing
   bounded HTTP windows contain a useful prefix. Enabled by default. */
bool tilefinch_settings_video_startup_buffering(
    const TilefinchSettings *profile);
bool tilefinch_settings_resume_offline_downloads(
    const TilefinchSettings *profile);
BrowserTextEntryMode tilefinch_settings_text_entry_mode(
    const TilefinchSettings *profile);
TilefinchGamepadFaceMapping tilefinch_settings_gamepad_face_mapping(
    const TilefinchSettings *profile);
ContentBlockerMode tilefinch_settings_content_blocker_mode(
    const TilefinchSettings *profile);
bool tilefinch_settings_content_blocker_cosmetic_hiding(
    const TilefinchSettings *profile);
/* Basic blocking also refuses paywall SDK hosts; off by default. */
bool tilefinch_settings_content_blocker_paywall_scripts(
    const TilefinchSettings *profile);
uint64_t tilefinch_settings_content_blocker_total_blocked(
    const TilefinchSettings *profile);
BrowserReaderFont tilefinch_settings_reader_font(const TilefinchSettings *profile);
WebFontMode tilefinch_settings_web_font_mode(const TilefinchSettings *profile);
bool tilefinch_settings_set_web_font_mode(TilefinchSettings *profile, WebFontMode mode);
bool tilefinch_settings_remember_reader_site_scale(
    const TilefinchSettings *profile);
/* Opt-in content-shape Reader detection. Disabled by default so ordinary
   navigations neither scan nor transform the page unless the user asks. */
bool tilefinch_settings_reader_auto_mode(const TilefinchSettings *profile);
BrowserHeavyPagesMode tilefinch_settings_heavy_pages_mode(
    const TilefinchSettings *profile);
/* Whether the user chose to always run this URL's site's heavy app. */
bool tilefinch_settings_heavy_site_allowed(const TilefinchSettings *profile,
                                        const char *url);
/* Whether this URL's site's page last stopped its scripts because they
   ran out of memory: the next visit offers to load it without scripts.
   Only the site is kept, as for the other per-site settings. */
bool tilefinch_settings_site_script_memory_stopped(
    const TilefinchSettings *profile, const char *url);
/* Whether this URL's site loads in full rather than in Basic view by
   default: its script-free page had controls Basic view would leave out
   (docs/BASIC_VIEW.md). Kept, like the script-memory notes, only while URL
   history is on. */
bool tilefinch_settings_site_loads_in_full(const TilefinchSettings *profile,
                                        const char *url);
BrowserBasicFallbackMode tilefinch_settings_basic_fallback_mode(
    const TilefinchSettings *profile);
bool tilefinch_settings_update_check_enabled(const TilefinchSettings *profile);
BrowserUpdateChannel tilefinch_settings_update_channel(
    const TilefinchSettings *profile);
BrowserGlyphLanguage tilefinch_settings_glyph_language(
    const TilefinchSettings *profile);
bool tilefinch_settings_color_emoji(const TilefinchSettings *profile);
/* Language packs (TilefinchGlyphPack bits) the user answered "Don't ask
   again" for on the in-page install offer. The menu still installs them. */
uint16_t tilefinch_settings_glyph_offer_declined_mask(
    const TilefinchSettings *profile);
/* Settings > Appearance > Language & emoji > Offer language packs: Ask
   (default) or Off. */
bool tilefinch_settings_glyph_offers_enabled(const TilefinchSettings *profile);
uint64_t tilefinch_settings_update_check_last_unix(
    const TilefinchSettings *profile);
uint64_t tilefinch_settings_update_check_available_sequence(
    const TilefinchSettings *profile);
/*
 * The background update-check admission decision. True only when the check
 * is enabled, the wall clock is usable (now_unix_seconds != 0), and the
 * last completed check is unknown, at least
 * BROWSER_PROFILE_UPDATE_CHECK_INTERVAL_SECONDS old, or recorded in the
 * future (a wrong RTC must reset the cadence, never block it forever).
 */
bool tilefinch_settings_update_check_due(
    const TilefinchSettings *profile, uint64_t now_unix_seconds);
void tilefinch_settings_set_ui_scale(TilefinchSettings *profile, unsigned scale);
void tilefinch_settings_set_page_font_percent(
    TilefinchSettings *profile, unsigned percent);
void tilefinch_settings_set_page_zoom_percent(
    TilefinchSettings *profile, unsigned percent);
void tilefinch_settings_set_history_enabled(
    TilefinchSettings *profile, bool enabled);
void tilefinch_settings_set_restore_last_page(
    TilefinchSettings *profile, bool enabled);
void tilefinch_settings_set_tab_hibernation_enabled(
    TilefinchSettings *profile, bool enabled);
void tilefinch_settings_set_custom_homepage_enabled(
    TilefinchSettings *profile, bool enabled);
void tilefinch_settings_set_experimental_voice_input(
    TilefinchSettings *profile, bool enabled);
void tilefinch_settings_set_adaptive_voice_memory(
    TilefinchSettings *profile, bool enabled);
void tilefinch_settings_set_analog_cursor_enabled(
    TilefinchSettings *profile, bool enabled);
void tilefinch_settings_set_persistent_cache_mb(
    TilefinchSettings *profile, unsigned megabytes);
void tilefinch_settings_set_live_cache_kib(
    TilefinchSettings *profile, unsigned kibibytes);
void tilefinch_settings_set_persist_local_storage(
    TilefinchSettings *profile, bool enabled);
void tilefinch_settings_set_tls_session_persistence(
    TilefinchSettings *profile, bool enabled);
void tilefinch_settings_set_custom_ca_bundle(
    TilefinchSettings *profile, bool enabled);
void tilefinch_settings_set_save_diagnostic_reports(
    TilefinchSettings *profile, bool enabled);
void tilefinch_settings_set_wifi_diagnostics(TilefinchSettings *profile, bool enabled);

void tilefinch_settings_set_keep_compiled_scripts(TilefinchSettings *profile,
                                               bool enabled);
void tilefinch_settings_set_javascript_enabled(
    TilefinchSettings *profile, bool enabled);
bool tilefinch_settings_set_site_javascript_enabled(
    TilefinchSettings *profile, const char *url, bool enabled);
/* Restores every per-site compatibility/security choice to its global
   default. A remembered Reader font scale is presentation data, not a
   permission, and is preserved while the site's automatic-Reader bit clears. */
bool tilefinch_settings_reset_site_permissions(
    TilefinchSettings *profile, const char *url);
/* The microphone answer remembered for this URL's origin ("Always allow"
   GRANTED, "Block" DENIED), PROMPT when none. At most
   BROWSER_PROFILE_SECURITY_SITE_LIMIT origins; Reset permissions forgets
   the page's. */
MediaCapturePermission tilefinch_settings_microphone_site(
    const TilefinchSettings *profile, const char *url);
/* Whether an answer for this URL's origin can be remembered. */
bool tilefinch_settings_microphone_site_room(const TilefinchSettings *profile,
                                          const char *url);
/* PROMPT forgets. False when the table is full or the URL has no origin. */
bool tilefinch_settings_set_microphone_site(
    TilefinchSettings *profile, const char *url,
    MediaCapturePermission permission);
void tilefinch_settings_set_site_storage_offers(TilefinchSettings *profile,
                                            bool enabled);
/* False when the table is full (or the origin is too long to keep). */
bool tilefinch_settings_set_site_storage_policy(
    TilefinchSettings *profile, const char *url,
    BrowserSiteStoragePolicy policy);
void tilefinch_settings_set_site_data_allowed(
    TilefinchSettings *profile, bool allowed);
bool tilefinch_settings_set_third_party_cookie_site_allowed(
    TilefinchSettings *profile, const char *url, bool allowed);
bool tilefinch_settings_set_cookie_banner_hidden(
    TilefinchSettings *profile, const char *url, bool hidden);
void tilefinch_settings_set_search_engine(
    TilefinchSettings *profile, BrowserSearchEngine engine);
void tilefinch_settings_set_color_mode(
    TilefinchSettings *profile, BrowserColorMode mode);
void tilefinch_settings_set_chrome_theme(
    TilefinchSettings *profile, BrowserChromeTheme theme);
bool tilefinch_settings_set_chrome_theme_file(
    TilefinchSettings *profile, const char *filename);
void tilefinch_settings_set_video_scaling(
    TilefinchSettings *profile, BrowserVideoScaling scaling);
void tilefinch_settings_set_rotate_hint_always(TilefinchSettings *profile, bool always);
bool tilefinch_settings_set_screen_timeout(
    TilefinchSettings *profile, BrowserScreenTimeoutMode mode);

void tilefinch_settings_set_video_language(
    TilefinchSettings *profile, BrowserVideoLanguage language);
void tilefinch_settings_set_subtitle_language(
    TilefinchSettings *profile, BrowserSubtitleLanguage language);
void tilefinch_settings_set_alternate_language(
    TilefinchSettings *profile, BrowserAlternateLanguage language);
void tilefinch_settings_set_subtitle_size(
    TilefinchSettings *profile, BrowserSubtitleSize size);
void tilefinch_settings_set_subtitle_background(
    TilefinchSettings *profile, BrowserSubtitleBackground background);

void tilefinch_settings_set_video_startup_buffering(
    TilefinchSettings *profile, bool enabled);
void tilefinch_settings_set_resume_offline_downloads(
    TilefinchSettings *profile, bool enabled);
void tilefinch_settings_set_text_entry_mode(
    TilefinchSettings *profile, BrowserTextEntryMode mode);
void tilefinch_settings_set_gamepad_face_mapping(
    TilefinchSettings *profile, TilefinchGamepadFaceMapping mapping);
void tilefinch_settings_set_content_blocker_mode(
    TilefinchSettings *profile, ContentBlockerMode mode);
void tilefinch_settings_set_content_blocker_cosmetic_hiding(
    TilefinchSettings *profile, bool enabled);
void tilefinch_settings_set_content_blocker_paywall_scripts(
    TilefinchSettings *profile, bool blocked);
void tilefinch_settings_record_content_blocked(
    TilefinchSettings *profile, uint64_t count);
void tilefinch_settings_set_reader_font(
    TilefinchSettings *profile, BrowserReaderFont font);
void tilefinch_settings_set_remember_reader_site_scale(
    TilefinchSettings *profile, bool enabled);
bool tilefinch_settings_set_basic_fallback_mode(
    TilefinchSettings *profile, BrowserBasicFallbackMode mode);
bool tilefinch_settings_set_heavy_pages_mode(
    TilefinchSettings *profile, BrowserHeavyPagesMode mode);
/* Remembers (or forgets) "always run" for this URL's site. False when the
   list is full or the URL has no site. */
bool tilefinch_settings_set_heavy_site_allowed(
    TilefinchSettings *profile, const char *url, bool allowed);
/* Remembers (or forgets) a script-memory stop for this URL's site; a
   full list drops its oldest site. True when the list changed. A note
   names a visited site, so none is remembered while URL history is off;
   turning history off forgets them all, and forgetting a history address
   forgets its site's note. */
bool tilefinch_settings_set_site_script_memory_stopped(
    TilefinchSettings *profile, const char *url, bool stopped);
/* Remembers (or forgets) that this URL's site loads in full, with the
   same limit and history rules as the script-memory notes; Reset site
   settings and forgetting a history address forget it too. True when the
   list changed. */
bool tilefinch_settings_set_site_loads_in_full(
    TilefinchSettings *profile, const char *url, bool full);
void tilefinch_settings_set_reader_auto_mode(
    TilefinchSettings *profile, bool enabled);
void tilefinch_settings_set_update_check_enabled(
    TilefinchSettings *profile, bool enabled);
void tilefinch_settings_set_update_channel(
    TilefinchSettings *profile, BrowserUpdateChannel channel);
void tilefinch_settings_set_glyph_language(
    TilefinchSettings *profile, BrowserGlyphLanguage language);
void tilefinch_settings_set_color_emoji(
    TilefinchSettings *profile, bool enabled);
void tilefinch_settings_set_glyph_offers_enabled(
    TilefinchSettings *profile, bool enabled);
void tilefinch_settings_set_glyph_offer_declined_mask(
    TilefinchSettings *profile, uint16_t mask);
void tilefinch_settings_set_update_check_last_unix(
    TilefinchSettings *profile, uint64_t unix_seconds);
void tilefinch_settings_set_update_check_available_sequence(
    TilefinchSettings *profile, uint64_t sequence);
bool tilefinch_settings_reader_site_font_percent(
    const TilefinchSettings *profile, const char *url, unsigned *percent);
bool tilefinch_settings_record_reader_site_font_percent(
    TilefinchSettings *profile, const char *url, unsigned percent);
bool tilefinch_settings_reader_site_always(
    const TilefinchSettings *profile, const char *url);
bool tilefinch_settings_set_reader_site_always(
    TilefinchSettings *profile, const char *url, bool enabled);
size_t tilefinch_settings_reader_site_count(const TilefinchSettings *profile);

bool tilefinch_settings_content_blocker_site_allowed(
    const TilefinchSettings *profile, const char *url);
bool tilefinch_settings_set_content_blocker_site_allowed(
    TilefinchSettings *profile, const char *url, bool allowed);
size_t tilefinch_settings_content_blocker_allowed_site_count(
    const TilefinchSettings *profile);
const char *tilefinch_settings_content_blocker_allowed_site(
    const TilefinchSettings *profile, size_t index);
bool tilefinch_settings_import_content_blocker_allowed_sites(
    TilefinchSettings *profile, const char *path,
    TilefinchSettingsAllowlistImport *result);

bool tilefinch_settings_add_bookmark(
    TilefinchSettings *profile, const char *url, const char *title);
bool tilefinch_settings_has_bookmark(
    const TilefinchSettings *profile, const char *url);
bool tilefinch_settings_remove_bookmark(
    TilefinchSettings *profile, const char *url);
size_t tilefinch_settings_bookmark_count(const TilefinchSettings *profile);
const TilefinchSettingsPage *tilefinch_settings_bookmark(
    const TilefinchSettings *profile, size_t index);
/* Empty group means ungrouped. Editing never changes the bookmark order
   or the saved URL. NULL leaves the respective field unchanged. */
const char *tilefinch_settings_bookmark_group(const TilefinchSettings *profile, size_t index);
/* Slots 1..6 are user-assigned, zero removes a pin. The native Home uses
   recent bookmarks only when there are no pins. */
unsigned tilefinch_settings_home_slot(const TilefinchSettings *profile, size_t bookmark);
bool tilefinch_settings_set_home_slot(TilefinchSettings *profile, size_t bookmark, unsigned slot);
size_t tilefinch_settings_home_order(const TilefinchSettings *profile,
                                  uint8_t order[BROWSER_PROFILE_BOOKMARK_LIMIT]);
bool tilefinch_settings_edit_bookmark(TilefinchSettings *profile, size_t index,
                                   const char *title, const char *group);
bool tilefinch_settings_bookmark_matches(const TilefinchSettings *profile, size_t index,
                                      const char *query);

bool tilefinch_settings_record_history(
    TilefinchSettings *profile, const char *url, const char *title);
size_t tilefinch_settings_history_count(const TilefinchSettings *profile);
const TilefinchSettingsPage *tilefinch_settings_history(
    const TilefinchSettings *profile, size_t index);
/* Removes one address from history. The file is rewritten whole on save. */
bool tilefinch_settings_forget_history(
    TilefinchSettings *profile, const char *url);
size_t tilefinch_settings_suggest(
    const TilefinchSettings *profile, const char *query,
    TilefinchSettingsSuggestion *suggestions, size_t capacity);

/* Off by default, including profiles written before this preference existed.
   Disabling also clears retained positions. */
bool tilefinch_settings_save_playback_positions(const TilefinchSettings *profile);
void tilefinch_settings_set_save_playback_positions(TilefinchSettings *profile, bool enabled);
bool tilefinch_settings_clear_playback_positions(TilefinchSettings *profile);
bool tilefinch_settings_record_resume(
    TilefinchSettings *profile, const char *video_id,
    uint64_t position_us, uint64_t duration_us);
bool tilefinch_settings_resume(
    const TilefinchSettings *profile, const char *video_id,
    TilefinchSettingsResume *resume);

typedef enum {
    TILEFINCH_SETTINGS_HOME,
    TILEFINCH_SETTINGS_HISTORY,
    TILEFINCH_SETTINGS_BOOKMARKS
} TilefinchSettingsCollection;

typedef struct {
    const char *url;
    const char *html;
    size_t length;
} TilefinchSettingsDocument;

/* Builds bounded collection HTML in the owner's budget. Release once with
   the same settings before destroying the view, including on load failure. */
bool tilefinch_settings_document(TilefinchSettings *settings,
                                 TilefinchSettingsCollection collection,
                                 TilefinchSettingsDocument *document);
void tilefinch_settings_release_document(TilefinchSettings *settings,
                                         TilefinchSettingsDocument *document);

#ifdef __cplusplus
}
#endif
#endif

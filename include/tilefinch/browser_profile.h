#ifndef TILEFINCH_BROWSER_PROFILE_H
#define TILEFINCH_BROWSER_PROFILE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "tilefinch/budget.h"
#include "tilefinch/content_blocker.h"
#include "tilefinch/gamepad.h"
#include "tilefinch/font.h"
#include "tilefinch/omnibox.h"
#include "tilefinch/media_capture.h"
#include "tilefinch/site_storage.h"

#define BROWSER_PROFILE_BOOKMARK_LIMIT 32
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
} BrowserRecoveryCheckpoint;

typedef struct {
    char url[BROWSER_PROFILE_URL_LIMIT];
    char title[BROWSER_PROFILE_TITLE_LIMIT];
    uint16_t visits;
} BrowserProfilePage;

typedef struct {
    char video_id[24];
    uint64_t position_us;
    uint64_t duration_us;
} BrowserProfileResume;

typedef struct BrowserProfile BrowserProfile;

typedef struct {
    size_t added;
    size_t duplicate;
    size_t ignored;
    bool resident_full;
    bool truncated;
} BrowserProfileAllowlistImport;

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

typedef enum {
    BROWSER_YOUTUBE_QUALITY_240P = 240,
    BROWSER_YOUTUBE_QUALITY_360P = 360
} BrowserYoutubeQuality;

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

_Static_assert(BROWSER_GLYPH_LANGUAGE_COUNT <= 16,
               "glyph language selection must fit in four bits");

/* Pointers remain owned by the profile and are valid until it is mutated. */
typedef struct {
    const char *url;
    const char *title;
    bool bookmark;
} BrowserProfileSuggestion;

BrowserProfile *browser_profile_create(Budget *budget);
/* Native interface locale; independent of page glyphs and Accept-Language. */
unsigned browser_profile_ui_language(const BrowserProfile *profile);
void browser_profile_set_ui_language(BrowserProfile *profile, unsigned language);
void browser_profile_destroy(BrowserProfile *profile);
bool browser_profile_load(BrowserProfile *profile, const char *path);
bool browser_profile_load_without_content_blocker_sites(
    BrowserProfile *profile, const char *path);
bool browser_profile_save(const BrowserProfile *profile, const char *path);
/* A load that could not read a profile generation (open, read or memory
   failure) refuses every save, because that file may be newer than what
   this run holds. */
bool browser_profile_save_blocked(const BrowserProfile *profile);
/* Reads the unread generations again. One now absent or damaged no longer
   blocks; one that reads intact was never adopted, so saves stay refused
   for the run and the next boot loads it. True when saving is allowed. */
bool browser_profile_recheck_unread(
    BrowserProfile *profile, const char *path);

/* A 64-bit FNV-1a hash and the length of the profile body a save writes
   (everything before the END footer). Equal fingerprints mean a save would
   write the same bytes. */
typedef struct {
    uint64_t hash;
    size_t length;
} BrowserProfileFingerprint;

/* Formats the profile in memory only: no file is touched. */
bool browser_profile_fingerprint(const BrowserProfile *profile,
                                 BrowserProfileFingerprint *fingerprint);
/* browser_profile_save, also reporting the fingerprint of what it wrote
   (zeroed when the save fails). */
bool browser_profile_save_fingerprinted(
    const BrowserProfile *profile, const char *path,
    BrowserProfileFingerprint *written);

unsigned browser_profile_ui_scale(const BrowserProfile *profile);
unsigned browser_profile_page_font_percent(const BrowserProfile *profile);
/* Settings -> Appearance -> Web pages text sizes, smallest first. */
#define BROWSER_PAGE_FONT_STEP_COUNT 6u
extern const unsigned browser_page_font_steps[BROWSER_PAGE_FONT_STEP_COUNT];
bool browser_profile_page_font_percent_valid(unsigned percent);
/* Settings -> Appearance -> Page zoom: a viewport_page_zoom_steps value,
   100 for a profile without a PAGEZOOM record. */
unsigned browser_profile_page_zoom_percent(const BrowserProfile *profile);
bool browser_profile_history_enabled(const BrowserProfile *profile);
bool browser_profile_restore_last_page(const BrowserProfile *profile);
bool browser_profile_tab_hibernation_enabled(const BrowserProfile *profile);
bool browser_profile_custom_homepage_enabled(
    const BrowserProfile *profile);
bool browser_profile_experimental_voice_input(
    const BrowserProfile *profile);
bool browser_profile_adaptive_voice_memory(const BrowserProfile *profile);
bool browser_profile_analog_cursor_enabled(const BrowserProfile *profile);
bool browser_profile_page_arrow_keys(const BrowserProfile *profile);
void browser_profile_set_page_arrow_keys(BrowserProfile *profile, bool enabled);
unsigned browser_profile_persistent_cache_mb(
    const BrowserProfile *profile);
unsigned browser_profile_live_cache_kib(
    const BrowserProfile *profile);
bool browser_profile_persist_local_storage(
    const BrowserProfile *profile);
/* Cross-boot TLS ticket persistence. Same-process TLS reuse remains a
   transport concern and is not controlled by this preference. */
bool browser_profile_tls_session_persistence(
    const BrowserProfile *profile);
/* Ordinary failure details stay in the live UI unless this explicit storage
   preference is enabled. Fatal startup failures retain a one-shot fallback. */
bool browser_profile_save_diagnostic_reports(
    const BrowserProfile *profile);
bool browser_profile_wifi_diagnostics(const BrowserProfile *profile);
bool browser_profile_youtube_topics(const BrowserProfile *profile);
/* 0 Ask (default), 1 Always save, 2 Never save. Native consent policy. */
unsigned browser_profile_youtube_login_policy(const BrowserProfile *profile);
void browser_profile_set_youtube_login_policy(BrowserProfile *profile, unsigned policy);
/* Settings > Device & storage > Site data & storage > Keep compiled
   scripts: the persistent compiled-script tier. Off by default. */
bool browser_profile_keep_compiled_scripts(const BrowserProfile *profile);
/* Global page policy. Both default to enabled for legacy profiles. */
bool browser_profile_javascript_enabled(const BrowserProfile *profile);
/* The site preference is independent of the global switch. The effective
   policy requires both to be enabled. Internal/non-network URLs are not
   persisted as site exceptions. */
bool browser_profile_site_javascript_enabled(
    const BrowserProfile *profile, const char *url);
bool browser_profile_javascript_allowed_for_url(
    const BrowserProfile *profile, const char *url);
bool browser_profile_site_data_allowed(const BrowserProfile *profile);
/* Offer the Memory Stick when a site's storage outgrows RAM (default on). */
bool browser_profile_site_storage_offers(const BrowserProfile *profile);
/* Standing per-origin storage choices; ASK is the default and not stored. */
BrowserSiteStoragePolicy browser_profile_site_storage_policy(
    const BrowserProfile *profile, const char *url);
size_t browser_profile_site_storage_count(const BrowserProfile *profile);
bool browser_profile_site_storage_entry(
    const BrowserProfile *profile, size_t index, const char **origin,
    BrowserSiteStoragePolicy *policy);
bool browser_profile_third_party_cookie_site_allowed(
    const BrowserProfile *profile, const char *url);
/* Cookie notices are hidden by default. A bounded per-site exception lets a
   user restore the page's own consent UI without changing ad blocking. */
bool browser_profile_cookie_banner_hidden(
    const BrowserProfile *profile, const char *url);
BrowserSearchEngine browser_profile_search_engine(
    const BrowserProfile *profile);
BrowserColorMode browser_profile_color_mode(
    const BrowserProfile *profile);
BrowserChromeTheme browser_profile_chrome_theme(
    const BrowserProfile *profile);
const char *browser_profile_chrome_theme_file(
    const BrowserProfile *profile);
BrowserYoutubeQuality browser_profile_youtube_quality(
    const BrowserProfile *profile);
BrowserVideoLanguage browser_profile_video_language(
    const BrowserProfile *profile);
BrowserSubtitleLanguage browser_profile_subtitle_language(
    const BrowserProfile *profile);
BrowserAlternateLanguage browser_profile_alternate_language(
    const BrowserProfile *profile);
BrowserSubtitleSize browser_profile_subtitle_size(
    const BrowserProfile *profile);
BrowserSubtitleBackground browser_profile_subtitle_background(
    const BrowserProfile *profile);
/* NULL means the authored/original track. SYSTEM uses system_language after
   validation and falls back to English; every other result is static. */
const char *browser_video_language_tag(
    BrowserVideoLanguage language, const char *system_language);
const char *browser_subtitle_language_tag(
    BrowserSubtitleLanguage language, const char *system_language,
    const char *audio_language);
const char *browser_alternate_language_tag(
    BrowserAlternateLanguage language);
/* Compact by default; a profile that saved Detailed keeps it. */
bool browser_profile_youtube_compact_results(
    const BrowserProfile *profile);
/* Channel page banners; shown by default. Hidden, the banner is neither
   fetched nor decoded. */
bool browser_profile_youtube_channel_banners(const BrowserProfile *profile);
bool browser_profile_youtube_channel_switching(const BrowserProfile *profile);
/* YouTube-only transport preference. When enabled, the resolver's adaptive
   AAC representation is opened without admitting or fetching its video
   companion. Disabled by default. */
bool browser_profile_youtube_audio_only(
    const BrowserProfile *profile);
BrowserVideoScaling browser_profile_video_scaling(
    const BrowserProfile *profile);
bool browser_profile_rotate_hint_always(const BrowserProfile *profile);
BrowserScreenTimeoutMode browser_profile_screen_timeout(
    const BrowserProfile *profile);
/* Hold the presentation clock briefly at playback start until the existing
   bounded HTTP windows contain a useful prefix. Enabled by default. */
bool browser_profile_video_startup_buffering(
    const BrowserProfile *profile);
bool browser_profile_resume_offline_downloads(
    const BrowserProfile *profile);
BrowserTextEntryMode browser_profile_text_entry_mode(
    const BrowserProfile *profile);
TilefinchGamepadFaceMapping browser_profile_gamepad_face_mapping(
    const BrowserProfile *profile);
ContentBlockerMode browser_profile_content_blocker_mode(
    const BrowserProfile *profile);
bool browser_profile_content_blocker_cosmetic_hiding(
    const BrowserProfile *profile);
/* Basic blocking also refuses paywall SDK hosts; off by default. */
bool browser_profile_content_blocker_paywall_scripts(
    const BrowserProfile *profile);
uint64_t browser_profile_content_blocker_total_blocked(
    const BrowserProfile *profile);
BrowserReaderFont browser_profile_reader_font(const BrowserProfile *profile);
WebFontMode browser_profile_web_font_mode(const BrowserProfile *profile);
bool browser_profile_set_web_font_mode(BrowserProfile *profile, WebFontMode mode);
bool browser_profile_remember_reader_site_scale(
    const BrowserProfile *profile);
/* Opt-in content-shape Reader detection. Disabled by default so ordinary
   navigations neither scan nor transform the page unless the user asks. */
bool browser_profile_reader_auto_mode(const BrowserProfile *profile);
BrowserHeavyPagesMode browser_profile_heavy_pages_mode(
    const BrowserProfile *profile);
/* Whether the user chose to always run this URL's site's heavy app. */
bool browser_profile_heavy_site_allowed(const BrowserProfile *profile,
                                        const char *url);
/* Whether this URL's site's page last stopped its scripts because they
   ran out of memory: the next visit offers to load it without scripts.
   Only the site is kept, as for the other per-site settings. */
bool browser_profile_site_script_memory_stopped(
    const BrowserProfile *profile, const char *url);
/* Whether this URL's site loads in full rather than in Basic view by
   default: its script-free page had controls Basic view would leave out
   (docs/BASIC_VIEW.md). Kept, like the script-memory notes, only while URL
   history is on. */
bool browser_profile_site_loads_in_full(const BrowserProfile *profile,
                                        const char *url);
BrowserBasicFallbackMode browser_profile_basic_fallback_mode(
    const BrowserProfile *profile);
bool browser_profile_update_check_enabled(const BrowserProfile *profile);
BrowserUpdateChannel browser_profile_update_channel(
    const BrowserProfile *profile);
BrowserGlyphLanguage browser_profile_glyph_language(
    const BrowserProfile *profile);
bool browser_profile_color_emoji(const BrowserProfile *profile);
/* Language packs (TilefinchGlyphPack bits) the user answered "Don't ask
   again" for on the in-page install offer. The menu still installs them. */
uint16_t browser_profile_glyph_offer_declined_mask(
    const BrowserProfile *profile);
/* Settings > Appearance > Language & emoji > Offer language packs: Ask
   (default) or Off. */
bool browser_profile_glyph_offers_enabled(const BrowserProfile *profile);
uint64_t browser_profile_update_check_last_unix(
    const BrowserProfile *profile);
uint64_t browser_profile_update_check_available_sequence(
    const BrowserProfile *profile);
/*
 * The background update-check admission decision. True only when the check
 * is enabled, the wall clock is usable (now_unix_seconds != 0), and the
 * last completed check is unknown, at least
 * BROWSER_PROFILE_UPDATE_CHECK_INTERVAL_SECONDS old, or recorded in the
 * future (a wrong RTC must reset the cadence, never block it forever).
 */
bool browser_profile_update_check_due(
    const BrowserProfile *profile, uint64_t now_unix_seconds);
void browser_profile_set_ui_scale(BrowserProfile *profile, unsigned scale);
void browser_profile_set_page_font_percent(
    BrowserProfile *profile, unsigned percent);
void browser_profile_set_page_zoom_percent(
    BrowserProfile *profile, unsigned percent);
void browser_profile_set_history_enabled(
    BrowserProfile *profile, bool enabled);
void browser_profile_set_restore_last_page(
    BrowserProfile *profile, bool enabled);
void browser_profile_set_tab_hibernation_enabled(
    BrowserProfile *profile, bool enabled);
void browser_profile_set_custom_homepage_enabled(
    BrowserProfile *profile, bool enabled);
void browser_profile_set_experimental_voice_input(
    BrowserProfile *profile, bool enabled);
void browser_profile_set_adaptive_voice_memory(
    BrowserProfile *profile, bool enabled);
void browser_profile_set_analog_cursor_enabled(
    BrowserProfile *profile, bool enabled);
void browser_profile_set_persistent_cache_mb(
    BrowserProfile *profile, unsigned megabytes);
void browser_profile_set_live_cache_kib(
    BrowserProfile *profile, unsigned kibibytes);
void browser_profile_set_persist_local_storage(
    BrowserProfile *profile, bool enabled);
void browser_profile_set_tls_session_persistence(
    BrowserProfile *profile, bool enabled);
void browser_profile_set_save_diagnostic_reports(
    BrowserProfile *profile, bool enabled);
void browser_profile_set_wifi_diagnostics(BrowserProfile *profile, bool enabled);
void browser_profile_set_youtube_topics(BrowserProfile *profile, bool enabled);
void browser_profile_set_keep_compiled_scripts(BrowserProfile *profile,
                                               bool enabled);
void browser_profile_set_javascript_enabled(
    BrowserProfile *profile, bool enabled);
bool browser_profile_set_site_javascript_enabled(
    BrowserProfile *profile, const char *url, bool enabled);
/* Restores every per-site compatibility/security choice to its global
   default. A remembered Reader font scale is presentation data, not a
   permission, and is preserved while the site's automatic-Reader bit clears. */
bool browser_profile_reset_site_permissions(
    BrowserProfile *profile, const char *url);
/* The microphone answer remembered for this URL's origin ("Always allow"
   GRANTED, "Block" DENIED), PROMPT when none. At most
   BROWSER_PROFILE_SECURITY_SITE_LIMIT origins; Reset permissions forgets
   the page's. */
MediaCapturePermission browser_profile_microphone_site(
    const BrowserProfile *profile, const char *url);
/* Whether an answer for this URL's origin can be remembered. */
bool browser_profile_microphone_site_room(const BrowserProfile *profile,
                                          const char *url);
/* PROMPT forgets. False when the table is full or the URL has no origin. */
bool browser_profile_set_microphone_site(
    BrowserProfile *profile, const char *url,
    MediaCapturePermission permission);
void browser_profile_set_site_storage_offers(BrowserProfile *profile,
                                            bool enabled);
/* False when the table is full (or the origin is too long to keep). */
bool browser_profile_set_site_storage_policy(
    BrowserProfile *profile, const char *url,
    BrowserSiteStoragePolicy policy);
void browser_profile_set_site_data_allowed(
    BrowserProfile *profile, bool allowed);
bool browser_profile_set_third_party_cookie_site_allowed(
    BrowserProfile *profile, const char *url, bool allowed);
bool browser_profile_set_cookie_banner_hidden(
    BrowserProfile *profile, const char *url, bool hidden);
void browser_profile_set_search_engine(
    BrowserProfile *profile, BrowserSearchEngine engine);
void browser_profile_set_color_mode(
    BrowserProfile *profile, BrowserColorMode mode);
void browser_profile_set_chrome_theme(
    BrowserProfile *profile, BrowserChromeTheme theme);
bool browser_profile_set_chrome_theme_file(
    BrowserProfile *profile, const char *filename);
void browser_profile_set_video_scaling(
    BrowserProfile *profile, BrowserVideoScaling scaling);
void browser_profile_set_rotate_hint_always(BrowserProfile *profile, bool always);
bool browser_profile_set_screen_timeout(
    BrowserProfile *profile, BrowserScreenTimeoutMode mode);
void browser_profile_set_youtube_quality(
    BrowserProfile *profile, BrowserYoutubeQuality quality);
void browser_profile_set_video_language(
    BrowserProfile *profile, BrowserVideoLanguage language);
void browser_profile_set_subtitle_language(
    BrowserProfile *profile, BrowserSubtitleLanguage language);
void browser_profile_set_alternate_language(
    BrowserProfile *profile, BrowserAlternateLanguage language);
void browser_profile_set_subtitle_size(
    BrowserProfile *profile, BrowserSubtitleSize size);
void browser_profile_set_subtitle_background(
    BrowserProfile *profile, BrowserSubtitleBackground background);
void browser_profile_set_youtube_compact_results(
    BrowserProfile *profile, bool compact);
void browser_profile_set_youtube_channel_banners(
    BrowserProfile *profile, bool shown);
void browser_profile_set_youtube_channel_switching(BrowserProfile *profile, bool enabled);
void browser_profile_set_youtube_audio_only(
    BrowserProfile *profile, bool enabled);
void browser_profile_set_video_startup_buffering(
    BrowserProfile *profile, bool enabled);
void browser_profile_set_resume_offline_downloads(
    BrowserProfile *profile, bool enabled);
void browser_profile_set_text_entry_mode(
    BrowserProfile *profile, BrowserTextEntryMode mode);
void browser_profile_set_gamepad_face_mapping(
    BrowserProfile *profile, TilefinchGamepadFaceMapping mapping);
void browser_profile_set_content_blocker_mode(
    BrowserProfile *profile, ContentBlockerMode mode);
void browser_profile_set_content_blocker_cosmetic_hiding(
    BrowserProfile *profile, bool enabled);
void browser_profile_set_content_blocker_paywall_scripts(
    BrowserProfile *profile, bool blocked);
void browser_profile_record_content_blocked(
    BrowserProfile *profile, uint64_t count);
void browser_profile_set_reader_font(
    BrowserProfile *profile, BrowserReaderFont font);
void browser_profile_set_remember_reader_site_scale(
    BrowserProfile *profile, bool enabled);
bool browser_profile_set_basic_fallback_mode(
    BrowserProfile *profile, BrowserBasicFallbackMode mode);
bool browser_profile_set_heavy_pages_mode(
    BrowserProfile *profile, BrowserHeavyPagesMode mode);
/* Remembers (or forgets) "always run" for this URL's site. False when the
   list is full or the URL has no site. */
bool browser_profile_set_heavy_site_allowed(
    BrowserProfile *profile, const char *url, bool allowed);
/* Remembers (or forgets) a script-memory stop for this URL's site; a
   full list drops its oldest site. True when the list changed. A note
   names a visited site, so none is remembered while URL history is off;
   turning history off forgets them all, and forgetting a history address
   forgets its site's note. */
bool browser_profile_set_site_script_memory_stopped(
    BrowserProfile *profile, const char *url, bool stopped);
/* Remembers (or forgets) that this URL's site loads in full, with the
   same limit and history rules as the script-memory notes; Reset site
   settings and forgetting a history address forget it too. True when the
   list changed. */
bool browser_profile_set_site_loads_in_full(
    BrowserProfile *profile, const char *url, bool full);
void browser_profile_set_reader_auto_mode(
    BrowserProfile *profile, bool enabled);
void browser_profile_set_update_check_enabled(
    BrowserProfile *profile, bool enabled);
void browser_profile_set_update_channel(
    BrowserProfile *profile, BrowserUpdateChannel channel);
void browser_profile_set_glyph_language(
    BrowserProfile *profile, BrowserGlyphLanguage language);
void browser_profile_set_color_emoji(
    BrowserProfile *profile, bool enabled);
void browser_profile_set_glyph_offers_enabled(
    BrowserProfile *profile, bool enabled);
void browser_profile_set_glyph_offer_declined_mask(
    BrowserProfile *profile, uint16_t mask);
void browser_profile_set_update_check_last_unix(
    BrowserProfile *profile, uint64_t unix_seconds);
void browser_profile_set_update_check_available_sequence(
    BrowserProfile *profile, uint64_t sequence);
bool browser_profile_reader_site_font_percent(
    const BrowserProfile *profile, const char *url, unsigned *percent);
bool browser_profile_record_reader_site_font_percent(
    BrowserProfile *profile, const char *url, unsigned percent);
bool browser_profile_reader_site_always(
    const BrowserProfile *profile, const char *url);
bool browser_profile_set_reader_site_always(
    BrowserProfile *profile, const char *url, bool enabled);
size_t browser_profile_reader_site_count(const BrowserProfile *profile);

bool browser_profile_content_blocker_site_allowed(
    const BrowserProfile *profile, const char *url);
bool browser_profile_set_content_blocker_site_allowed(
    BrowserProfile *profile, const char *url, bool allowed);
size_t browser_profile_content_blocker_allowed_site_count(
    const BrowserProfile *profile);
const char *browser_profile_content_blocker_allowed_site(
    const BrowserProfile *profile, size_t index);
bool browser_profile_import_content_blocker_allowed_sites(
    BrowserProfile *profile, const char *path,
    BrowserProfileAllowlistImport *result);

bool browser_profile_add_bookmark(
    BrowserProfile *profile, const char *url, const char *title);
bool browser_profile_has_bookmark(
    const BrowserProfile *profile, const char *url);
bool browser_profile_remove_bookmark(
    BrowserProfile *profile, const char *url);
size_t browser_profile_bookmark_count(const BrowserProfile *profile);
const BrowserProfilePage *browser_profile_bookmark(
    const BrowserProfile *profile, size_t index);

bool browser_profile_record_history(
    BrowserProfile *profile, const char *url, const char *title);
size_t browser_profile_history_count(const BrowserProfile *profile);
const BrowserProfilePage *browser_profile_history(
    const BrowserProfile *profile, size_t index);
/* Removes one address from history. The file is rewritten whole on save. */
bool browser_profile_forget_history(
    BrowserProfile *profile, const char *url);
size_t browser_profile_suggest(
    const BrowserProfile *profile, const char *query,
    BrowserProfileSuggestion *suggestions, size_t capacity);

/* Off by default, including profiles written before this preference existed.
   Disabling also clears retained positions. */
bool browser_profile_save_playback_positions(const BrowserProfile *profile);
void browser_profile_set_save_playback_positions(BrowserProfile *profile, bool enabled);
bool browser_profile_clear_playback_positions(BrowserProfile *profile);
bool browser_profile_record_resume(
    BrowserProfile *profile, const char *video_id,
    uint64_t position_us, uint64_t duration_us);
bool browser_profile_resume(
    const BrowserProfile *profile, const char *video_id,
    BrowserProfileResume *resume);

/*
 * A separate, bounded crash-recovery journal. It deliberately retains only
 * an HTTP(S) URL and clamped scroll offset; page, form, DOM, and JS state
 * never enter the file.
 */
bool browser_recovery_url_supported(const char *url);
bool browser_recovery_save(
    const char *path, const char *url, int scroll_y);
bool browser_recovery_load(
    const char *path, BrowserRecoveryCheckpoint *checkpoint);
/* Remove the checkpoint and its staging/rotation sidecars. Missing files
   are success; a real removal error is reported. */
bool browser_recovery_clear(const char *path);

bool browser_profile_build_page(
    BrowserProfile *profile, bool history,
    char **html, size_t *length);
bool browser_profile_build_homepage(
    BrowserProfile *profile, char **html, size_t *length);

#endif

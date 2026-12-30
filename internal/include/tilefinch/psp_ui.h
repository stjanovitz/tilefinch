#ifndef TILEFINCH_PSP_UI_H
#define TILEFINCH_PSP_UI_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "tilefinch/zip_install.h"

#include "tilefinch/diagnostic_qr.h"
#include "tilefinch/diagnostics.h"
#include "tilefinch/media_chapters.h"
#include "tilefinch/page_dialog.h"
#include "tilefinch/page_outline.h"
#include "tilefinch/embed.h"
#include "tilefinch/downloads.h"
#include "tilefinch/psp_media_state.h"
#include "tilefinch/psp_ui_theme.h"

#include "tilefinch/preferences.h"
#include "tilefinch/youtube_preferences.h"
#include "tilefinch/feed_view.h"
#include "tilefinch/font.h"
#include "tilefinch/update_history.h"

#define PSP_UI_URL_CAPACITY 512
#define PSP_UI_TITLE_CAPACITY 128
#define PSP_UI_STATUS_CAPACITY 80
/* Character ceiling of a scale-2 toast on the 480-pixel PSP display. */
#define PSP_UI_LARGE_TOAST_CHARACTER_LIMIT 36u
/* A page's same-URL auto-reload, offered instead of forced once the reader
   has pressed a button on it. Square is the page screen's reload control
   (PSP_UI_BUTTON_RELOAD, PSP_UI_ACTION_RELOAD). */
#define PSP_UI_STATUS_RELOAD_OFFER "PAGE WANTS TO RELOAD  SQUARE RELOADS"
_Static_assert(sizeof(PSP_UI_STATUS_RELOAD_OFFER) - 1u
                   <= PSP_UI_LARGE_TOAST_CHARACTER_LIMIT,
               "the reload offer must fit the large PSP toast");
/* Multiline diagnostics use measured proportional width, so the explanatory
   line can be longer without shrinking the chrome font. */
#define PSP_UI_MULTILINE_TOAST_CHARACTER_LIMIT 64u
#define PSP_UI_MENU_ITEM_COUNT 7
#define PSP_UI_MEDIA_TITLE_CAPACITY 128
#define PSP_UI_MEDIA_TITLE_BAR_HEIGHT 42
#define PSP_UI_TAB_LIMIT 5
#define PSP_UI_TAB_TITLE_CAPACITY 40
#define PSP_UI_TAB_DOMAIN_CAPACITY 48
#define PSP_UI_TAB_THUMBNAIL_WIDTH 60
#define PSP_UI_TAB_THUMBNAIL_HEIGHT 34
#define PSP_UI_TEXT_ENTRY_CAPACITY 512
#define PSP_UI_TEXT_SUGGESTION_LIMIT BROWSER_PROFILE_SUGGESTION_LIMIT
#define PSP_UI_FIND_QUERY_LIMIT 96u
#define PSP_UI_GLYPH_INSTALLED_MASK_BITS 11u

/*
 * Native chrome surfaces (HOME and COLLECTIONS). Both read bounded views the
 * frontend refreshes when the underlying data changes; the frame path never
 * allocates and never reaches into the profile itself. Row strings are
 * borrowed pointers into profile/library storage, following the
 * TilefinchSettingsSuggestion convention: valid until that storage is mutated,
 * which is exactly when the frontend refreshes the view.
 */
/* Settings > Device & storage > Site data & storage lists at most this
   many sites; the core keeps choices for more, reachable per site. */
#define PSP_UI_SITE_STORAGE_ROW_LIMIT 16u
#define PSP_UI_HOME_TILE_LIMIT 6
#define PSP_UI_HOME_CONTINUE_LIMIT 4
#define PSP_UI_HOME_LABEL_CAPACITY 24
#define PSP_UI_HOME_DETAIL_CAPACITY 40
/* The largest section is history, which the profile caps at 100. */
#define PSP_UI_COLLECTIONS_ROW_LIMIT BROWSER_PROFILE_HISTORY_LIMIT
#define PSP_UI_COLLECTIONS_TRAILING_CAPACITY 14

typedef struct {
    uint8_t count;
    uint8_t active_index;
    uint8_t hibernated_mask;
    uint8_t queued_mask;
    bool can_create;
    char titles[PSP_UI_TAB_LIMIT][PSP_UI_TAB_TITLE_CAPACITY];
    char domains[PSP_UI_TAB_LIMIT][PSP_UI_TAB_DOMAIN_CAPACITY];
    uint8_t thumbnail_valid_mask;
    uint16_t thumbnails[PSP_UI_TAB_LIMIT]
                       [PSP_UI_TAB_THUMBNAIL_WIDTH
                        * PSP_UI_TAB_THUMBNAIL_HEIGHT];
} PspUiTabsView;

typedef struct {
    char label[PSP_UI_HOME_LABEL_CAPACITY];
    char detail[PSP_UI_HOME_DETAIL_CAPACITY];
    /* detail is a site's host (psp_ui_host_label), shown so its end stays
       on screen; otherwise it is plain text. */
    bool detail_is_host;
} PspUiHomeEntry;

typedef struct {
    uint8_t tile_count;
    uint8_t continue_count;
    /* False until the engine finishes coming up behind the first frame; the
       surface stays fully interactive either way and says so in its hint. */
    bool engine_ready;
    PspUiHomeEntry tiles[PSP_UI_HOME_TILE_LIMIT];
    PspUiHomeEntry continues[PSP_UI_HOME_CONTINUE_LIMIT];
} PspUiHomeView;

typedef enum {
    PSP_UI_COLLECTION_SAVED = 0,
    PSP_UI_COLLECTION_BOOKMARKS,
    PSP_UI_COLLECTION_HISTORY,
    PSP_UI_COLLECTION_DOWNLOADS,
    PSP_UI_COLLECTION_SCREENSHOTS,
    /* Compatibility spelling for callers predating the Saved label. */
    PSP_UI_COLLECTION_OFFLINE = PSP_UI_COLLECTION_SAVED
} PspUiCollectionSection;

#define PSP_UI_COLLECTION_SECTION_COUNT 5u

typedef struct {
    const char *title;
    const char *detail;
    char trailing[PSP_UI_COLLECTIONS_TRAILING_CAPACITY];
    bool deletable;
    bool is_web_app;
    bool is_file;
    bool app_theme_valid;
    uint16_t app_theme_rgb565;
    uint16_t progress_per_mille;
    uint8_t offline_state;
    /* An installed app whose bytecode needs recompiling (X offers it). */
    bool needs_recompile;
    uint32_t offline_id;
    const unsigned char *icon_rgba;
} PspUiCollectionsRow;

typedef struct {
    uint8_t section;
    uint8_t bookmark_mode; /* PspBookmarkMode, only for Bookmarks. */
    uint16_t count;
    const char *empty_message;
    PspUiCollectionsRow rows[PSP_UI_COLLECTIONS_ROW_LIMIT];
} PspUiCollectionsView;

typedef struct {
    char origin[48];
    /* Size and a translated place: up to 3 bytes a character. */
    char detail[64];
    /* A BrowserSiteStoragePolicy, or 3 for "Memory Stick this session". */
    uint8_t state;
} PspUiSiteStorageRow;

/* Filled by the frontend when Site data & storage opens. */
typedef struct {
    uint8_t count;
    /* The translated "Free space:" and a size. */
    char stick_free[64];
    PspUiSiteStorageRow rows[PSP_UI_SITE_STORAGE_ROW_LIMIT];
} PspUiSiteStorageView;

/* PspUiOfflineAppPreview.operation: OfflineWebAppOperation, or this. */
#define PSP_UI_OFFLINE_APP_RECOMPILE 3u

typedef TilefinchAppPreview PspUiOfflineAppPreview;

typedef TilefinchDownloadPreview PspUiFileDownloadPreview;

/* A page's alert(), confirm() or prompt() (tilefinch/page_dialog.h). Every
   string is already plain, bounded text; host is empty when the page has no
   host to name. value is prompt's current answer. right_to_left says message
   holds prepared right-to-left rows (psp_ui_page_dialog_prepare). */
typedef struct {
    PageDialogKind kind;
    bool offer_suppress;
    bool right_to_left;
    bool browser_draft;
    const char *host;
    const char *message;
    const char *value;
} PspUiPageDialogView;

/* The browser's microphone question (tilefinch/media_capture.h), over the
   page with the real address bar above it. host is the top-level page's
   ASCII host, never page text. selection is the highlighted row: 0 Allow
   this time, 1 Always allow on this site (skipped when !can_remember),
   2 Block. */
typedef struct {
    const char *host;
    bool from_frame;
    bool can_remember;
    uint8_t selection;
} PspUiMicrophonePromptView;

typedef enum {
    PSP_UI_BUTTON_UP       = 1u << 0,
    PSP_UI_BUTTON_DOWN     = 1u << 1,
    PSP_UI_BUTTON_LEFT     = 1u << 2,
    PSP_UI_BUTTON_RIGHT    = 1u << 3,
    PSP_UI_BUTTON_CONFIRM  = 1u << 4,
    PSP_UI_BUTTON_CANCEL   = 1u << 5,
    PSP_UI_BUTTON_TOOLBAR  = 1u << 6,
    PSP_UI_BUTTON_RELOAD   = 1u << 7,
    PSP_UI_BUTTON_PAGE_UP  = 1u << 8,
    PSP_UI_BUTTON_PAGE_DOWN = 1u << 9,
    PSP_UI_BUTTON_ADDRESS  = 1u << 10,
    PSP_UI_BUTTON_MENU     = 1u << 11
} PspUiButton;

typedef enum {
    PSP_UI_ACTION_NONE = 0,
    PSP_UI_ACTION_FOCUS_PREVIOUS,
    PSP_UI_ACTION_FOCUS_NEXT,
    PSP_UI_ACTION_FOCUS_UP,
    PSP_UI_ACTION_FOCUS_DOWN,
    PSP_UI_ACTION_FOCUS_LEFT,
    PSP_UI_ACTION_FOCUS_RIGHT,
    /* Cursor handoff: focus the target nearest pointer_x/pointer_y. */
    PSP_UI_ACTION_FOCUS_AT,
    PSP_UI_ACTION_ACTIVATE,
    /* Contextual START on a focused single-line field: commit the HTML
       implicit-submit/default Enter action without reopening text entry. */
    PSP_UI_ACTION_SUBMIT_FOCUSED_TEXT,
    PSP_UI_ACTION_BACK,
    PSP_UI_ACTION_FORWARD,
    PSP_UI_ACTION_RELOAD,
    PSP_UI_ACTION_TOGGLE_READER,
    PSP_UI_ACTION_TOGGLE_BASIC,
    PSP_UI_ACTION_TOGGLE_READER_SITE,
    PSP_UI_ACTION_PAGE_UP,
    PSP_UI_ACTION_PAGE_DOWN,
    PSP_UI_ACTION_SCROLL_TOP,
    PSP_UI_ACTION_SCROLL_BOTTOM,
    PSP_UI_ACTION_OPEN_ADDRESS,
    PSP_UI_ACTION_OPEN_VOICE_ADDRESS,
    PSP_UI_ACTION_OPEN_FIND,
    PSP_UI_ACTION_FIND_PREVIOUS,
    PSP_UI_ACTION_FIND_NEXT,
    PSP_UI_ACTION_FIND_EDIT,
    PSP_UI_ACTION_FIND_CLOSE,
    PSP_UI_ACTION_VOICE_FOCUSED_TEXT,
    PSP_UI_ACTION_HOME,
    PSP_UI_ACTION_SAVE_FOR_LATER,
    PSP_UI_ACTION_INSTALL_OFFLINE_APP,
    PSP_UI_ACTION_CONFIRM_OFFLINE_APP,
    PSP_UI_ACTION_CANCEL_OFFLINE_APP,
    PSP_UI_ACTION_RECOMPILE_OFFLINE_APP,
    PSP_UI_ACTION_OPEN_OFFLINE_APP_ANYWAY,
    PSP_UI_ACTION_SHOW_OFFLINE,
    PSP_UI_ACTION_SHOW_DOWNLOADS,
    PSP_UI_ACTION_SHOW_SCREENSHOTS,
    PSP_UI_ACTION_TOGGLE_BOOKMARK,
    PSP_UI_ACTION_SWITCH_TAB,
    PSP_UI_ACTION_NEW_TAB,
    PSP_UI_ACTION_CLOSE_TAB,
    PSP_UI_ACTION_SHOW_BOOKMARKS,
    PSP_UI_ACTION_SHOW_HOMEPAGE,
    PSP_UI_ACTION_SHOW_HISTORY,
    PSP_UI_ACTION_SCREENSHOT,
    PSP_UI_ACTION_CHECK_WIFI_SIGN_IN,
    PSP_UI_ACTION_BUILD_DIAGNOSTIC_QR,
    PSP_UI_ACTION_DIAGNOSTIC_QR_PREVIOUS,
    PSP_UI_ACTION_DIAGNOSTIC_QR_NEXT,
    PSP_UI_ACTION_DIAGNOSTIC_QR_PART_PREVIOUS,
    PSP_UI_ACTION_DIAGNOSTIC_QR_PART_NEXT,
    PSP_UI_ACTION_CLOSE_DIAGNOSTIC_QR,
    PSP_UI_ACTION_POWER_TEST,
    PSP_UI_ACTION_MEDIA_TEST,
    /* Opens the native text-entry service for the local, explicitly
       untrusted Developer update endpoint. Page content cannot emit this. */
    PSP_UI_ACTION_EDIT_DEVELOPER_URL,
    /* Commits the Experimental screen's decoder-program selection to the
       boot override, and -- on the second press, once the restart prompt is
       up -- restarts to apply it. One emitter, two phases, because the
       receiver owns the prompt bit that tells them apart. Page content
       cannot emit this either. */
    PSP_UI_ACTION_SET_VIDEO_DECODER,
    /* Native surfaces. HOME_ACTIVATE and COLLECTION_ACTIVATE carry
       intent.list_index; COLLECTION_DELETE is only ever emitted after the
       row's own confirm step. */
    PSP_UI_ACTION_SHOW_HOME,
    PSP_UI_ACTION_HOME_ACTIVATE,
    PSP_UI_ACTION_COLLECTION_ACTIVATE,
    PSP_UI_ACTION_COLLECTION_DELETE,
    PSP_UI_ACTION_RECOVERY_READER,
    PSP_UI_ACTION_RECOVERY_DISABLE_JAVASCRIPT,
    PSP_UI_ACTION_RECOVERY_AUDIO_ONLY,
    PSP_UI_ACTION_RECOVERY_LOWER_QUALITY,
    PSP_UI_ACTION_RECOVERY_RETURN,
    /* Present this page's Basic view (its DOM still exists). */
    PSP_UI_ACTION_RECOVERY_BASIC,
    /* Reload the failed address with page JavaScript off for that one load
       and present it in Basic view. */
    PSP_UI_ACTION_RECOVERY_RELOAD_BASIC,
    /* Site data & storage. SHOW asks the frontend to fill the site list;
       DELETE carries
       intent.list_index and follows the row's own confirm step. The three
       answers close the Memory Stick offer. Page content emits none. */
    PSP_UI_ACTION_SHOW_SITE_STORAGE,
    PSP_UI_ACTION_SITE_STORAGE_DELETE,
    PSP_UI_ACTION_STORAGE_OFFER_SESSION,
    PSP_UI_ACTION_STORAGE_OFFER_ALWAYS,
    PSP_UI_ACTION_STORAGE_OFFER_DECLINE,
    /* The heavy-page offer (an app shell that needs a lot of script): run
       it for this session, always for this site, or not now. STOP_SCRIPTS
       comes from the "page scripts still running" status. */
    PSP_UI_ACTION_HEAVY_RUN_SESSION,
    PSP_UI_ACTION_HEAVY_RUN_ALWAYS,
    PSP_UI_ACTION_HEAVY_CANCEL,
    PSP_UI_ACTION_HEAVY_STOP_SCRIPTS,
    /* The frame offer (psp_ui_show_heavy_frame_offer): start the page's
       held frame scripts, or not now. Neither touches the page's own
       answer or the site's Heavy pages allowance. */
    PSP_UI_ACTION_HEAVY_FRAME_START,
    PSP_UI_ACTION_HEAVY_FRAME_NOT_NOW,
    /* The "load without scripts?" offer for a site whose page last ran
       out of script memory: X accepts (site JavaScript off, reload), O
       declines. */
    PSP_UI_ACTION_SCRIPTS_OFF_ACCEPT,
    PSP_UI_ACTION_SCRIPTS_OFF_DECLINE,
    /* A page opened in Basic view by default: load the full page, with its
       scripts, this once (the notice's X, or Page tools). */
    PSP_UI_ACTION_TRY_FULL_PAGE,
    PSP_UI_ACTION_EXIT,
    PSP_UI_ACTION_YOUTUBE_LOGIN_SAVE,
    PSP_UI_ACTION_YOUTUBE_LOGIN_ALWAYS,
    PSP_UI_ACTION_YOUTUBE_LOGIN_NOT_NOW,
    PSP_UI_ACTION_YOUTUBE_LOGIN_NEVER,
    PSP_UI_ACTION_YOUTUBE_SIGNIN_CONTINUE,
    PSP_UI_ACTION_DOWNLOAD_LINK,
    PSP_UI_ACTION_CONFIRM_FILE_DOWNLOAD,
    PSP_UI_ACTION_CANCEL_FILE_DOWNLOAD,
    PSP_UI_ACTION_CONFIRM_ZIP_INSTALL,
    PSP_UI_ACTION_CANCEL_ZIP_INSTALL,
    /* Page tools > Stop microphone: end the page's capture now. */
    PSP_UI_ACTION_STOP_MICROPHONE,
    PSP_UI_ACTION_SHARE_PAGE,
    PSP_UI_ACTION_SHARE_LINK,
    PSP_UI_ACTION_CLOSE_SHARE_QR,
    PSP_UI_ACTION_COPY_LINK,
    PSP_UI_ACTION_PASTE_LINK,
    PSP_UI_ACTION_OPEN_LINK_TAB,
    PSP_UI_ACTION_BOOKMARK_LINK,
    PSP_UI_ACTION_BOOKMARK_TOOLS,
    PSP_UI_ACTION_BOOKMARK_SEARCH,
    PSP_UI_ACTION_BOOKMARK_BACK,
    PSP_UI_ACTION_BOOKMARK_CHOOSE,
    PSP_UI_ACTION_LIBRARY_RETURN_HOME,
    PSP_UI_ACTION_OPEN_FEED,
    PSP_UI_ACTION_EDIT_SEARCH_URL,
    PSP_UI_ACTION_JUMP_HEADING,
    PSP_UI_ACTION_LOAD_IMAGES,
    PSP_UI_ACTION_PICK_HISTORY,
    PSP_UI_ACTION_RESUME_READING,
    PSP_UI_ACTION_SELECT_TEXT
} PspUiAction;

/* Stable diagnostic spelling shared by the operation journal and validation
   input harness. Invalid values are reported as "unknown"; NONE is "none". */
const char *psp_ui_action_name(PspUiAction action);

enum {
    PSP_UI_FAILURE_READER = 1u << 0,
    PSP_UI_FAILURE_WIFI = 1u << 1,
    PSP_UI_FAILURE_DISABLE_JAVASCRIPT = 1u << 2,
    PSP_UI_FAILURE_AUDIO_ONLY = 1u << 3,
    PSP_UI_FAILURE_LOWER_QUALITY = 1u << 4,
    PSP_UI_FAILURE_BASIC_VIEW = 1u << 5,
    PSP_UI_FAILURE_RELOAD_BASIC = 1u << 6
};

typedef struct {
    uint32_t held;
    uint32_t pressed;
    uint8_t analog_x;
    uint8_t analog_y;
    /* Actual time since the preceding UI sample. Zero selects the nominal
       16 ms cadence for deterministic host callers and old integrations. */
    unsigned elapsed_ms;
} PspUiInput;

typedef struct {
    unsigned hold_ms;
    bool held;
    bool triggered;
    bool started_on_page;
} PspUiToolbarGesture;

typedef struct {
    PspUiToolbarGesture gesture;
    uint64_t sample_ms;
    bool reader_pending;
    bool portrait_pending;
    bool consume_up;
} PspUiToolbarInputState;

typedef enum {
    PSP_UI_TOOLBAR_GESTURE_NONE,
    PSP_UI_TOOLBAR_GESTURE_TAP,
    PSP_UI_TOOLBAR_GESTURE_READER
} PspUiToolbarGestureResult;

PspUiToolbarGestureResult psp_ui_toolbar_gesture_update(
    PspUiToolbarGesture *gesture, bool held, bool page_eligible,
    unsigned elapsed_ms);

typedef enum {
    PSP_UI_POINTER_NONE = 0,
    PSP_UI_POINTER_MOVE,
    PSP_UI_POINTER_DOWN,
    PSP_UI_POINTER_UP,
    PSP_UI_POINTER_CANCEL
} PspUiPointerPhase;

typedef enum {
#define PSP_UI_SETTING(id, script_name) PSP_UI_SETTING_##id,
#include "tilefinch/psp_ui_settings.def"
#undef PSP_UI_SETTING
} PspUiSettingId;

typedef union {
    bool boolean;
    unsigned unsigned_value;
    BrowserSearchEngine search_engine;
    BrowserColorMode color_mode;
    BrowserChromeTheme chrome_theme;
    BrowserYoutubeQuality youtube_quality;
    BrowserVideoLanguage video_language;
    BrowserSubtitleLanguage subtitle_language;
    BrowserAlternateLanguage alternate_language;
    BrowserSubtitleSize subtitle_size;
    BrowserSubtitleBackground subtitle_background;
    BrowserVideoScaling video_scaling;
    BrowserTextEntryMode text_entry_mode;
    TilefinchGamepadFaceMapping gamepad_face_mapping;
    BrowserReaderFont reader_font;
    BrowserUpdateChannel update_channel;
    BrowserGlyphLanguage glyph_language;
    ContentBlockerMode content_blocker_mode;
    BrowserBasicFallbackMode basic_fallback_mode;
    BrowserHeavyPagesMode heavy_pages_mode;
    WebFontMode web_font_mode;
} PspUiSettingValue;

typedef struct {
    PspUiSettingId id;
    PspUiSettingValue value;
} PspUiSettingChange;

typedef enum {
    PSP_UI_VOICE_COMPONENT_UNKNOWN = 0,
    PSP_UI_VOICE_COMPONENT_NOT_INSTALLED,
    PSP_UI_VOICE_COMPONENT_CHECKING,
    PSP_UI_VOICE_COMPONENT_DOWNLOADING,
    PSP_UI_VOICE_COMPONENT_INSTALLING,
    PSP_UI_VOICE_COMPONENT_READY,
    PSP_UI_VOICE_COMPONENT_ERROR,
    PSP_UI_VOICE_COMPONENT_LEGACY
} PspUiVoiceComponentPhase;

typedef enum {
    PSP_UI_GLYPH_COMPONENT_UNKNOWN = 0,
    PSP_UI_GLYPH_COMPONENT_NOT_INSTALLED,
    PSP_UI_GLYPH_COMPONENT_CHECKING,
    PSP_UI_GLYPH_COMPONENT_DOWNLOADING,
    PSP_UI_GLYPH_COMPONENT_INSTALLING,
    PSP_UI_GLYPH_COMPONENT_READY,
    PSP_UI_GLYPH_COMPONENT_ERROR
} PspUiGlyphComponentPhase;

/* The in-page language-pack offer's answers (PspUiIntent). */
typedef enum {
    PSP_UI_GLYPH_OFFER_NONE = 0,
    /* X on the offer: opens the confirmation and asks for the signed size.
       Nothing is downloaded. */
    PSP_UI_GLYPH_OFFER_CONFIRM,
    /* X on the confirmation once the size is known: the only answer that
       installs. */
    PSP_UI_GLYPH_OFFER_INSTALL,
    /* O on the confirmation (or the Menu button over it). */
    PSP_UI_GLYPH_OFFER_CANCEL,
    /* Triangle on the offer. */
    PSP_UI_GLYPH_OFFER_NEVER
} PspUiGlyphOfferAnswer;

/* The confirmation's body: the signed size is being fetched, is known, or
   the check failed with the operation's own message. */
typedef enum {
    PSP_UI_GLYPH_CONFIRM_CHECKING = 0,
    PSP_UI_GLYPH_CONFIRM_READY,
    PSP_UI_GLYPH_CONFIRM_ERROR
} PspUiGlyphConfirmPhase;

typedef enum {
    PSP_UI_CURSOR_CROSSHAIR = 0,
    PSP_UI_CURSOR_POINTER,
    PSP_UI_CURSOR_TEXT,
    PSP_UI_CURSOR_MOVE,
    PSP_UI_CURSOR_WAIT,
    PSP_UI_CURSOR_NOT_ALLOWED,
    PSP_UI_CURSOR_RESIZE_HORIZONTAL,
    PSP_UI_CURSOR_RESIZE_VERTICAL,
    PSP_UI_CURSOR_HIDDEN
} PspUiCursorShape;

typedef struct {
    PspUiAction action;
    uint8_t tab_index;
    /* Row index inside the active native surface. */
    uint8_t list_index;
    uint8_t quick_search; /* BrowserQuickSearch, only for OPEN_ADDRESS */
    int scroll_delta;
    PspUiPointerPhase pointer_phase;
    int pointer_x;
    int pointer_y;
    bool scroll_settle;
    bool visual_changed;
    PspUiSettingChange setting;
    bool clear_cache_requested;
    bool clear_cookies_requested;
    bool clear_local_storage_requested;
    bool clear_session_storage_requested;
    bool clear_compiled_scripts_requested;
    bool clear_site_data_requested;
    bool reset_site_permissions_requested;
    bool update_primary_requested;
    bool update_cancel_requested;
    /* Square on the Update page while it offers a trial that did not
       finish starting (update_discard_enabled). */
    bool update_discard_requested;
    bool update_versions_requested;
    bool update_versions_closed;
    bool update_version_selected;
    bool load_content_blocker_allowlist_requested;
    bool voice_component_probe_requested;
    bool voice_component_primary_requested;
    bool voice_component_cancel_requested;
    bool voice_component_remove_requested;
    bool glyph_component_probe_requested;
    bool glyph_component_primary_requested;
    bool glyph_component_cancel_requested;
    bool glyph_component_remove_requested;
    uint8_t glyph_component_pack;
    /* PspUiGlyphOfferAnswer. INSTALL also raises
       glyph_component_primary_requested for glyph_component_pack, so the
       offer installs through exactly the menu's download path. */
    uint8_t glyph_offer_answer;
    bool theme_catalog_probe_requested;
    bool theme_catalog_closed;
    bool theme_selected;
    uint8_t theme_index;
} PspUiIntent;

typedef enum {
    PSP_UI_SCREEN_PAGE = 0,
    PSP_UI_SCREEN_MENU,
    PSP_UI_SCREEN_PAGE_TOOLS,
    PSP_UI_SCREEN_SITE_CONTROLS,
    PSP_UI_SCREEN_PAGE_INFORMATION,
    PSP_UI_SCREEN_OFFLINE_APP_PREVIEW,
    PSP_UI_SCREEN_FAILURE_RECOVERY,
    PSP_UI_SCREEN_HELP,
    PSP_UI_SCREEN_HELP_DETAIL,
    PSP_UI_SCREEN_OPTIONS,
    PSP_UI_SCREEN_OPTION_ITEMS,
    PSP_UI_SCREEN_THEME_OPTIONS,
    PSP_UI_SCREEN_EXPERIMENTAL_OPTIONS,
    PSP_UI_SCREEN_GLYPH_OPTIONS,
    PSP_UI_SCREEN_VIDEO_LANGUAGE_OPTIONS,
    PSP_UI_SCREEN_UPDATE,
    PSP_UI_SCREEN_UPDATE_VERSIONS,
    PSP_UI_SCREEN_DATA_OPTIONS,
    PSP_UI_SCREEN_DIAGNOSTIC_QR,
    PSP_UI_SCREEN_TABS,
    PSP_UI_SCREEN_TEXT_ENTRY,
    PSP_UI_SCREEN_FIND,
    /* One site of Site data & storage: its choice, and deleting its data. */
    PSP_UI_SCREEN_STORAGE_SITE,
    /* A site outgrew RAM: X this session, Triangle always, O no. */
    PSP_UI_SCREEN_STORAGE_OFFER,
    /* An app shell needs a lot of script: X this session, Triangle always,
       O not now. */
    PSP_UI_SCREEN_HEAVY_OFFER,
    /*
     * Native chrome surfaces. Unlike every screen above they are full
     * surfaces rather than overlays over a page: they own the whole panel,
     * keep the analog cursor live, and are never captured as tab state.
     */
    PSP_UI_SCREEN_HOME,
    PSP_UI_SCREEN_COLLECTIONS,
    /* The language-pack offer's confirmation: the pack's signed size, then
       X Install / O Cancel. An overlay over the page; appended so the
       surfaces above keep their numbers. */
    PSP_UI_SCREEN_GLYPH_OFFER,
    PSP_UI_SCREEN_YOUTUBE_LOGIN,
    PSP_UI_SCREEN_FILE_DOWNLOAD,
    PSP_UI_SCREEN_ZIP_INSTALL,
    /* A page's simple dialog, over the page. Shown only by the modal loop
       in psp_app_page_dialog.c, which owns its input. */
    PSP_UI_SCREEN_PAGE_DIALOG,
    /* The browser's microphone question, over the page. Shown only by the
       modal loop in psp_app_media_capture.c, which owns its input. */
    PSP_UI_SCREEN_MICROPHONE_PROMPT,
    PSP_UI_SCREEN_SHARE,
    PSP_UI_SCREEN_SHARE_QR,
    PSP_UI_SCREEN_IMAGE,
    PSP_UI_SCREEN_SELECT_TEXT,
    PSP_UI_SCREEN_CONTEXT
} PspUiScreen;

typedef enum {
    PSP_CONTEXT_WAIT, PSP_CONTEXT_CANCEL, PSP_CONTEXT_VIEW, PSP_CONTEXT_TAB,
    PSP_CONTEXT_BACKGROUND, PSP_CONTEXT_BOOKMARK, PSP_CONTEXT_COPY, PSP_CONTEXT_QR,
    PSP_CONTEXT_DOWNLOAD, PSP_CONTEXT_SEARCH, PSP_CONTEXT_WIKIPEDIA, PSP_CONTEXT_YOUTUBE,
    PSP_CONTEXT_FIND, PSP_CONTEXT_OPEN, PSP_CONTEXT_EDIT, PSP_CONTEXT_PASTE
} PspContextChoice;

typedef struct {
    const char *title, *address, *preview;
    const char *labels[7];
    PspContextChoice actions[7];
    unsigned count, selected;
} PspContextMenu;

/* Borrowed by the full-screen share panel only. The encoding is the same
   row-major, packed matrix used by Diagnostic QR, never a bundled report. */
typedef struct {
    const uint8_t *modules;
    unsigned module_count;
    bool link;
    bool from_page;
    char host[256];
} PspUiShareQr;

/* True for the native surfaces above, which draw instead of the page. */
bool psp_ui_screen_is_native_surface(PspUiScreen screen);

typedef struct {
    const char *description;
    const char *text;
    const TilefinchSettingsSuggestion *suggestions;
    size_t cursor;
    size_t suggestion_count;
    int suggestion_selection;
    unsigned cell;
    bool shifted;
    bool numbers;
    bool replace_all;
    bool allow_submit;
    bool navigation;
} PspUiTextEntryView;

typedef struct {
    char query[PSP_UI_FIND_QUERY_LIMIT + 1u];
    size_t match_count;
    size_t selected;
    bool truncated;
    bool wrapped;
} PspUiFindView;

/* What a status toast offers beyond its text. One at a time: every
   psp_ui_show_status resets it to PLAIN. */
typedef enum {
    PSP_UI_TOAST_PLAIN = 0,
    /* toast_payload is the TilefinchTlsGuidance second line. It outlives
       the toast: the failure sheet for the same failure shows the clock
       hint. */
    PSP_UI_TOAST_TLS,
    /* X opens the Wi-Fi sign-in check, O dismisses. */
    PSP_UI_TOAST_WIFI_SIGN_IN,
    /* X stops page scripts, O keeps reading. */
    PSP_UI_TOAST_HEAVY_SCRIPTS,
    /* The language-pack offer; toast_payload is the TilefinchGlyphPack. */
    PSP_UI_TOAST_GLYPH_OFFER,
    /* The saved interface language needs a download; toast_payload is the
       TilefinchUiLanguage. */
    PSP_UI_TOAST_LANGUAGE_REPAIR,
    /* A pending page load's status ("RECEIVING PAGE  O CANCEL");
       toast_payload is its BrowserNavigationPhase. */
    PSP_UI_TOAST_LOADING,
    /* The site's page ran out of script memory last time: X loads it
       without scripts, O keeps them (PSP_UI_ACTION_SCRIPTS_OFF_*). */
    PSP_UI_TOAST_SCRIPTS_OFF_OFFER,
    /* The page opened in Basic view by default because its site's scripts
       ran out of memory last time: X loads the full page
       (PSP_UI_ACTION_TRY_FULL_PAGE), O keeps Basic view. */
    PSP_UI_TOAST_BASIC_DEFAULT,
    PSP_UI_TOAST_VIDEO_DETAILS
} PspUiToastKind;

typedef struct {
    bool chrome_visible;
    bool portrait : 1;
    bool portrait_scrolling : 1;
    PspUiScreen screen;
    bool history_enabled;
    bool restore_last_page;
    bool tab_hibernation_enabled;
    bool resume_offline_downloads;
    bool experimental_voice_input;
    bool adaptive_voice_memory;
    bool analog_cursor_enabled;
    bool danzeff_text_input;
    bool cursor_visible;
    uint8_t cursor_pointer_down : 1;
    uint8_t youtube_topics : 1;
    uint8_t wifi_diagnostics : 1;
    /* Native locale uses the spare cursor-status bits, keeping snapshots
       within the existing 1 KiB admission ceiling. */
    uint8_t ui_language : 4;
    /* Basic content blocking also blocks paywall scripts (opt-in); the
       byte's last spare bit. */
    uint8_t content_blocker_paywall_scripts : 1;
    uint8_t youtube_signin_diagnostics : 1;
    uint8_t youtube_login_policy : 2;
    uint8_t rotate_hint_always : 1;
    uint8_t youtube_signin_continue : 1;
    uint8_t youtube_system_language : 1;
    /* The Unencrypted audio row, in this byte's spare bits: a
       BrowserInsecureAudioAnswer (Ask, Allow or Block) for the page's site,
       this session only. */
    uint8_t insecure_audio_site_answer : 2;
    /* The Microphone row, a MediaCapturePermission (Ask, Allow, Block) for
       the page's origin, and whether page capture is live (Page tools then
       offers Stop microphone); bits that fill the padding before the
       uint16_t below, so the 1 KiB state does not grow. */
    uint8_t microphone_site_answer : 2;
    uint8_t microphone_live : 1;
    /* The Update page offers TRY AGAIN (X) and DISCARD (Square) for a
       trial whose recovery screen was answered with O or timed out; one of
       this byte's spare bits. Every psp_ui_set_update clears it and
       psp_ui_set_update_discard sets it. */
    uint8_t update_discard_enabled : 1;
    /* The page was opened in Basic view by default: Page tools offers Try
       full page. Another spare bit of the same byte. */
    uint8_t basic_default_page : 1;
    uint8_t validation_power_test_phase : 1;
    uint8_t validation_media_test_phase : 1;
    uint16_t cursor_shape : 4;
    uint16_t video_language : 4;
    uint16_t subtitle_language : 4;
    uint16_t alternate_language : 4;
    /* The disk cache size (0..4 MB), then Keep compiled scripts and the
       size its files use, rounded up to KiB (shown on Site data &
       storage), share one word so the state stays at its ratchet. */
    unsigned persistent_cache_mb : 8;
    unsigned keep_compiled_scripts : 1;
    unsigned compiled_scripts_kib : 23;
    unsigned live_cache_kib;
    bool persist_local_storage;
    bool update_primary_enabled;
    bool update_cancel_enabled;
    /* PspUiToastKind. The validation phases moved beside
       basic_default_page so it could widen without enlarging the 1 KiB
       state. */
    uint8_t toast_kind : 4;
    unsigned youtube_240p : 1;
    unsigned youtube_compact_results : 1;
    unsigned youtube_channel_banners : 1;
    unsigned youtube_channel_switching : 1;
    unsigned youtube_audio_only : 1;
    unsigned subtitle_size : 1;
    unsigned subtitle_background : 1;
    /* Nearest neighbour drawn by the CPU rather than the graphics chip's
       bilinear. Clear is Smooth, which is the default. */
    unsigned video_scaling_sharp : 1;
    unsigned video_startup_buffering : 1;
    unsigned content_blocker_mode : 2;
    unsigned content_blocker_site_allowed : 1;
    unsigned reader_mode : 1;
    /* Reader was engaged by Auto Reader, not by the user: it does not carry
       over to the next navigation (psp_reader_policy.h). */
    unsigned reader_automatic : 1;
    unsigned reader_font_serif : 1;
    unsigned remember_reader_site_scale : 1;
    unsigned reader_auto_mode : 1;
    unsigned content_blocker_cosmetic_hiding : 1;
    unsigned cookie_banner_hidden : 1;
    unsigned chrome_theme : 3;
    unsigned update_check_enabled : 1;
    /* A completed background check found a newer signed release. */
    unsigned update_release_available : 1;
    unsigned developer_update_available : 1;
    unsigned update_channel : 2;
    unsigned javascript_enabled : 1;
    unsigned site_javascript_enabled : 1;
    unsigned site_data_allowed : 1;
    unsigned tls_session_persistence : 1;
    unsigned mixed_content_site_allowed : 1;
    unsigned third_party_cookie_site_allowed : 1;
    unsigned reader_site_always : 1;
    unsigned captive_portal_active : 1;
    /* Explicit user handoff of ordinary PSP controls to the active page.
       HOME remains firmware-owned; Start+Select exits this mode. */
    unsigned page_gamepad_capture : 1;
    unsigned gamepad_circle_primary : 1;
    /* Standards page fullscreen owns the existing 480x272 page viewport;
       native chrome stays hidden until the page exits or the browser chord
       reclaims control. */
    unsigned page_fullscreen : 1;
    unsigned collections_section : 3;
    /* Collections becomes the base while its menus are open, so one bit
       remembers whether its original surface was HOME rather than PAGE. */
    unsigned collections_return_home : 1;
    /* The experimental decoder-program knob the Experimental screen shows, as
       an index into psp_media_wide_program_choice, and whether a saved
       selection is currently asking to restart. Seeded from the parsed boot
       configuration so the picker opens on the spelling the next boot will
       really use, and never holding one the config gate would reject. Both
       ride in this word's spare bits so the state stays at its ratchet. */
    unsigned experimental_decoder_choice : 3;
    unsigned experimental_decoder_restart_prompt : 1;
    /* How far in the cursor has faded, on the theme's focus-settle budget:
       0 is gone, PSP_THEME_MOTION_FOCUS_FRAMES is fully present. It rides
       in the spare bits of this word so the state stays at its ratchet. */
    unsigned cursor_fade : 2;
    /* Root panels rise into place. Nested panels enter from the right and
       parents return from the left; packed here to preserve the state-size
       ratchet. */
    unsigned overlay_motion : 2;
    /* Optional component presentation is compact persistent chrome state,
       not a second controller. Three bits cover every phase and one bit the
       destructive confirmation while preserving the 1 KiB UI ratchet. */
    unsigned voice_component_phase : 3;
    unsigned voice_component_remove_confirmation : 1;
    /* Encodes -1..1000 as 0..1001 in the remaining bitfield word instead of
       growing this per-frame state beyond its 1 KiB ratchet. */
    unsigned voice_component_progress_plus_one : 10;
    unsigned glyph_language : 4;
    unsigned color_emoji : 1;
    /* The toast was raised on the page: a page toast (a loading hint, say)
       waits under a menu opened over it rather than covering it. */
    unsigned toast_on_page : 1;
    unsigned glyph_component_phase : 3;
    unsigned glyph_component_remove_confirmation : 1;
    /* Same -1..1000 encoding as the voice component above. */
    unsigned glyph_component_progress_plus_one : 10;
    /* Selected PSP Settings > Network Settings slot (1..100). It is a boot
       override rather than profile data, but lives here so Options can show
       the value that the next connection will request. */
    unsigned network_profile : 7;
    unsigned network_profile_label_valid : 1;
    unsigned update_history_phase : 2;
    unsigned update_history_count : 4;
    /* The compact 0..3 pixel choice fills this word's remaining spare bits. */
    unsigned page_scrollbar_width : 2;
    int update_progress_per_mille;
    uint8_t search_engine;
    uint8_t quick_left, quick_right;
    bool has_search_url;
    BrowserColorMode color_mode;
    uint8_t page_dark : 1;
    /* Basic and Reader are mutually exclusive extracted presentations. The
       source DOM remains connected in either mode. Pack this beside the
       existing page-color bit so the fixed 1 KiB UI state does not grow. */
    uint8_t basic_mode : 1;
    /* BrowserBasicFallbackMode, in the same byte's spare bits. */
    uint8_t basic_fallback_mode : 2;
    /* The toast_kind's TilefinchTlsGuidance or TilefinchGlyphPack; the
       byte's last four spare bits. */
    uint8_t toast_payload : 4;
    /* Page-status booleans share a byte; adding a catalog entry must not
       enlarge every supervisor snapshot beyond its existing 1 KiB bound. */
    uint8_t loading : 1;
    uint8_t secure : 1;
    uint8_t can_go_back : 1;
    uint8_t can_go_forward : 1;
    uint8_t has_focus : 1;
    uint8_t focus_editable : 1;
    uint8_t custom_homepage_enabled : 1;
    uint8_t focus_label_valid : 1;
    /* Frame counters bounded below 1024 by their producers (toast_frames
       also has the timed form below). */
    uint16_t activity_frames;
    /* Bit 15 set (psp_ui_show_status_ms): the low bits are the toast's
       remaining real time in 4 ms units instead of UI frames. */
    uint16_t toast_frames;
    uint16_t loading_phase : 10;
    /* Uses a spare bit in the bounded phase counter, not another UI byte. */
    uint16_t page_activation_busy : 1;
    /* Opt-in storage policy; packed beside the bounded loading phase so an
       uncommon setting does not enlarge every composed UI snapshot. */
    uint16_t save_diagnostic_reports : 1;
    /* The current site's storage: a BrowserSiteStoragePolicy, or 3 for
       "Memory Stick this session". Then the global offer switch. */
    uint16_t site_storage_state : 2;
    uint16_t site_storage_offers : 1;
    /* Site data & storage was opened from Site information; Back returns
       there. */
    uint16_t site_storage_from_site_info : 1;
    uint8_t overlay_animation_frames;
    uint8_t toast_entry_frames;
    /* Focus-settle budget from the theme sheet; drives the focus ring only. */
    uint8_t focus_settle_frames;
    /* Every menu is bounded below 16 entries; byte indices avoid spending
       pointer-width state on persistent frontend selections. */
    uint8_t menu_selection;
    uint8_t options_selection;
    uint8_t options_group_selection;
    /* Data options and Previous versions cannot be visible together. */
    uint8_t data_options_selection;
    /* Zero, or the destructive Site Data row plus one awaiting confirmation. */
    uint8_t data_clear_confirmation;
    uint8_t tab_selection;
    uint8_t experimental_options_selection;
    /* Installed packs and the active operation retain compact masks; the
       provider's four-pack runtime limit is independent of this catalog. */
    uint16_t glyph_installed_mask : PSP_UI_GLYPH_INSTALLED_MASK_BITS;
    uint16_t glyph_operation_pack : 4;
    uint16_t glyph_options_selection : 3;
    /* Native surfaces. HOME indexes tiles then CONTINUE rows in one space;
       COLLECTIONS keeps a row selection, its first visible row, and zero or
       the row awaiting a delete confirmation plus one. */
    /* The surface an overlay returns to: PAGE, or a native surface while one
       is showing. Overlays never dismiss straight to a page the user is not
       actually looking at. */
    uint8_t base_screen;
    uint8_t home_selection;
    uint8_t collections_selection;
    uint8_t collections_first_row;
    /* Values 1..row-count are delete confirmations. The otherwise-unused
       high bit is one pre-dispatch activation-feedback frame, preserving the
       1 KiB UI-state ratchet. */
    uint8_t collections_delete_confirmation;
    /* PspUiFailureAction bits; the seventh flag is the last. */
    uint8_t failure_actions : 7;
    /* Settings > Appearance > Language & emoji > Offer language packs is
       Off (the profile's default is Ask). The byte's spare bit. */
    uint8_t glyph_offers_off : 1;
    const PspUiTabsView *tabs;
    /* Exactly one native surface is showing at a time, so their views share
       a slot the way the text-entry and find views already do. */
    union {
        const PspUiHomeView *home;
        const PspUiCollectionsView *collections;
        const PspUiOfflineAppPreview *offline_app_preview;
        const PspUiFileDownloadPreview *download_preview;
        const ZipInstallPreview *zip_install_preview;
        const PspUiPageDialogView *page_dialog;
        const struct PspImagePanel *image_panel;
        const PspUiMicrophonePromptView *microphone_prompt;
    };
    unsigned browser_ui_scale : 8;
    unsigned image_mode : 1;
    unsigned image_site : 2;
    unsigned images_manual : 1;
    unsigned outline_checked : 1;
    unsigned outline_open : 1;
    unsigned history_open : 1;
    unsigned reading_enabled : 1;
    unsigned resume_percent : 7;
    unsigned outline_selection : 8;
    unsigned custom_ca_bundle_restart : 1;
    /* Page text size and Page zoom (both at most 150%) share one word so
       the state stays within its 1 KiB bound. */
    unsigned page_font_percent : 12;
    unsigned page_zoom_percent : 12;
    unsigned feed_mode : 2;
    unsigned feed_site : 2;
    unsigned feed_count : 3;
    unsigned feed_original : 1;
    int progress_per_mille;
    uint32_t page_requests_blocked;
    /* Presentation saturates; the persisted profile keeps the 64-bit count. */
    uint32_t total_requests_blocked;
    int scroll_y;
    int maximum_scroll_y;
    int focus_x;
    int focus_y;
    int focus_width;
    int focus_height;
    /*
     * Millisecond accumulators, all clamped well below 65 s by the constants
     * that drive them (analog hold 1.5 s, scroll remainder < 1 ms of travel,
     * focus repeat 360 ms, cursor hide 2 s). Sixteen bits each keeps the
     * frontend state inside its size ratchet with room for new surfaces.
     */
    uint16_t analog_hold_ms;
    uint16_t analog_scroll_remainder;
    uint16_t focus_repeat_elapsed_ms;
    uint16_t cursor_idle_ms;
    /* One of the four direction bits, or zero. */
    uint16_t focus_repeat_direction;
    /* -1, 0 or 1. Then, in the same byte, Settings > Browsing & input >
       Heavy pages (BrowserHeavyPagesMode) and the recovery sheet titled for
       a page too heavy for the PSP. */
    int8_t analog_scroll_direction : 2;
    uint8_t heavy_pages_mode : 2;
    uint8_t failure_recovery_heavy : 1;
    uint8_t web_font_mode : 2;
    /* The bottom bar alone, shown while the bars are hidden because D-pad
       focus reached another element: its label is the only name an
       icon-only control has. It hides with the bars' own idle timer. The
       byte's last spare bit. */
    uint8_t focus_hint_visible : 1;
    /* These preferences use existing padding before the cursor coordinates. */
    uint8_t save_playback_positions : 1;
    uint8_t screen_timeout_mode : 2;
    uint8_t page_arrow_keys : 1;
    uint8_t link_hint : 1;
    uint8_t focus_link_actions : 1;
    uint8_t custom_ca_bundle : 1;
    uint8_t custom_ca_bundle_active : 1;
    int cursor_x_milli;
    int cursor_y_milli;
    char url[PSP_UI_URL_CAPACITY];
    char title[PSP_UI_TITLE_CAPACITY];
    union {
        char status[PSP_UI_STATUS_CAPACITY];
        /* Keep untrusted display text separate from the status key seen
           by actions and diagnostics. The supervisor copies this by value. */
        struct { char key[8], title[48], channel[24]; } video_details;
    };
    /* Update and Options are mutually exclusive overlays. Sharing their
       bounded label storage keeps the per-frame UI state at its 1 KiB
       ratchet instead of charging every browsing frame for an SSID. */
    union {
        /* Page-only action hint; other screens own the overlay strings.
           Check focus_label_valid and screen before accessing this member. */
        struct {
            char focus_label[64];
            uint64_t focus_navigation_generation;
            uint32_t focus_target_serial;
        };
        struct {
            char update_version[16];
            char update_status[64];
            /* The recovery screen deliberately shows only a compact
               verified note. */
            char update_notes[24];
            char update_primary_label[24];
        };
        char update_history_versions[TILEFINCH_UPDATE_HISTORY_LIMIT]
                                    [TILEFINCH_UPDATE_HISTORY_VERSION_CAPACITY];
        char network_profile_label[128];
        /* The Memory Stick offer; sizes in bytes, free space in KiB. */
        struct {
            char storage_offer_origin[80];
            uint32_t storage_offer_current;
            uint32_t storage_offer_needed;
            uint32_t storage_offer_limit;
            uint32_t storage_offer_free_kib;
            bool storage_offer_free_known;
            /* Frames left before the offer accepts an answer. */
            uint8_t storage_offer_arming;
        };
        /* The language-pack confirmation: signed package size, its
           PspUiGlyphConfirmPhase, its pack, and a failed check's
           message. */
        struct {
            uint32_t glyph_confirm_bytes;
            uint8_t glyph_confirm_phase;
            /* A status clears the toast's pack, so keep a copy. */
            uint8_t glyph_confirm_pack;
            char glyph_confirm_message[96];
        };
        /* The heavy-page offer; script source in bytes, start estimate in
           seconds. */
        struct {
            char heavy_offer_site[80];
            uint32_t heavy_offer_script_bytes;
            uint16_t heavy_offer_seconds;
            /* Frames left before the offer accepts an answer. */
            uint8_t heavy_offer_arming;
            /* The offer asks about the page's frames, not the page. */
            uint8_t heavy_offer_frame;
        };
        struct {
            char site_tls_version[16];
            char site_tls_issuer[96];
            uint32_t site_data_bytes;
            uint16_t site_cookie_count;
            uint16_t site_storage_count;
            int32_t site_tls_verify_result;
            bool site_tls_verify_result_available;
        };
    };
    /* Borrowed only while the synchronous native text-entry loop is active;
       psp_ui_clear_text_entry() runs before that stack frame can unwind. */
    union {
        const PspUiTextEntryView *text_entry;
        const PspUiFindView *find_view;
        const TilefinchDiagnosticQrView *diagnostic_qr;
        const PspUiShareQr *share_qr;
        const PspUiSiteStorageView *site_storage;
        const PageToolsView *page_tools; /* Page tools only; borrowed from engine. */
        const TilefinchSelection *selection;
        const PspContextMenu *context_menu;
    };
} PspUiState;

void psp_ui_show_failure_recovery(
    PspUiState *ui, const char *detail, uint8_t available_actions);
/* A failed load's headline and next step on the failure page and in its
   toast, for the TilefinchDiagnosticCode browser_engine_navigation_failure_code
   gives: two catalog lines, the detail "headline\nnext step". The engine's
   own sentence stays for the Diagnostic QR. */
const char *psp_ui_failure_headline(unsigned diagnostic_code);
const char *psp_ui_failure_next_step(unsigned diagnostic_code);
/* Show the same bounded recovery surface while treating available_actions as
   authoritative.  Ordinary navigation failures use the convenience wrapper
   above, which always offers Reader; a successfully fetched hydration shell
   whose bounded Reader analysis is RAW must not advertise an action that
   cannot produce content. */
void psp_ui_show_failure_recovery_actions(
    PspUiState *ui, const char *detail, uint8_t available_actions);

typedef enum {
    PSP_UI_MEDIA_ACTION_NONE = 0,
    PSP_UI_MEDIA_ACTION_PLAY_PAUSE,
    PSP_UI_MEDIA_ACTION_PREVIEW_SEEK,
    PSP_UI_MEDIA_ACTION_CANCEL_SEEK_PREVIEW,
    PSP_UI_MEDIA_ACTION_SEEK,
    PSP_UI_MEDIA_ACTION_RETRY,
    PSP_UI_MEDIA_ACTION_AUDIO_ONLY,
    PSP_UI_MEDIA_ACTION_LOWER_QUALITY,
    PSP_UI_MEDIA_ACTION_SELECT_AUDIO_TRACK,
    PSP_UI_MEDIA_ACTION_SELECT_SUBTITLE_TRACK,
    PSP_UI_MEDIA_ACTION_ROTATE,
    PSP_UI_MEDIA_ACTION_CLOSE,
    PSP_UI_MEDIA_ACTION_NEXT,
    PSP_UI_MEDIA_ACTION_PREVIOUS,
    PSP_UI_MEDIA_ACTION_AUTOMATIC_NEXT,
    PSP_UI_MEDIA_ACTION_QUEUE_SELECT,
    PSP_UI_MEDIA_ACTION_QUEUE_RETRY,
    PSP_UI_MEDIA_ACTION_SELECT_VIDEO /* track_index: PspUiMediaVideoChoice */
} PspUiMediaAction;

typedef struct {
    PspUiMediaAction action;
    uint64_t seek_time_us;
    /* AUTOMATIC_NEXT carries the desired boolean, not a relative toggle:
       busy-player coalescing must preserve the last selected value. */
    uint8_t track_index;
    bool visual_changed;
} PspUiMediaIntent;

#define PSP_UI_MEDIA_TRACK_LIMIT 6u
/* Legacy selection IDs reserve 0 for failure controls and 1 for current.
   Normal queue navigation skips both; upcoming entries begin at ID 2. */
#define PSP_UI_MEDIA_QUEUE_CONTROL_ROWS 1u
/* Bytes, and two per letter in most non-Latin scripts: two caption rows hold
   about 100 Cyrillic letters, and YouTube's longest track name is about 60. */
#define PSP_UI_MEDIA_TRACK_LABEL_CAPACITY 96u
#define PSP_UI_MEDIA_SUBTITLE_TEXT_CAPACITY 256u
#define PSP_UI_MEDIA_TRACK_MENU_WIDTH 352u
#define PSP_UI_MEDIA_TRACK_MENU_HEIGHT 176u
#define PSP_UI_MEDIA_TRACK_MENU_MAX_HEIGHT 208u
#define PSP_UI_MEDIA_AUDIO_TEXT_CAPACITY 72u

typedef struct {
    char label[PSP_UI_MEDIA_TRACK_LABEL_CAPACITY];
} PspUiMediaTrack;

/* PspUiMediaPresentation.track_menu_tab. The values are stored, hashed into
   the menu cache key and logged; the painted order is Chapters, Audio,
   Subtitles, Video, Queue (media_menu_tabs in psp_ui_media.c). */
typedef enum {
    PSP_UI_MEDIA_TAB_AUDIO = 0,
    PSP_UI_MEDIA_TAB_SUBTITLES = 1,
    PSP_UI_MEDIA_TAB_CHAPTERS = 2,
    PSP_UI_MEDIA_TAB_QUEUE = 3,
    PSP_UI_MEDIA_TAB_VIDEO = 4
} PspUiMediaTab;

/* The Video tab's rows, best first. */
typedef enum {
    PSP_UI_MEDIA_VIDEO_360P,
    PSP_UI_MEDIA_VIDEO_240P,
    PSP_UI_MEDIA_VIDEO_AUDIO_ONLY,
    PSP_UI_MEDIA_VIDEO_CHOICES
} PspUiMediaVideoChoice;

/* A hold on whoever else may draw a presentation while it is written: on the
   PSP, the loading supervisor's presentation fence (AU-05). acquire returns
   whether it was taken and release is given that answer, the same
   signatures as psp_presentation_fence_acquire/release. NULL members: no
   other reader. */
typedef struct {
    bool (*acquire)(void);
    void (*release)(bool held);
} PspUiMediaFence;

/* Player-only presentation storage is owned beside the media session rather
   than copied into every transient UI snapshot. This keeps the hot
   PspUiMediaState at its established 288-byte bound while allowing a bounded
   catalog and caption line to survive compositor snapshots safely. */
typedef struct {
    const FontFace *title_font;
    bool track_menu_open;
    uint8_t track_menu_tab; /* PspUiMediaTab */
    uint8_t track_menu_selection;
    uint8_t audio_track_count;
    uint8_t subtitle_track_count;
    uint8_t chapter_count;
    int8_t selected_audio_track;
    int8_t selected_subtitle_track;
    /* How many PspUiMediaVideoChoice values are offered, counted from the
       last: 0 (no Video tab), 2 (no 360p) or 3; and the one in use. */
    uint8_t video_choice_count;
    uint8_t selected_video;
    uint8_t subtitle_size;
    /* subtitle_text is already in display order, one row per line. */
    bool subtitle_right_to_left;
    uint8_t subtitle_background;
    bool clockwise;
    bool rotation_available;
    /* Capability remains available via Select; reserve its hint row only for
       portrait geometry or conservatively detected pillarboxed content. */
    bool rotation_suggested;
    bool rotation_hint_always;
    uint16_t rotation_probe_playback_ms;
    uint8_t rotation_probe_phase;
    uint8_t rotation_probe_matches;
    bool portrait_crop;
    PspUiMediaTrack audio_tracks[PSP_UI_MEDIA_TRACK_LIMIT];
    PspUiMediaTrack subtitle_tracks[PSP_UI_MEDIA_TRACK_LIMIT];
    /* The caption track last turned on or off, by label, for Square's
       one-press toggle; empty picks the first (preferred) track. It lives
       only as long as the player: no setting keeps it. */
    char last_subtitle_label[PSP_UI_MEDIA_TRACK_LABEL_CAPACITY];
    /* Milliseconds since this open began, saturating, for the slow-load
       note; and whether the open is a retry at 240p. */
    uint16_t resolving_elapsed_ms;
    bool lower_quality_retry;
    /* The PspUiMediaAction chosen during this open that waits for its end
       (a queue entry, a track, rotation, close), for the loading panel's
       note ("Next video after this opens"); NONE otherwise. */
    uint8_t parked_action;
    MediaChapter chapters[MEDIA_CHAPTER_LIMIT];
    char subtitle_text[PSP_UI_MEDIA_SUBTITLE_TEXT_CAPACITY];
    bool queue_active, queue_loading, queue_failed, queue_next, automatic_next;
    /* The queue is one video's own suggestions, not a playlist: the player
       keeps an ordinary video's buttons and only adds the Queue tab. */
    bool queue_suggested;
    bool queue_retry;
    bool queue_terminal;
    uint8_t queue_count;
    uint32_t queue_position;
    char queue_titles[6][128];
    char queue_error[160];
    /* The stream title in display order, and what it was prepared from;
       a right-to-left title is set against the bar's right edge. */
    char shown_title[PSP_UI_MEDIA_TITLE_CAPACITY];
    uint32_t shown_title_hash;
    uint64_t shown_title_glyphs;
    bool shown_title_right_to_left;
    /* Audio-only media (PspUiMediaState.audio_only): the station's own
       description (an ICY genre), where the audio comes from (host and
       port), and whether it arrives over plain HTTP. Author/network text,
       never catalog keys. */
    char audio_detail[PSP_UI_MEDIA_AUDIO_TEXT_CAPACITY];
    char audio_source[PSP_UI_MEDIA_AUDIO_TEXT_CAPACITY];
    bool audio_unencrypted;
    /* A copy of the player state drawn on another thread (the loading
       supervisor's) still points here. The strings and arrays above, the
       counts that index them and the rotation (clockwise with
       portrait_crop) are stored under this fence, for the store alone:
       the setters below take it themselves and prepare text outside it,
       and the owner's own stores use psp_ui_media_fence_acquire. Lowering
       a count needs none, nor does a field stored on its own (the menu's
       open/tab/selection, which the owner's input update moves, a
       selected track, Auto next, the rotation offer, the slow-load clock):
       an aligned byte or halfword store cannot tear, and a copy reads each
       once per present. psp_ui_media_bind_presentation clears it. */
    PspUiMediaFence fence;
} PspUiMediaPresentation;

typedef struct {
    uint32_t signature;
    uint32_t edram_epoch;
    bool valid;
    uint8_t selection;
    bool automatic_next;
} PspUiMediaTrackMenuCache;

/*
 * Native media controls are intentionally independent of the page chrome.
 * A decoder/backend publishes only bounded state here; neither the UI nor
 * the controller needs to know which site supplied the media.
 */
typedef struct {
    bool visible;
    bool controls_visible;
    bool resolving;
    /* Seeking uses the centre loading panel but retains the committed
       timeline underneath it. Ordinary open/prime keeps only the quiet
       footer ground until a duration and target exist. */
    bool seek_in_progress;
    bool failed;
    /*
     * The current failure cannot retry. For a quarantined firmware decoder
     * the panel names the required restart. A terminal queue selection has
     * no remaining request instead: queue_terminal suppresses that restart
     * advice and leaves Cancel. psp_ui_media_set_error clears this bit so
     * an ordinary recoverable error keeps its Retry affordance.
     */
    bool retry_unavailable;
    /* The failure is the one-time question whether a secure page's
       plain-HTTP audio stream may play: Retry reads "Play anyway" and
       answers yes, Back answers no. Blocked is a remembered no, changed in
       Site information. psp_ui_media_set_error clears both. */
    bool insecure_audio_offer;
    bool insecure_audio_blocked;
    bool audio_only_recovery_available;
    bool lower_quality_recovery_available;
    bool playing;
    bool ended;
    bool buffering;
    bool live;
    bool seek_preview_active;
    /* Authoritative capabilities projected by the media state machine. */
    bool controls_enabled;
    bool play_pause_enabled;
    bool seek_enabled;
    int8_t analog_seek_direction;
    /* Audio-only media has no picture: the player is a full-screen
       listening view whose controls never hide. Reconnecting is a live
       stream between responses (it may still play buffered audio). Both
       share the byte of padding before the next word; the state stays at
       its 288-byte bound. */
    bool audio_only : 1;
    bool reconnecting : 1;
    unsigned controls_remaining_ms;
    unsigned resolving_progress_per_mille;
    /* Presentation-only timeline state. Playback time and buffered_until_us
       remain authoritative; these bounded pixel coordinates prevent tiny
       per-frame changes from repeatedly reblending high-contrast chrome. */
    uint16_t timeline_visual_pixel;
    uint16_t buffered_visual_pixel;
    uint16_t buffered_visual_elapsed_ms;
    uint64_t current_time_us;
    uint64_t duration_us;
    uint64_t seek_preview_time_us;
    uint64_t buffered_until_us;
    PspUiMediaPresentation *presentation;
    char title[PSP_UI_MEDIA_TITLE_CAPACITY];
    char status[PSP_UI_STATUS_CAPACITY];
} PspUiMediaState;

typedef struct {
    const uint16_t *pixels;
    int width;
    int height;
    int stride;
} PspUiMediaPreview;

typedef enum {
    PSP_UI_STARTUP_SPLASH = 0,
    PSP_UI_STARTUP_HOMEPAGE
} PspUiStartupView;

/*
 * The boot entrance: the surface that becomes HOME rather than being
 * replaced by it. The whole choreography is a pure function of `frame`, so
 * the frontend simply presents whichever frame its init has reached -- a
 * fast boot skips ahead and a slow one holds, and neither needs a clock.
 *
 * Frame 0 is the mark alone. Frames 1..9 hold the static mark while startup
 * advances. Frames 10..19 glide it to HOME while the tiles rise, with the
 * CONTINUE list, status line and hint settling last.
 */
#define PSP_UI_BOOT_ENTRANCE_FRAMES 20u
#define PSP_UI_BOOT_ENTRANCE_GLIDE_FRAME 10u

typedef struct {
    unsigned frame;
    /*
     * The slow branch. When boot takes a long path the mark stays centred
     * and this one line -- the branch's own existing status string -- shows
     * beneath it in TEXT_MUTED. No other chrome, and never more than one.
     * NULL is the ordinary path.
     */
    const char *branch_status;
} PspUiBootEntranceView;

/*
 * `home` supplies the tiles that rise and the furniture that settles; it may
 * be NULL for the frames that run before a profile exists, in which case the
 * entrance draws only the canonical mark. Safe-start input and its hint belong
 * to the stable launcher, before this process exists.
 */
void psp_ui_boot_entrance_composite(
    const PspUiBootEntranceView *view, const PspUiState *home,
    uint16_t *pixels, int width, int height, int stride);

void psp_ui_init(PspUiState *ui);
/* The focused page element's label from the engine snapshot ("" for none).
   A change to another labelled element while the bars are hidden brings
   back the bottom bar alone, which hides again with the bars' idle timer;
   it never repaints the page. Returns whether the label changed. */
bool psp_ui_set_focus_label(PspUiState *ui, const char *label);
/* Numeric identity distinguishes different controls with identical labels.
   Neither identity contains a DOM pointer or private form contents. */
bool psp_ui_set_focus_target_label(PspUiState *ui, const char *label,
    uint64_t navigation_generation, uint32_t target_serial);
/* Presentation-only input during page work. Never emits a page, storage or
   settings action; false leaves ui unchanged for ordinary queued dispatch. */
bool psp_ui_update_priority(PspUiState *ui, const PspUiInput *input);
/* Native presentation does not wait for queued document input. Opening an
   overlay supersedes old page presses; they must not activate its rows. */
bool psp_ui_update_priority_with_page_queue(PspUiState *ui,
    const PspUiInput *input, uint8_t *queued_page_inputs);
bool psp_ui_page_toolbar(PspUiToolbarInputState *state, PspUiInput *input,
                         const PspUiState *ui, uint64_t now_ms);
void psp_ui_copy_portrait(const uint16_t *frame, uint16_t *panel, int stride);
bool psp_ui_filter_toolbar_input(PspUiToolbarInputState *state, PspUiInput *input,
                                bool page_eligible, uint64_t now_ms);
/* Merge only native interaction state after the worker/presentation fence. */
void psp_ui_adopt_priority(PspUiState *ui, const PspUiState *snapshot,
                           PspUiScreen original_screen, bool original_chrome_visible);
bool psp_ui_page_work_paused(const PspUiState *ui);
/*
 * The device chrome uses the already-loaded application sans face after the
 * engine becomes available.  Glyphs are retained in one bounded process-wide
 * cache so a frame never allocates per character.  Startup rendering keeps
 * using the tiny built-in face until this is installed.
 */
void psp_ui_set_chrome_fonts(
    const FontFace *regular, const FontFace *bold, unsigned scale);
/* The owner thread's Budget, charged for putting right-to-left page text
   in chrome (titles, hosts, labels) into display order. Until it is set
   such text draws as stored. Call on the thread that owns the chrome. */
void psp_ui_set_text_budget(Budget *budget);
/* Rasterize the ASCII chrome set at another scale on the owning thread;
   the scale setting's handler calls this before the next frame draws. A
   call from any other thread is ignored. */
void psp_ui_preload_chrome_scale(unsigned scale);
/* Owner-only playback warmup: small chrome, regular large controls, and the
   actual bold failure/chooser labels, not an entire unused bold alphabet. */
void psp_ui_preload_media_chrome(void);
/* What the last preload rasterized, for the validation log. */
typedef struct {
    unsigned glyphs;
    unsigned scale;
    uint64_t elapsed_us;
} PspUiChromeGlyphPreload;
PspUiChromeGlyphPreload psp_ui_chrome_glyph_preload(void);
void psp_ui_clear_chrome_font(void);
/*
 * `twelve_hour` mirrors PSP_SYSTEMPARAM_ID_INT_TIME_FORMAT: the status
 * clock renders "1:42 PM" when set and "13:42" when clear. A
 * `battery_percent` above 100 is clamped (some packs report over 100
 * transiently); an out-of-range hour, minute, or negative percentage
 * still invalidates the whole status line. `wifi_bars` is the wifi signal
 * as 0..4 filled bars, or a negative value when there is no signal to show
 * (link not READY, or a build without live networking) -- the bars are
 * then absent rather than drawn empty.
 */
void psp_ui_set_device_status(
    unsigned hour, unsigned minute, int battery_percent, bool charging,
    bool twelve_hour, int wifi_bars);
void psp_ui_set_page(PspUiState *ui, const char *title, const char *url,
                     bool secure);
void psp_ui_set_network_profile(
    PspUiState *ui, unsigned profile, const char *ssid);
/* Adopt a user-accepted destination before association/fetch begins while
   the incumbent page pixels remain on screen. */
void psp_ui_set_navigation_target(PspUiState *ui, const char *url);
void psp_ui_set_history(PspUiState *ui, bool can_go_back,
                        bool can_go_forward);
/* Ending a load (loading false) also retires its loading status. */
void psp_ui_set_loading(PspUiState *ui, bool loading,
                        int progress_per_mille);
/* A page load's status for its phase (a BrowserNavigationPhase), one form
   for every load: "CONNECTING  O CANCEL", "RECEIVING PAGE  O CANCEL",
   "RUNNING PAGE SCRIPTS  O CANCEL", "LOADING PAGE  O CANCEL". */
const char *psp_ui_loading_status_text(unsigned phase);
void psp_ui_show_video_details(PspUiState *ui, const char *title, const char *channel);
void psp_ui_show_loading_status(PspUiState *ui, unsigned phase,
                                unsigned duration_frames);
/* Follows a pending load's phase: a new phase replaces a showing loading
   status in place; with `may_show` (the caller passes it until the load's
   preview has been presented, so the status never covers a page being
   read) it also shows it again, when no toast is showing, for a phase it
   has not shown yet. Any other toast
   (the preview's reading hint, a setting's confirmation) is left alone. */
void psp_ui_follow_loading_phase(PspUiState *ui, unsigned phase,
                                 bool may_show);
/* Page script can enter fullscreen during a frame's dispatch or runtime
   advance, after that frame sampled input. The frontend adopts the state
   (page_fullscreen, Page controls) at the next input sample; call this with
   the engine's state before presenting so the page's first full-screen frame
   is composed without chrome. Only retracts: never shows chrome, and leaves
   chrome the user revealed after adoption alone. Returns true on a change. */
bool psp_ui_retract_chrome_for_page_fullscreen(PspUiState *ui,
                                               bool page_fullscreen_active);
/* Presentation-only activity, distinct from navigation loading. */
bool psp_ui_set_page_activation(PspUiState *ui, bool active);
/* End input-receipt feedback after dispatch, without dismissing a newer
   loading, error, or completion status published by the operation. */
bool psp_ui_finish_page_activation(PspUiState *ui, const char *receipt);
/* Scale a bounded 64-bit progress value onto a small UI extent without
   pulling software 64-bit division into a PSP frame. The result is clamped
   to [0, extent]; shifting both operands retains sub-pixel precision for
   ordinary media durations and multi-gigabyte downloads. */
unsigned psp_ui_ratio_extent_u64(
    uint64_t value, uint64_t total, unsigned extent);
void psp_ui_set_scroll(PspUiState *ui, int scroll_y, int maximum_scroll_y);
void psp_ui_set_page_interaction(PspUiState *ui, PspUiCursorShape cursor,
                                 unsigned scrollbar_width);
void psp_ui_set_focus(PspUiState *ui, bool visible, int x, int y,
                      int width, int height);
/* For status that a pump re-asserts every frame: shows it once, then only
   keeps it visible, so it settles instead of replaying its entry motion. */
void psp_ui_keep_status(PspUiState *ui, const char *status,
                        unsigned duration_frames);
void psp_ui_show_status(PspUiState *ui, const char *status,
                        unsigned duration_frames);
/* Retire `status` if it is the toast still showing; any other toast stands.
   For a status that announces work which has now finished: a toast's frames
   count down only in psp_ui_update, which does not run while the video
   player owns input, so without this it outlives its work. */
void psp_ui_dismiss_status(PspUiState *ui, const char *status);
/* The load preview's reading hint (BrowserProvisionalViewport.reading_hint):
   shown, and kept up, while `shown`; retired otherwise. It takes the place
   of the load's own loading status and waits behind any other toast. */
void psp_ui_set_preview_hint(PspUiState *ui, bool shown);
/* As psp_ui_show_status(), timed in real milliseconds (at most 60000) rather
   than UI frames, whose rate follows the page's presentation cadence. */
void psp_ui_show_status_ms(PspUiState *ui, const char *status,
                           unsigned duration_ms);
/* For a status that counts (e.g. seconds): while a toast whose first
   family_length characters match is showing, replace its text in place
   without replaying the entry motion. Never displaces a different status. */
void psp_ui_keep_progress_status(PspUiState *ui, const char *status,
                                 size_t family_length,
                                 unsigned duration_frames);
/* A committed page is a bot-protection wall (navigation_bot_wall): tell
   the reader "<site> blocked Tilefinch / Bot protection: this site may not
   work" instead of leaving a silent blank page. */
bool psp_ui_show_site_blocked_status(PspUiState *ui, const char *site,
                                     unsigned duration_frames);
/* Extend that notice, without replaying its entry, while it is still the
   toast on screen; false (and nothing shown) once it ran out or another
   status took its place. For a wall whose page paints nothing. */
bool psp_ui_keep_site_blocked_status(PspUiState *ui, const char *site,
                                     unsigned duration_frames);
void psp_ui_show_tls_status(
    PspUiState *ui, const char *headline,
    TilefinchTlsGuidance guidance, unsigned duration_frames);
void psp_ui_show_wifi_sign_in_status(
    PspUiState *ui, const char *headline, unsigned duration_frames);
/* The in-page language-pack offer: a three-line toast over the page, not a
   panel, so reading and scrolling continue under it. It lasts
   PSP_UI_GLYPH_OFFER_MS of real time. Once armed (PSP_UI_GLYPH_OFFER_ARMING_MS,
   so a press already meant for the page stays the page's) it takes only
   X, which opens the confirmation, and Triangle (Don't ask again). Circle
   stays Back and closes the offer on its way. Nothing the offer itself
   takes can start a download: that needs a second X on the confirmation,
   after its signed size is shown. Any other status replaces it. */
#define PSP_UI_GLYPH_OFFER_MS 12000u
#define PSP_UI_GLYPH_OFFER_ARMING_MS 600u
void psp_ui_show_glyph_offer(PspUiState *ui, uint8_t pack);
bool psp_ui_glyph_offer_visible(const PspUiState *ui);
/* The saved interface language could not load at boot because its
   catalog, or the glyph pack it needs, is missing, damaged or too old. A
   three-line toast like the language-pack offer, with the same timing and
   arming: the language's English name, what is missing, "X Open   O Back".
   Its text stays English, since the catalog is what is missing. Once
   armed, X opens Settings > Appearance > Language & emoji with Interface
   language focused on that language, so a second X starts the ordinary
   download; O closes it at once. Shown over Home or a settled page only:
   ready() is false over a menu or panel, another toast, a loading page,
   page fullscreen, gamepad capture or a Wi-Fi sign-in, and show() then
   shows nothing so the caller can retry. */
bool psp_ui_language_repair_offer_ready(const PspUiState *ui);
bool psp_ui_show_language_repair_offer(PspUiState *ui, unsigned language,
                                       bool font_pack);
/* The confirmation's state, published by the app as the signed metadata
   check runs. Ignored unless the confirmation for that pack is showing. */
void psp_ui_set_glyph_offer_size(PspUiState *ui, uint8_t pack,
                                 uint64_t bytes);
void psp_ui_set_glyph_offer_error(PspUiState *ui, uint8_t pack,
                                  const char *message);
/* The confirmation is showing, for which pack. */
bool psp_ui_glyph_offer_confirming(const PspUiState *ui, uint8_t *pack);
void psp_ui_set_update(
    PspUiState *ui, const char *version, const char *status,
    const char *notes, int progress_per_mille, const char *primary_label,
    bool primary_enabled, bool cancel_enabled);
void psp_ui_set_update_discard(PspUiState *ui, bool enabled);
void psp_ui_set_update_history(
    PspUiState *ui, const TilefinchUpdateHistorySnapshot *snapshot);
bool psp_ui_update_history_tag(
    const PspUiState *ui, size_t index, char *output, size_t capacity);
void psp_ui_set_voice_component(
    PspUiState *ui, PspUiVoiceComponentPhase phase,
    int progress_per_mille);
void psp_ui_set_glyph_component(
    PspUiState *ui, uint16_t installed_mask, uint8_t operation_pack,
    PspUiGlyphComponentPhase phase, int progress_per_mille);
void psp_ui_set_tabs(PspUiState *ui, const PspUiTabsView *tabs);
/*
 * Native surfaces. The views are borrowed and must outlive the screen; the
 * setters clamp the surface's selection to what the new view actually holds
 * so a refresh can never leave focus pointing past the end of a list.
 */
void psp_ui_set_home(PspUiState *ui, const PspUiHomeView *home);
void psp_ui_set_collections(
    PspUiState *ui, const PspUiCollectionsView *collections);
/* Capture before rebuilding an in-place view; never borrow its row text. */
uint32_t psp_ui_collections_armed_offline_id(const PspUiState *ui);
void psp_ui_refresh_collections(
    PspUiState *ui, const PspUiCollectionsView *collections, uint32_t armed_id);
void psp_ui_collection_format_bytes(PspUiCollectionsRow *row, uint64_t bytes);
void psp_ui_collection_download_progress(
    PspUiCollectionsRow *row, uint64_t received, uint64_t total);
void psp_ui_show_offline_app_preview(
    PspUiState *ui, const PspUiOfflineAppPreview *preview);
void psp_ui_show_file_download(PspUiState *ui,
                               const PspUiFileDownloadPreview *preview);
void psp_ui_show_zip_install(PspUiState *ui, const ZipInstallPreview *preview);
/* The preview behind `view` is about to be freed: a state still showing it
   (the offline-app, file-download or ZIP sheet over that very view) falls
   back to the page and forgets the pointer. Returns whether it did. For a
   copy of the UI drawn from another thread, under that thread's fence. */
bool psp_ui_release_view(PspUiState *ui, const void *view);
/* Borrowed for as long as the dialog shows; clear before the view's storage
   goes away. */
void psp_ui_show_page_dialog(PspUiState *ui, const PspUiPageDialogView *view);
/* Orders and shapes a dialog's page text before it is painted; the painter
   cannot allocate. Text needing neither, or a failed allocation, leaves the
   view pointing at the original. The storage must outlive the dialog. */
enum {
    PSP_UI_PAGE_DIALOG_SHOWN_MESSAGE_BYTES = PAGE_DIALOG_MESSAGE_BYTES * 3u / 2u + 8u,
    PSP_UI_PAGE_DIALOG_SHOWN_VALUE_BYTES = 128u
};
void psp_ui_page_dialog_prepare(
    Budget *budget, PspUiPageDialogView *view,
    char message[PSP_UI_PAGE_DIALOG_SHOWN_MESSAGE_BYTES],
    char value[PSP_UI_PAGE_DIALOG_SHOWN_VALUE_BYTES]);
void psp_ui_clear_page_dialog(PspUiState *ui);
/* Borrowed for as long as the prompt shows. */
void psp_ui_show_microphone_prompt(PspUiState *ui,
                                   const PspUiMicrophonePromptView *view);
void psp_ui_clear_microphone_prompt(PspUiState *ui);
/* The "microphone on" indicator, which psp_ui_composite draws last on every
   frame while capture is live (tilefinch_media_capture_indicator); other
   presenters (the media player) draw it the same way. */
void psp_ui_draw_microphone_indicator(uint16_t *pixels, int width,
                                      int height, int stride,
                                      bool below_chrome);
/* The same panel offered from Library > Saved (a recompile): Circle
   returns to the Library instead of Page tools. */
void psp_ui_show_offline_app_offer(
    PspUiState *ui, const PspUiOfflineAppPreview *preview);
/* Opens COLLECTIONS on a section, resetting scroll and any confirmation. */
void psp_ui_show_collections(
    PspUiState *ui, PspUiCollectionSection section);
/*
 * Classifies a navigation target as one of the three legacy
 * tilefinch.local collection URLs a pre-upgrade session may still hold
 * (/bookmarks, /history, /offline, each with an optional trailing slash).
 * Returns true and writes the matching section when it is one; leaves
 * `section` untouched and returns false otherwise. Item routes under
 * /offline (e.g. /offline/video?id=) are deliberately not matched. Pure,
 * so the navigation dispatch can decide to open COLLECTIONS instead of the
 * retired HTML generator, and host tests can exercise the mapping.
 */
bool psp_ui_legacy_collection_url(
    const char *url, PspUiCollectionSection *section);
/*
 * Classifies a navigation target as the built-in start page
 * (https://tilefinch.local/home, with an optional trailing slash).
 *
 * The engine's start-page generator was deliberately removed: nothing
 * serves that address any more, and no site adapter claims the host. Any
 * navigation site that can produce the URL -- a typed address, a restored
 * tab, a history entry, a bookmark row, a reload, a tab switch -- must
 * therefore route it to the native HOME surface instead of starting a page
 * load, which would fetch a host that does not exist and land on an error
 * page. This is the single classifier those sites share; keeping it pure
 * and here lets host tests pin the accepted spellings.
 */
bool psp_ui_native_home_url(const char *url);
/* Legacy status strings are written in capitals; toasts present them in
   sentence case. Acronyms, single-letter button names and "Wi-Fi" keep their
   capitals so "PRESS X TO SAVE URL" reads "Press X to save URL". Text that
   already contains a lowercase letter is authored casing and is untouched. */
void psp_ui_status_sentence_case(char *text);
/* True for the reserved HTTPS origin itself and every path below it.  This
 * is the final guard before the frontend considers a network navigation:
 * an internal URL which no native/generated page recognizes must fail
 * locally, never leak into DNS as a request for tilefinch.local. */
bool psp_ui_internal_url(const char *url);
void psp_ui_show_home(PspUiState *ui);
/* Hands the panel back to the page; call when a navigation is committed. */
void psp_ui_leave_native_surface(PspUiState *ui);
void psp_ui_set_text_entry(
    PspUiState *ui, const PspUiTextEntryView *view);
void psp_ui_clear_text_entry(PspUiState *ui);
void psp_ui_set_find(PspUiState *ui, const PspUiFindView *view);
void psp_ui_clear_find(PspUiState *ui);
void psp_ui_set_diagnostic_qr(
    PspUiState *ui, const TilefinchDiagnosticQrView *view);
void psp_ui_set_site_storage(PspUiState *ui,
                             const PspUiSiteStorageView *view);
/* "812 KB", "1.4 MB", "3.2 GB". */
void psp_ui_format_bytes(char *out, size_t capacity, uint64_t bytes);
/* One line of chrome text joined from pieces in reading order: catalog
   strings (already in display order), numbers with their units, versions
   and hosts, and the spaces and punctuation between them. When the
   interface language reads right to left the line starts at the right, so
   the pieces are laid from the right, each kept whole, and a piece made only
   of spaces and punctuation is turned around with its brackets mirrored;
   otherwise the pieces are concatenated. NULL pieces are skipped; the line
   is cut at a character boundary to fit capacity. Returns output. */
const char *psp_ui_join_reading_order(char *output, size_t capacity,
                                      const char *const *pieces,
                                      size_t count);
/* A site's host, "host:port" or "scheme://host[:port]" as the chrome stores
   it in a bounded field: anything after the host is dropped, and a host too
   long for capacity gives way at its start with a leading "...", never at
   its end, where the registrable domain names the site's owner. Every
   surface that names a page's site shows it this way. */
void psp_ui_host_label(const char *text, char *output, size_t capacity);
/* Opens the Memory Stick offer over the page. It ignores every button for
   PSP_UI_STORAGE_OFFER_ARMING_FRAMES: it can open in the middle of a game,
   and those presses are the game's. */
#define PSP_UI_STORAGE_OFFER_ARMING_FRAMES 30u
void psp_ui_show_storage_offer(
    PspUiState *ui, const char *origin, size_t current_bytes,
    size_t needed_bytes, size_t limit_bytes, bool free_known,
    uint64_t free_bytes);
/* Opens the heavy-page offer over the page: the site needs about
   `script_bytes` of script and `estimate_ms` to start. Like the storage
   offer it ignores buttons for PSP_UI_STORAGE_OFFER_ARMING_FRAMES. */
void psp_ui_show_heavy_offer(PspUiState *ui, const char *site,
                             size_t script_bytes, uint32_t estimate_ms);
/* The same screen for a frame on the page that holds a large script:
   `site` is the frame's, `script_bytes` the held scripts' own size. X
   answers HEAVY_FRAME_START and O HEAVY_FRAME_NOT_NOW; there is no
   Always. It shows no time: a frame's start cannot be estimated before
   its scripts arrive. */
void psp_ui_show_heavy_frame_offer(PspUiState *ui, const char *site,
                                   size_t script_bytes);
void psp_ui_show_youtube_login_offer(PspUiState *ui);
void psp_ui_dismiss_youtube_login_offer(PspUiState *ui);
/* A page-scripts status that X answers with HEAVY_STOP_SCRIPTS and O
   dismisses while it shows. */
void psp_ui_show_heavy_scripts_status(PspUiState *ui, const char *status,
                                      unsigned duration_frames);
/* The offer to load this site's page without scripts, after its scripts
   ran out of memory on the last visit; X and O answer it on the page for
   PSP_UI_SCRIPTS_OFF_OFFER_MS of real time. */
#define PSP_UI_SCRIPTS_OFF_OFFER_MS 12000u
void psp_ui_show_scripts_off_offer(PspUiState *ui);
/* The notice over a page opened in Basic view by default, after its site's
   scripts ran out of memory on an earlier visit; X answers it with
   PSP_UI_ACTION_TRY_FULL_PAGE and O dismisses it, on the page, for
   PSP_UI_BASIC_DEFAULT_NOTICE_MS of real time. */
#define PSP_UI_BASIC_DEFAULT_NOTICE_MS 12000u
void psp_ui_show_basic_default_notice(PspUiState *ui);
/* The same notice as a plain status that takes no buttons, for a later
   page of a site whose notice was already answerable this session. */
void psp_ui_show_basic_default_status(PspUiState *ui);

/* What a commit raised that its ready status must not replace. */
typedef enum {
    PSP_UI_COMMIT_NOTICE_NONE = 0,
    /* Opened in Basic view by default: the answerable notice, or the
       passive status. */
    PSP_UI_COMMIT_NOTICE_BASIC_DEFAULT,
    PSP_UI_COMMIT_NOTICE_BASIC_DEFAULT_PASSIVE
} PspUiCommitNotice;
/* The status a committed page ends with: the bot-wall notice when
   BOT_WALL_SITE names one (psp_ui_show_site_blocked_status, BOT_WALL_FRAMES),
   else the commit's own notice, else READY_STATUS for READY_FRAMES. Each
   would replace the one before, so only the first that applies is shown. */
void psp_ui_show_commit_status(PspUiState *ui, const char *ready_status,
                               unsigned ready_frames,
                               const char *bot_wall_site,
                               unsigned bot_wall_frames,
                               PspUiCommitNotice notice);
/* The recovery sheet titled for a page too heavy for the PSP. */
void psp_ui_show_heavy_recovery(PspUiState *ui, const char *detail,
                                uint8_t actions);
/* Abandon page-directed held/analog input while a candidate navigation owns
   the foreground. The cursor position is retained for the next analog move. */
void psp_ui_suspend_page_input(PspUiState *ui);
/* One frame's input while a navigation is pending. On the page screen a
   Circle press cancels the load (PSP_UI_LOAD_INPUT_CANCEL, Circle removed)
   and a lone X under the Details strip is its Play
   (PSP_UI_LOAD_INPUT_DETAILS, input kept for psp_ui_update). Otherwise an
   unsupervised load (!forwarded) loses its buttons and page input; a
   supervised one forwards them to the loading page. */
enum { PSP_UI_LOAD_INPUT_PENDING, PSP_UI_LOAD_INPUT_CANCEL, PSP_UI_LOAD_INPUT_DETAILS };
unsigned psp_ui_loading_input(PspUiState *ui, PspUiInput *input,
                              bool forwarded, bool media_visible);
/* Settle the intent of a PSP_UI_LOAD_INPUT_DETAILS press once the preview
   answered: a Play taken is consumed, and a refused one falls back to the
   ordinary rule, so an unsupervised load never hands it to the page. */
void psp_ui_finish_details_press(PspUiState *ui, PspUiIntent *intent,
                                 bool forwarded, bool played);
PspUiIntent psp_ui_update(PspUiState *ui, const PspUiInput *input);
/* Short-lived visual motion which benefits from entering the presenter
 * without a redundant pre-vblank wait.  False in the steady state, so this
 * never changes the idle-reading cadence or power policy. */
bool psp_ui_motion_pending(const PspUiState *ui);
/*
 * Returns true only when psp_ui_update() has already changed pixels which
 * are useful to publish before the action is dispatched. Page focus and
 * scroll actions change their visible state in the controller, so presenting
 * them before dispatch would publish one stale frame and then publish again.
 */
bool psp_ui_intent_has_predispatch_visual(const PspUiIntent *intent);
/*
 * True when the pre-dispatch presentation is also the final presentation
 * required for this input. Pure overlay movement/open/close changes only
 * PspUiState; settings and page actions still need a later presentation
 * after their side effects and status text have been applied.
 */
bool psp_ui_intent_predispatch_is_complete(const PspUiIntent *intent);
bool psp_ui_color_mode_is_dark(BrowserColorMode mode, unsigned local_hour);
void psp_ui_apply_page_dark_rgb565(
    uint16_t *pixels, int width, int height, int stride);
void psp_ui_composite(const PspUiState *ui, uint16_t *pixels,
                      int width, int height, int stride);
/* Opaque browser-chrome rows that psp_ui_composite() will replace in full.
   The presenter may omit those rows from its page-to-scanout base copy. */
void psp_ui_opaque_chrome_rows(
    const PspUiState *ui, unsigned *top_rows, unsigned *bottom_rows);
#if defined(TILEFINCH_PSP_VALIDATION_LOG) \
    || defined(TILEFINCH_PSP_UI_TIMING)
typedef struct {
    uint64_t focus_scroll_us;
    uint64_t chrome_us;
    uint64_t cursor_us;
    uint64_t screen_us;
    uint64_t toast_us;
    uint64_t loading_us;
    uint32_t sequence;
} PspUiCompositeTiming;

bool psp_ui_validation_last_timing(PspUiCompositeTiming *timing);
#endif
/*
 * Immediate, allocation-free startup presentation. The splash requires no
 * filesystem or engine state; the homepage view mirrors the compiled-in
 * start page closely enough that handing off to the real page does not flash
 * through an unrelated desktop-like layout.
 */
void psp_ui_startup_composite(
    PspUiStartupView view, const char *status, int progress_per_mille,
    uint16_t *pixels, int width, int height, int stride);
size_t psp_ui_state_bytes(void);
void psp_ui_media_init(PspUiMediaState *media);
void psp_ui_media_bind_presentation(
    PspUiMediaState *media, PspUiMediaPresentation *presentation);
/* The presentation's fence (PspUiMediaPresentation.fence) around a store
   the owner makes itself; release is given acquire's answer. Only the
   owner's thread writes the presentation: never call a writer from the
   thread that draws the copy. */
bool psp_ui_media_fence_acquire(const PspUiMediaState *media);
void psp_ui_media_fence_release(const PspUiMediaState *media, bool held);
void psp_ui_media_set_title_font(PspUiMediaState *media,
                                 const FontFace *font);
void psp_ui_media_set(PspUiMediaState *media, bool visible, bool playing,
                      bool ended, uint64_t current_time_us,
                      uint64_t duration_us, const char *title);
void psp_ui_media_set_resolving(PspUiMediaState *media, const char *title);
/* A later phase of the open already under way (the playback pipeline's
   creation): as psp_ui_media_set_resolving, but an open track or queue menu
   stays open on its tab and highlighted row, so a press meant for a row
   still reaches it. A fresh open uses psp_ui_media_set_resolving, which
   closes the old pipeline's menu. */
void psp_ui_media_continue_resolving(PspUiMediaState *media,
                                     const char *title);
/* Marks the player audio-only (or not) with its listening-view details:
   `detail` a station description, `source` where it comes from; either may
   be NULL or empty. Text is copied, bounded and never translated. */
void psp_ui_media_set_audio(PspUiMediaState *media, bool audio_only,
                            const char *detail, const char *source,
                            bool unencrypted, bool reconnecting);
void psp_ui_media_set_resolving_progress(
    PspUiMediaState *media, const char *status,
    unsigned progress_per_mille);
void psp_ui_media_set_error(PspUiMediaState *media, const char *message);
/*
 * As above, plus a muted second line naming the underlying cause. Both lines
 * share the bounded `status` field; `reason` is dropped when it does not fit.
 */
void psp_ui_media_set_error_reason(PspUiMediaState *media,
                                   const char *message, const char *reason);
void psp_ui_media_set_buffering(PspUiMediaState *media, bool buffering,
                                uint64_t buffered_until_us);
void psp_ui_media_apply_projection(
    PspUiMediaState *media, const PspMediaUiProjection *projection);
void psp_ui_media_set_seek_preview(PspUiMediaState *media,
                                   uint64_t target_time_us);
/* Replace a tentative scrub target with the committed seek position. The
 * marker remains at this position until decoded playback becomes
 * authoritative; decoder preparation must not expose the old clock. */
void psp_ui_media_commit_seek(PspUiMediaState *media,
                              uint64_t target_time_us);
/* A playback continuing across a pipeline rebuild (a large rewind, a retry)
 * keeps its timeline while the replacement opens: the same duration, the
 * position it resumes at, and live seek and play/pause controls. */
void psp_ui_media_set_continuation(PspUiMediaState *media,
                                   uint64_t position_us,
                                   uint64_t duration_us, bool playing);
void psp_ui_media_cancel_seek_preview(PspUiMediaState *media);
void psp_ui_media_show_controls(PspUiMediaState *media);
void psp_ui_media_set_tracks(
    PspUiMediaState *media,
    const PspUiMediaTrack *audio_tracks, size_t audio_count,
    int selected_audio,
    const PspUiMediaTrack *subtitle_tracks, size_t subtitle_count,
    int selected_subtitle);
void psp_ui_media_set_subtitle(PspUiMediaState *media, const char *text);
/* The same for text that may be right-to-left: shapes it, wraps it in the
   rows the caption box holds, and orders each row for display. Call on the
   browser thread, which owns glyph loading; painting then only reads the rows. */
/* Page text in display order for a chrome painter that draws left to right and
   must not allocate or shape: up to `rows` rows separated by '\n', each within
   maximum_width at the chrome `scale` (`font` is the fallback the painter is
   given), the last one cut with dots on the side the text ends. Run it when the
   text arrives, on the browser thread. False, leaving nothing usable in output,
   when the text needs no reordering or cannot be prepared; show it as it is. */
bool psp_ui_visual_text(Budget *budget, const char *text, int maximum_width,
                        int scale, const FontFace *font, unsigned rows,
                        char *output, size_t capacity, bool *right_to_left);
/* The title to hand psp_ui_media_set: `source` itself for ordinary text, or the
   presentation's prepared copy for right-to-left text. Called every frame, it
   hashes the title and only prepares it again when the title or the attached
   language packs have changed. */
const char *psp_ui_media_shown_title(PspUiMediaState *media, Budget *budget,
                                     const char *source);
/* Rewrites a menu row's text (a track label, chapter or queue title) in display
   order, once, when it is set. Up to 128 bytes of capacity. A row that reads
   right to left starts with U+200F (RIGHT-TO-LEFT MARK), which the painter
   takes off; the row is cut to its width when drawn, not here, so a language
   pack attached later fits it again. */
void psp_ui_media_prepare_row_text(PspUiMediaState *media, Budget *budget,
                                   char *text, size_t capacity);
void psp_ui_media_set_subtitle_bidi(PspUiMediaState *media, Budget *budget,
                                    const char *text);
/* The open in progress, or the next one, retries at 240p: its loading
   status reads "Retrying at 240p" until it plays or fails. */
void psp_ui_media_note_lower_quality_retry(PspUiMediaState *media);
void psp_ui_media_set_chapters(PspUiMediaState *media,
                               const MediaChapter *chapters, size_t count);
void psp_ui_media_set_subtitle_style(
    PspUiMediaState *media, BrowserSubtitleSize size,
    BrowserSubtitleBackground background);
void psp_ui_media_tick(PspUiMediaState *media, unsigned elapsed_ms);
PspUiMediaIntent psp_ui_media_update(PspUiMediaState *media,
                                     const PspUiInput *input);
/* psp_ui_media_update for a copy of the player state drawn on another
   thread (the loading supervisor's), whose presentation the owner keeps
   writing: the copy never writes the presentation it borrows. A press that
   would change it (the track menu, Auto next, the caption toggle's memory,
   the lower-quality note) first moves the copy onto `own`, a private copy
   of the presentation, where it stays: *detached says so, and the owner is
   to apply that press and every later one itself (PspUiMediaPressQueue).
   A fresh copy of the owner's state borrows its presentation again. Call
   it where the owner's writers cannot run (under the presentation fence). */
PspUiMediaIntent psp_ui_media_update_detached(
    PspUiMediaState *media, PspUiMediaPresentation *own,
    const PspUiInput *input, bool *detached);
/* The presses a detached copy took, for the owner to apply in order: each
   is one 16 ms update with the stick centred, as the copy took it. Full
   means the copy must not take another press either. */
#define PSP_UI_MEDIA_PRESS_LIMIT 16u
typedef struct {
    uint32_t pressed[PSP_UI_MEDIA_PRESS_LIMIT];
    uint8_t count;
} PspUiMediaPressQueue;
bool psp_ui_media_press_queue_push(PspUiMediaPressQueue *queue,
                                   uint32_t pressed);
/* Actions that only move the timeline (preview, seek, cancel a preview,
   play/pause): the session can take them as a target while an open still
   runs. The others (queue, track, rotation, close and retry commands)
   wait for the open's end. */
bool psp_ui_media_timeline_action(PspUiMediaAction action);
/* The owner's mailbox for the presses of one media open: the newest
   timeline action, handed to the session at each refresh of the copy, and
   the newest other action, which waits for the scope's end. Kept apart so
   a timeline press after a command (Right after choosing a track) cannot
   replace the waiting command. */
typedef struct {
    PspUiMediaIntent timeline;
    PspUiMediaIntent command;
} PspUiMediaMailbox;
/* Applies the queued presses to the owner's state, oldest first, and
   empties the queue. Each press's action joins its slot of the mailbox,
   newest of each kind, so a command also survives a timeline press after
   it inside the same batch. */
void psp_ui_media_press_queue_settle(PspUiMediaPressQueue *queue,
                                     PspUiMediaState *owner,
                                     PspUiMediaMailbox *mailbox);
/* One press the loading supervisor takes for its player copy: the copy
   shows it at once (psp_ui_media_update_detached) and the press is queued,
   whether or not it detached the copy. The owner derives the press's state
   and action only by applying the queue, and its own loop takes no edges
   meanwhile (psp_input_loop_edges), so each press reaches the owner's
   player exactly once and the refreshed copy keeps what it showed. False,
   with nothing changed, when the queue is full. The intent returned is the
   copy's, for its feedback only: its action is the owner's to derive. */
bool psp_ui_media_supervisor_press(
    PspUiMediaState *copy, PspUiMediaPresentation *own,
    PspUiMediaPressQueue *queue, uint32_t pressed,
    PspUiMediaIntent *intent);
/* The loading panel's note for a command waiting on the open
   (PspUiMediaPresentation.parked_action), or NULL for none (no action, or
   a timeline action, which the open takes at once). A press that parks a
   command sets it on the supervisor's copy at once and on the owner's
   player when the press reaches it; psp_ui_media_clear_parked() retires
   it when the command is handed over, and a fresh open starts without
   one. */
const char *psp_ui_media_parked_note(PspUiMediaAction action);
void psp_ui_media_clear_parked(PspUiMediaState *media);
/* True only when psp_ui_media_update() has already changed pixels worth
 * publishing before the session consumes the intent. */
bool psp_ui_media_intent_has_predispatch_visual(
    const PspUiMediaIntent *intent);
PspUiMediaIntent psp_ui_media_activate_at(PspUiMediaState *media,
                                          int x, int y,
                                          int width, int height);
void psp_ui_media_composite(const PspUiMediaState *media, uint16_t *pixels,
                            int width, int height, int stride);
void psp_ui_media_composite_with_preview(
    const PspUiMediaState *media, const PspUiMediaPreview *preview,
    uint16_t *pixels, int width, int height, int stride);
/* Shared implementation behind the full and retained layer views. Kept as
   a named symbol so the PSP gate ratchets the real per-frame compositor rather
   than either tiny public dispatcher. Omit the title only when the 8888
   bridge supplies its exact retained opaque raster. */
void psp_ui_media_composite_layers(
    const PspUiMediaState *media, const PspUiMediaPreview *preview,
    uint16_t *pixels, int width, int height, int stride,
    bool include_track_menu, bool include_title);
/* Internal layer seams used by the 8888 bridge's retained, opaque track-menu
   raster. Ordinary callers should use the complete compositor above. */
void psp_ui_media_composite_without_track_menu(
    const PspUiMediaState *media, const PspUiMediaPreview *preview,
    uint16_t *pixels, int width, int height, int stride);
unsigned psp_ui_media_track_menu_height(const PspUiMediaState *media);
/* Zero while refused/off-owner glyphs still require an ordinary repaint. */
uint32_t psp_ui_media_raster_generation(void);
/* Changes whenever retained chrome glyphs are replaced (faces rebound or a
   glyph-pack change), so it keys every retained chrome raster. Never 0. */
uint32_t psp_ui_chrome_font_epoch(void);
void psp_ui_media_raster_track_menu(
    const PspUiMediaState *media, uint16_t *pixels,
    int width, int height, int stride);
/* Update focus/footer in an otherwise unchanged retained Queue raster.
   False requires a full repaint, including glyph-recovery cases. */
bool psp_ui_media_raster_menu_update(const PspUiMediaState *media,
    unsigned old_selection, bool old_automatic_next,
    uint16_t *pixels, int width, int height, int stride);
bool psp_ui_media_raster_queue_update(const PspUiMediaState *media,
    unsigned old_selection, bool old_automatic_next,
    uint16_t *pixels, int width, int height, int stride);

/*
 * The exact rectangles psp_ui_media_composite_with_preview may touch. They
 * are half-open, clipped, disjoint, and carry whether untouched pixels inside
 * the rectangle must be imported as the rounded shape's blend backdrop.
 * Opaque title/control bars can begin from cleared scratch instead, avoiding
 * any decoded-video RGB565 round trip. The bounded sweep in psp_ui_media.c unions
 * overlaps without widening them to an enclosing rectangle.
 */
typedef struct {
    int left;
    int top;
    int right;
    int bottom;
    bool needs_backdrop;
} PspUiOverlayRegion;

#define PSP_UI_MEDIA_OVERLAY_REGION_LIMIT 16u

size_t psp_ui_media_overlay_regions(
    const PspUiMediaState *media, const PspUiMediaPreview *preview,
    int width, int height, PspUiOverlayRegion *regions, size_t capacity);
size_t psp_ui_media_overlay_regions_without_track_menu(
    const PspUiMediaState *media, const PspUiMediaPreview *preview,
    int width, int height, PspUiOverlayRegion *regions, size_t capacity);

/* Repaint only the opaque scrubber/legend band. This is used by the
 * cooperative seek supervisor while the last complete video frame remains
 * frozen on the 32-bit scanout surface. */
void psp_ui_media_composite_controls(
    const PspUiMediaState *media, uint16_t *pixels,
    int width, int height, int stride);
/* Cooperative 565 scanout refresh. Pixels initially contain the last latched
   surface; a fresh open owns a loading stage, while a seek retains its picture. */
void psp_ui_media_composite_supervisor_565(
    const PspUiMediaState *media, uint16_t *pixels,
    int width, int height, int stride);

/* True whenever the media compositor will modify the decoded picture. The
   presenter uses this exact predicate to decide whether a scanout buffer may
   retain a clean-picture identity across frames. */
bool psp_ui_media_overlay_paints(const PspUiMediaState *media);

/*
 * Composite the same overlay over a 32-bit video buffer, using `scratch` --
 * a 16-bit surface of the same stride and height -- as the working surface.
 * Only the rectangles psp_ui_media_overlay_regions reports are copied in
 * either direction; the picture keeps the decoder's own bytes. See
 * src/psp_ui_media_8888.c for the channel mapping and where it was measured.
 */
void psp_ui_media_composite_8888(
    const PspUiMediaState *media, const PspUiMediaPreview *preview,
    uint32_t *pixels, int width, int height, int stride,
    uint16_t *scratch);

/* Optional device accelerator for opaque UI rasters. Retained menus set
 * `source_changed` only when their cache was rebuilt; moving full-width bars
 * set it every time. A physical-memory consumer must honor that writeback.
 * The callback must finish writing `destination` before returning true. */
typedef bool (*PspUiMediaTrackMenuBlit)(
    void *context, const uint16_t *source, int source_width,
    int source_height, int source_stride, bool source_changed,
    uint32_t *destination, int destination_stride, int left, int top);

void psp_ui_media_composite_8888_cached(
    const PspUiMediaState *media, const PspUiMediaPreview *preview,
    uint32_t *pixels, int width, int height, int stride,
    uint16_t *scratch, uint16_t *menu_pixels, size_t menu_pixel_capacity,
    uint32_t edram_epoch, PspUiMediaTrackMenuCache *menu_cache,
    PspUiMediaTrackMenuBlit menu_blit, void *menu_blit_context);

/* Feedback may reuse a completed landscape scanout for one menu transition.
 * Zero refuses reuse; a shrinking/closed chooser needs fresh video beneath it. */
uint32_t psp_ui_media_menu_feedback_key(const PspUiMediaState *media);
bool psp_ui_media_menu_feedback_reuse(uint32_t previous, uint32_t current);

void psp_ui_media_composite_controls_8888(
    const PspUiMediaState *media, uint32_t *pixels,
    int width, int height, int stride, uint16_t *scratch);

size_t psp_ui_media_state_bytes(void);

#endif

/* Plain values shared by the engine and frontends; no DOM, script or
   rendering handles. Site preferences and navigation state stay bounded. */
#ifndef TILEFINCH_RUNTIME_TYPES_H
#define TILEFINCH_RUNTIME_TYPES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
    DOCUMENT_GLYPH_SCRIPT_HAN = 1u << 0,
    DOCUMENT_GLYPH_SCRIPT_JAPANESE = 1u << 1,
    DOCUMENT_GLYPH_SCRIPT_KOREAN = 1u << 2,
    DOCUMENT_GLYPH_SCRIPT_CYRILLIC = 1u << 3,
    DOCUMENT_GLYPH_SCRIPT_LATIN_EXTENDED = 1u << 4,
    DOCUMENT_GLYPH_SCRIPT_ARABIC = 1u << 5,
    DOCUMENT_GLYPH_SCRIPT_HEBREW = 1u << 6,
    DOCUMENT_GLYPH_SCRIPT_DEVANAGARI = 1u << 7,
    DOCUMENT_GLYPH_SCRIPT_BENGALI_ASSAMESE = 1u << 8
} DocumentGlyphScript;

#define DOCUMENT_GLYPH_SCRIPT_KINDS 9u
#define DOCUMENT_GLYPH_CENSUS_SAMPLES 4u
/* A script is in meaningful use when the visible text holds at least this
   many of its codepoints and at least one per DOCUMENT_GLYPH_OFFER_SHARE
   visible-text bytes. The share keeps a long article's language-picker list
   ("Русский", "العربية") from counting as the page's own script. */
#define DOCUMENT_GLYPH_OFFER_MINIMUM 32u
#define DOCUMENT_GLYPH_OFFER_SHARE 20u

/* Collected by the parser's existing visible-text statistics pass; no extra
   DOM walk and no font or storage access. `samples[i]` holds the page's
   codepoints of script bit i at its 1st, 4th, 16th and 64th occurrence
   (zero where the page had fewer), so a consumer can test real page
   characters against the active faces: the embedded fonts carry Latin
   Extended-A/B but not Latin Extended Additional, for example. */
typedef struct DocumentGlyphCensus {
    uint16_t offer_mask;
    uint32_t samples[DOCUMENT_GLYPH_SCRIPT_KINDS]
                    [DOCUMENT_GLYPH_CENSUS_SAMPLES];
} DocumentGlyphCensus;

typedef enum {
    READER_PAGE_RAW = 0,
    READER_PAGE_ARTICLE,
    READER_PAGE_LISTING,
    READER_PAGE_WATCH,
    /* A bounded, action-preserving extraction of the complete visible body.
       Unlike Reader's article/listing classifier, Basic view may retain
       explicitly authored GET/search forms. */
    READER_PAGE_BASIC
} ReaderPageKind;

typedef struct {
    ReaderPageKind kind;
    uint32_t visited_nodes;
    uint32_t visible_text_bytes;
    uint32_t extracted_bytes;
    uint16_t listing_entries;
    uint16_t extracted_nodes;
    uint16_t retained_forms;
    /* Basic only: visible form controls (inputs other than hidden ones,
       selects and text areas) the view leaves out, such as those of a POST
       form or of one whose action Basic view cannot keep. */
    uint16_t dropped_controls;
    uint16_t mapped_anchors;
    bool high_confidence;
    bool prepared;
    bool bounded_out;
    bool extraction_truncated;
    /* browser_engine_prepare_basic_view stopped the page's scripts to
       make room for this view (its reclaim); never stored. */
    bool scripts_stopped;
    /* Basic kept only a little text and no form after script failure. */
    bool script_shell;
} ReaderDocumentAnalysis;

typedef struct {
    size_t font_staging_bytes;
    size_t javascript_bytes;
    size_t session_cache_bytes;
    size_t render_cache_bytes;
    size_t total_bytes;
} BrowserOptionalMemoryReclaim;

typedef enum {
    BROWSER_READING_NORMAL, BROWSER_READING_BASIC, BROWSER_READING_READER
} BrowserReadingMode;
typedef struct {
    BrowserReadingMode mode;
    const char *url; /* borrowed for this call */
    unsigned font_percent, normal_zoom;
    bool serif, cosmetic, hide_cookie_banner;
} BrowserReadingStyle;

typedef enum {
    BROWSER_BLANK_READER_RECOVERY_NONE = 0,
    BROWSER_BLANK_READER_RECOVERY_AVAILABLE,
    BROWSER_BLANK_READER_RECOVERY_UNAVAILABLE,
    /* A live author task can still reveal the page. Frontends should keep
       the committed raw page and retry after the next ordinary runtime turn. */
    BROWSER_BLANK_READER_RECOVERY_DEFERRED
} BrowserBlankReaderRecovery;

typedef enum {
    BROWSER_BASIC_VIEW_RECOVERY_NONE = 0,
    BROWSER_BASIC_VIEW_RECOVERY_AVAILABLE,
    BROWSER_BASIC_VIEW_RECOVERY_UNAVAILABLE,
    BROWSER_BASIC_VIEW_RECOVERY_DEFERRED
} BrowserBasicViewRecovery;

typedef enum {
    SCRIPT_HEAVY_CLASS_NONE = 0,
    SCRIPT_HEAVY_CLASS_CONTENT,
    SCRIPT_HEAVY_CLASS_SHELL,
    SCRIPT_HEAVY_CLASS_OVER
} ScriptHeavyClass;

typedef enum {
    SCRIPT_HEAVY_POLICY_RUN = 0,
    SCRIPT_HEAVY_POLICY_ASK,
    SCRIPT_HEAVY_POLICY_REFUSE
} ScriptHeavyPolicy;

/* An embedder's per-site policy: the answer for a realm whose top-level
   page is `url`. */
typedef ScriptHeavyPolicy (*ScriptHeavyPolicyResolver)(void *opaque,
                                                       const char *url);

typedef struct {
    ScriptHeavyClass page_class;
    /* Big dynamic scripts are waiting for script_runtime_answer_heavy(). */
    bool waiting;
    /* The user (or policy) has answered for this page. */
    bool answered;
    bool allowed;
    /* Author script source this page has compiled or is holding, and the
       part restored from cached bytecode (RAM tables or, of that, the
       Memory Stick tier) instead of compiled. */
    size_t script_bytes;
    size_t restored_bytes;
    size_t disk_restored_bytes;
    size_t waiting_bytes;
    size_t waiting_scripts;
    size_t refused_scripts;
    /* Scripts refused as too large for the page (at least these bytes). */
    size_t oversized_scripts;
    size_t oversized_bytes;
    size_t largest_unit_bytes;
    /* Estimated time to start the page's scripts (run plus waiting), and the
       waiting scripts alone. Compact views use the compact-device baseline
       (~10 s/MiB); desktop library views scale for host CPU speed (~1 s/MiB). */
    uint32_t estimate_ms;
    uint32_t waiting_ms;
    /* Planned heap growth for the waiting scripts, and the heap the realm
       can still reach. */
    size_t memory_needed;
    size_t memory_free;
    /* Times this page's scripts were refused memory: allocations the heap
       refused (outside compiles abandoned with the realm intact), scripts
       the loader skipped or did not compile for lack of memory, dynamic
       scripts whose response did not fit, and lazy factory compiles the
       heap could not admit. Zero while everything the page asked for fit,
       however little is left. */
    size_t memory_refusals;
    size_t visible_text_bytes;
} ScriptHeavyState;

typedef struct {
    size_t waiting_scripts;
    size_t waiting_bytes;
    size_t refused_scripts;
    /* Frames keeping their response for the frame answer, and its bytes
       (NAVIGATION_HEAVY_FRAME_KEEP_BYTES bounds each). */
    size_t kept_responses;
    size_t kept_bytes;
    /* The frame question is open: the ASK policy, not yet answered. */
    bool asks;
    char url[2048];
} NavigationHeavyFrames;

typedef enum {
    BROWSER_BASIC_DEFAULT_NONE = 0,
    /* The site's page ran out of script memory on an earlier visit. */
    BROWSER_BASIC_DEFAULT_SCRIPT_MEMORY
} BrowserBasicDefaultReason;

typedef enum {
    BROWSER_BASIC_DEFAULT_IDLE = 0,
    /* "Try full page" was chosen; the load for `url` has not started. */
    BROWSER_BASIC_DEFAULT_FULL_REQUESTED,
    /* A load opened in Basic view by default is in flight. */
    BROWSER_BASIC_DEFAULT_BASIC_LOADING,
    /* The full page's load ("Try full page") is in flight. */
    BROWSER_BASIC_DEFAULT_FULL_LOADING
} BrowserBasicDefaultPhase;

/* Sites whose pages load in full, and sites whose notice was answerable,
   this session. */
#define BROWSER_BASIC_DEFAULT_FULL_SITE_LIMIT 8u

typedef struct {
    BrowserBasicDefaultPhase phase;
    BrowserBasicDefaultReason reason;
    /* The address the phase is for; after a Basic commit, the requested
       address until the commit is presented or kept in full. */
    char url[2048];
    /* The entry presented in Basic view by default (Page tools' Try full
       page belongs to it), cleared by the next commit. */
    uint64_t presented_document_id;
    uint8_t full_site_count;
    uint8_t noticed_site_count;
    char full_sites[BROWSER_BASIC_DEFAULT_FULL_SITE_LIMIT]
                   [128];
    char noticed_sites[BROWSER_BASIC_DEFAULT_FULL_SITE_LIMIT]
                      [128];
} BrowserBasicDefault;

#endif

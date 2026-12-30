#ifndef TILEFINCH_RUNTIME_SERVICES_H
#define TILEFINCH_RUNTIME_SERVICES_H

#include "tilefinch/embed.h"
#include "tilefinch/gamepad.h"
#include "tilefinch/preferences.h"
#include "tilefinch/runtime_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* For hosts running their own frame loop. Keep the callback quota small
   and do not run author code during navigation or memory reclamation. */
bool tilefinch_view_run_scripts(TilefinchView *, unsigned elapsed_ms, size_t callbacks,
                                bool *layout_changed);
bool tilefinch_view_set_javascript(TilefinchView *, bool enabled);
bool tilefinch_view_has_page(const TilefinchView *);
/* Store the target zoom during a load or before the first page. On a
   committed document, apply transactionally and report a changed surface. */
bool tilefinch_view_update_zoom(TilefinchView *, unsigned percent, bool *changed);
/* Read-only load metadata, borrowed until the next view mutation. No
   transport, session or document handles escape the view. */
typedef struct {
    long http_status, transport_code, tls_verify_result;
    bool tls_verify_result_available, tls_verification_failed;
    bool transport_timed_out, tls12_compatibility_retry;
    const char *tls_version, *tls_peer_issuer, *server, *cf_mitigated, *error;
    size_t images_loaded, images_discovered;
    uint64_t full_relayouts, fast_relayouts;
    size_t bytes_received, chunks_received, peak_buffered_bytes;
    bool cancelled, truncated;
} TilefinchLoadReport;
bool tilefinch_view_load_report(const TilefinchView *, TilefinchLoadReport *);
typedef struct { char site[64]; bool paints_nothing; } TilefinchBlockNotice;
bool tilefinch_view_block_notice(const TilefinchView *, TilefinchBlockNotice *);
typedef struct { size_t attempts, relayouts; } TilefinchActivationStamp;
/* A handler can run but decline the action. Only unresolved targets
   (no new attempt) should transfer focus to the next live control. */
TilefinchActivationStamp tilefinch_view_activation_stamp(TilefinchView *);
bool tilefinch_view_refocus(TilefinchView *);
bool tilefinch_view_begin_policy(TilefinchView *, BrowserBasicDefault *,
                                 const char *url, const char *method);
void tilefinch_view_abandon_policy(TilefinchView *, BrowserBasicDefault *);
bool tilefinch_view_stop_scripts(TilefinchView *);
typedef enum {
    TILEFINCH_SCRIPT_RESCUED, TILEFINCH_SCRIPT_MEMORY_STOP,
    TILEFINCH_SCRIPT_RECOVERY_DUE, TILEFINCH_SCRIPT_TAKE_RETIRED,
    TILEFINCH_SCRIPT_TAKE_MEDIA_STOP
} TilefinchScriptEvent;
/* TAKE flags consume the notice; the others describe the live document. */
bool tilefinch_view_script_event(TilefinchView *, TilefinchScriptEvent);
void tilefinch_view_script_policy(TilefinchView *, ScriptHeavyPolicy,
                                   ScriptHeavyPolicyResolver resolver, void *user);
bool tilefinch_view_script_cost(TilefinchView *, ScriptHeavyState *, NavigationHeavyFrames *);
/* Drop a stale answer if the page changed while the host was asking.
   The prompt ID is single use, and binds both the view and the recipient. */
uint64_t tilefinch_view_script_prompt(TilefinchView *, bool frames);
bool tilefinch_view_answer_scripts(TilefinchView *, uint64_t id, bool frames, bool allow);

typedef bool (*TilefinchReadingResolver)(const char *url, BrowserReadingStyle *, void *user);
/* Called during history restoration, before display. The callback only
   supplies preferences; it must not call into the view. NULL resets it. */
void tilefinch_view_reading_resolver(TilefinchView *, TilefinchReadingResolver, void *);
typedef enum {
    TILEFINCH_STYLE_STAGE, TILEFINCH_STYLE_RELAYOUT, TILEFINCH_STYLE_ACTIVATE
} TilefinchStyleAction;
void tilefinch_view_set_reader_candidate(TilefinchView *, bool enabled);
/* STAGE with NULL clears the user sheet without allocating (failure recovery). */
bool tilefinch_view_reading_style(TilefinchView *, TilefinchStyleAction,
                                  const BrowserReadingStyle *, ReaderDocumentAnalysis *);
typedef enum {
    TILEFINCH_READING_INSPECT, TILEFINCH_READING_ANALYZE,
    TILEFINCH_READING_PREPARE, TILEFINCH_BASIC_PREPARE
} TilefinchReadingAction;
bool tilefinch_view_reading_analysis(TilefinchView *, TilefinchReadingAction,
                                     ReaderDocumentAnalysis *);
BrowserBasicViewRecovery tilefinch_view_recover_basic(TilefinchView *, ReaderDocumentAnalysis *);
BrowserBlankReaderRecovery tilefinch_view_recover_reader(TilefinchView *, ReaderDocumentAnalysis *);

/* Run at most one bounded phase per pump. The view owns the job; the host
   need only supply a target remaining budget and schedule work. */
typedef struct {
    BrowserOptionalMemoryReclaim reclaimed;
    size_t target;
    unsigned phase;
} TilefinchReclaimProgress;
bool tilefinch_view_prepare_reclaim(TilefinchView *, size_t target);
bool tilefinch_view_reclaim_pending(const TilefinchView *);
bool tilefinch_view_pump_reclaim(TilefinchView *, TilefinchReclaimProgress *);
bool tilefinch_view_reclaim_now(TilefinchView *, BrowserOptionalMemoryReclaim *);
void tilefinch_view_reap_workers(TilefinchView *);


bool tilefinch_view_web_fonts(TilefinchView *, WebFontMode, WebFontMode *effective);

/* Borrowed until the next font load or navigation; no access to engine
   configuration, ownership or font caches is needed to refresh chrome. */
struct FontFace;
/* The same script mask for text outside the document, such as subtitles. */
uint16_t tilefinch_text_glyph_scripts(const char *text, size_t length);
typedef struct {
    const struct FontFace *regular, *bold;
} TilefinchChromeFonts;
typedef enum {
    TILEFINCH_FONT_HOME, TILEFINCH_FONT_READY, TILEFINCH_FONT_PUMP,
    TILEFINCH_FONT_NAVIGATION
} TilefinchFontStep;
bool tilefinch_view_prepare_fonts(TilefinchView *, TilefinchFontStep, const char *url);
TilefinchChromeFonts tilefinch_view_chrome_fonts(TilefinchView *, bool metric_bold);
uint16_t tilefinch_view_glyph_scripts(TilefinchView *, const struct DocumentGlyphCensus **);
typedef enum {
    TILEFINCH_GLYPH_ATTACH, TILEFINCH_GLYPH_PAYLOAD, TILEFINCH_GLYPH_TAKE_REPAINT
} TilefinchGlyphEvent;
bool tilefinch_view_glyph_update(TilefinchView *, TilefinchGlyphEvent);

/* A host suspending a page retires idle work and presentation devices
   together. A temporarily hidden page retains those devices. */
typedef enum {
    TILEFINCH_PAGE_VISIBLE, TILEFINCH_PAGE_HIDDEN, TILEFINCH_PAGE_SUSPEND
} TilefinchPageVisibility;
bool tilefinch_view_visibility(TilefinchView *, TilefinchPageVisibility);
bool tilefinch_view_gamepad_available(TilefinchView *);
bool tilefinch_view_take_controls_notice(TilefinchView *);
bool tilefinch_view_page_controls_requested(const TilefinchView *);
bool tilefinch_view_publish_gamepad(TilefinchView *, const TilefinchGamepadState *);
bool tilefinch_view_fullscreen(TilefinchView *);
bool tilefinch_view_leave_fullscreen(TilefinchView *);
bool tilefinch_view_frame_delay(TilefinchView *, unsigned *delay_ms);
bool tilefinch_view_pump_images(TilefinchView *, bool *changed);

/* Owner-thread cooperation points. These operate only on the incumbent
   document. They never dispatch author code or commit a new navigation. */
typedef struct { int x, y, width, height; } TilefinchFocusRect;
bool tilefinch_view_visible_focus(TilefinchView *, TilefinchFocusRect *);
typedef enum {
    TILEFINCH_COMPLETION_RUNNING, TILEFINCH_COMPLETION_PENDING,
    TILEFINCH_COMPLETION_SCROLL, TILEFINCH_COMPLETION_RASTER, TILEFINCH_PRESS_PREVIEW
} TilefinchCompletionStep;
/* value: page direction for SCROLL, show-progress flag for RASTER,
   signed queued pages for PRESS_PREVIEW, ignored for queries. */
bool tilefinch_view_completion(TilefinchView *, TilefinchCompletionStep, int value);
bool tilefinch_view_materialize_canvas(TilefinchView *);

#ifdef __cplusplus
}
#endif
#endif

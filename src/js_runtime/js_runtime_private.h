/* The JS runtime: one QuickJS realm per document, its native bridge to
   the DOM, and the script_runtime_* API (tilefinch/js_runtime.h).

   src/js_runtime.c            realm creation; includes bridge_state.inc
                               (the bridge's style and layout reads,
                               script element state, the script quota,
                               deterministic replay) and
                               destruction_runners.inc (teardown and the
                               run-document helpers)
   src/js_runtime/
     js_runtime_bootstrap.c    the embedded bootstrap, lazy bootstrap
                               features, worker realms and platform
                               interface marking
     js_runtime_host.c         host primitives, the native tables and
                               js_runtime_install_globals()
     js_runtime_data.c         encoding, Web Crypto, compression, OPFS,
                               SRI, base64 and matchMedia natives
     js_runtime_evaluation.c   script compilation and evaluation, the
                               watchdog and the sampling profiler
     js_runtime_event_loop.c   job checkpoints and host calls; includes
                               dynamic_scripts.inc
     js_runtime_loop.c         timers and script_runtime_advance();
                               includes image_preloads.inc
     js_runtime_dispatch.c     event dispatch and the state it hands back;
                               includes result_snapshot.inc
     js_runtime_heap.c         heap limits, GC pacing and the memory
                               census; includes heavy_pages.inc and
                               document_evaluation.inc
     js_runtime_surface.c      native legacy Web surface: legacy_surface,
                               reflected_attributes, live_node_list and
                               page_dialogs (.inc)
     js_runtime_audio_slots.c  native Web Audio slots
     js_runtime_probes.c       validation builds only: the bodies of the
                               runtime's probes (src/tf_probe.h); the
                               advance's are in js_runtime_loop_probes.inc

   Private to these files: nothing outside the owner includes this
   header. What neighbouring subsystems (DOM bindings, CORS, canvas,
   WebGL, the module loader) and tests share with the runtime stays in
   src/js_runtime_internal.h. */
#ifndef TILEFINCH_JS_RUNTIME_PRIVATE_H
#define TILEFINCH_JS_RUNTIME_PRIVATE_H

#include "tilefinch/js_runtime.h"
#include "tilefinch/budget_quickjs.h"
#include "tilefinch/content_blocker.h"
#include "tilefinch/fetch.h"
#include "tilefinch/media_discovery.h"
#include "tilefinch/media_mp3.h"
#include "tilefinch/request_context.h"
#include "tilefinch/resource_integrity.h"
#include "tilefinch/script_admission.h"
#include "tilefinch/script_lazy.h"
#include "tilefinch/style.h"
#include "tilefinch/platform.h"
#include "tilefinch/public_suffix.h"
#include "tilefinch/sha256.h"
#include "tilefinch/web_crypto.h"
#include "tilefinch/text_encoding.h"
#include "tilefinch/url.h"
#include "tilefinch/site_identity.h"
#include "tilefinch/user_agent.h"
#include "tilefinch/work_ledger.h"
#include "tilefinch/script_split.h"
#include "tilefinch/script_census.h"
#include "tilefinch/selector_syntax.h"
#include "tilefinch/text_encoding.h"

#include "js_runtime_internal.h"
#include "style_animations.h"
#include "tilefinch_compiler.h"
#if defined(TILEFINCH_JSMEM_CENSUS)
#include <stdarg.h>
#if defined(__PSP__)
#include "tilefinch/psp_log.h"
#endif
#endif
#include "js_source_store.h"
#include "image_decode_internal.h"
#include "data_url.h"
#include "tilefinch/image_retarget.h"

#include <stdio.h>
#include <ctype.h>
#include <limits.h>
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <errno.h>
#include <zlib.h>
#include <brotli/decode.h>
#if defined(__PSP__) && defined(TILEFINCH_PSP_VALIDATION_LOG)
#include <pspkernel.h>
#endif
#if defined(__linux__)
#endif

#include <quickjs.h>
#include <stb_image.h>
#include <lexbor/dom/interface.h>
#include <lexbor/dom/interfaces/document.h>
#include <lexbor/dom/interfaces/comment.h>
#include <lexbor/dom/interfaces/document_fragment.h>
#include <lexbor/dom/interfaces/element.h>

#include <lexbor/dom/interfaces/node.h>
#include <lexbor/dom/interfaces/text.h>
#include <lexbor/html/interfaces/template_element.h>
#include <lexbor/html/interfaces/element.h>
#include <lexbor/html/serialize.h>

/* hardening.js names the features that publish hooks by these values
   (canvas 0, IndexedDB 1, motion 2, WebGL 5, WebAssembly 7, traversal 11,
   WebGL interfaces 19, DOM attribute namespaces 23, EventSource 25,
   FileReader 26, multiplayer 27, WebGPU 28, Navigation 29). */
typedef enum {
    LAZY_BOOTSTRAP_CANVAS = 0,
    LAZY_BOOTSTRAP_INDEXED_DB,
    LAZY_BOOTSTRAP_MOTION,
    LAZY_BOOTSTRAP_STREAMS,
    LAZY_BOOTSTRAP_GAME_AUDIO,
    LAZY_BOOTSTRAP_WEBGL,
    LAZY_BOOTSTRAP_WORKER,
    LAZY_BOOTSTRAP_WASM,
    LAZY_BOOTSTRAP_CAPABILITIES,
    LAZY_BOOTSTRAP_INTL,
    LAZY_BOOTSTRAP_OPFS,
    LAZY_BOOTSTRAP_TRAVERSAL,
    LAZY_BOOTSTRAP_SHADOW,
    LAZY_BOOTSTRAP_DOCUMENTS,
    LAZY_BOOTSTRAP_FORMS,
    LAZY_BOOTSTRAP_CSSOM_RULES,
    LAZY_BOOTSTRAP_MEDIA_CAPTURE,
    LAZY_BOOTSTRAP_SERIALIZE,
    LAZY_BOOTSTRAP_FRAME_CLONE,
    LAZY_BOOTSTRAP_WEBGL_INTERFACES,
    LAZY_BOOTSTRAP_GEOMETRY,
    LAZY_BOOTSTRAP_VALIDATION,
    LAZY_BOOTSTRAP_DETACHED_DOCUMENTS,
    LAZY_BOOTSTRAP_DOM_ATTRIBUTES,
    LAZY_BOOTSTRAP_SUBTLE_CRYPTO,
    LAZY_BOOTSTRAP_EVENT_SOURCE,
    LAZY_BOOTSTRAP_FILE_READER,
    LAZY_BOOTSTRAP_MULTIPLAYER,
    LAZY_BOOTSTRAP_GPU,
    LAZY_BOOTSTRAP_NAVIGATION,
    LAZY_BOOTSTRAP_WEBSOCKET,
    LAZY_BOOTSTRAP_RANGE,
    LAZY_BOOTSTRAP_FRAME_CONTENT,
    LAZY_BOOTSTRAP_STYLE_VALUES,
    LAZY_BOOTSTRAP_COUNT
} LazyBootstrapFeature;

/* Startup phase stamps for the TILEFINCH_TRACE_JS_STARTUP summary. */
typedef struct {
    uint64_t started_ns;
    uint64_t runtime_ready_ns;
    uint64_t context_ready_ns;
    uint64_t native_ready_ns;
    uint64_t bootstrap_total_us;
    uint64_t bootstrap_compile_us;
} RuntimeStartupClock;

/* Rows per table. Keying by definition line keeps anonymous functions
   apart, so a page needs many; the profile is allocated only while
   profiling, from the page Budget (smaller on the PSP). */
#if defined(__PSP__)
#define SCRIPT_PROFILE_SLOTS 256u
#else
#define SCRIPT_PROFILE_SLOTS 1024u
#endif
#define SCRIPT_PROFILE_NATIVES 256u
#define SCRIPT_PROFILE_DEPTH 12
typedef struct {
    JSAtom file;
    JSAtom function;
    int line;
    int column;
    int defline;  /* definition line/column of the frame's function */
    int defcol;
    uint64_t us;
    uint32_t samples;
} ScriptProfileSlot;
struct ScriptProfile {
    ScriptProfileSlot self[SCRIPT_PROFILE_SLOTS];
    ScriptProfileSlot inclusive[SCRIPT_PROFILE_SLOTS];
    /* Microtask-phase attribution (phase 1 = promise job, 2 = checkpoint
       continuation): inclusive and self per function, and the outermost
       script frame of the job (its "caller"). */
    ScriptProfileSlot micro_inclusive[SCRIPT_PROFILE_SLOTS];
    ScriptProfileSlot micro_outer[SCRIPT_PROFILE_SLOTS];
    ScriptProfileSlot micro_self[SCRIPT_PROFILE_SLOTS];
    int phase;
    int micro_site; /* js_runtime_loop.c call site: 1 entry, 2 network, 3 timer */
    uint64_t micro_us[3];
    uint32_t micro_samples[3];
    uint64_t micro_site_us[4];
    /* The last timed native, for TILEFINCH_JS_PROFILE_OUTLIER_US. */
    int last_native;
    uint64_t last_native_end_ns;
    uint64_t last_native_us;
    uint64_t last_native_inside_us;
    uint64_t last_ns;
    uint64_t total_us;
    uint64_t unframed_us;
    uint64_t unframed_pending_us;
    uint64_t unframed_compile_us;
    uint64_t unframed_checkpoint_us;
    uint64_t unframed_entry_us;
    uint64_t unframed_tail_us;
    uint64_t profiler_us;
    unsigned compile_depth;
    unsigned checkpoint_depth;
    bool returning_from_script;
    uint64_t dropped_us;
    /* Intervals too long to attribute to one stack frame. Keep these
       separate from sampled script time instead of silently losing them. */
    uint64_t long_gap_us;
    uint32_t long_gap_count;
    uint32_t samples;
    /* Collections, timed through JS_SetGCHook and kept out of the frame
       tables: otherwise a collection is charged to whichever frame's
       allocation happened to trigger it. */
    uint64_t gc_begin_ns;
    uint64_t gc_unsampled_us;
    uint64_t gc_us;
    uint64_t gc_max_us;
    uint32_t gc_count;
    /* Host natives, timed at the call (the sampler polls only in bytecode,
       so a long native was billed to whichever frame polled next). Self
       time excludes script the native called back into. */
    uint64_t native_us[SCRIPT_PROFILE_NATIVES];
    uint64_t native_self_us;
    uint64_t job_begin_ns; /* joins opt-in samples to one promise execution */
    uint32_t native_calls[SCRIPT_PROFILE_NATIVES];
    /* Script time before a native began, not yet charged to a frame; the
       next poll adds it (the poll clock restarts when a native returns). */
    uint64_t pending_script_us;
    uint32_t native_depth;
    /* Innermost frame when the running timed native began: a poll that
       still sees it comes from the native's own checkpoint. */
    const void *native_stack_top;
    /* Time charged to slots later replaced when the table was full: the
       error bound of the (space-saving) self and inclusive tables. */
    uint64_t evicted_us;
    /* Host work done inside a poll after sampling (UI cooperation, input,
       validation logging): not script, so kept out of the next sample. */
    uint64_t host_us;
    /* Calls per profiled native for the tilefinch-work record: cumulative,
       so a report keeps them (these stay last; see js_rt_script_profile_release). */
    uint64_t work_native_total;
    uint32_t work_native_calls[SCRIPT_PROFILE_NATIVES];
};

typedef struct {
    uint64_t sampled, native, gc, host, profiler, unframed, long_gap;
    uint64_t lazy_compiles, lazy_bytes;
} ScriptProfileJobSnapshot;

typedef enum {
    EVENT_COMPLETE,
    EVENT_CALL_FAILED,
    EVENT_JOBS_FAILED,
    EVENT_REFRESH_FAILED
} RuntimeEventCompletion;

#define SCRIPT_HEAP_GROWTH_STEP (512u * 1024u)

/* JS prototypes, in cap.install order. */
#define AUDIO_SLOT_PROTOTYPES 13u

struct AudioSlotRuntime {
    ScriptRuntime *host;
    Budget *budget;
    JSClassID context_class, node_class, slot_param_class, buffer_class, float_class, byte_class;
    /* Browser-thread scratch for analysis and the microphone pump:
       FFT_SIZE_MAX time samples, then 2 * FFT_SIZE_MAX FFT values. */
    float *fft_scratch;
    uint32_t stream_cursor;
    unsigned epoch, context_records, node_records, param_records, buffer_records;
    bool retired;
    JSValue prototypes[AUDIO_SLOT_PROTOTYPES], notify_value, dom_value, promise_value, resolve_value, reject_value,
        active_context_root;
    JSAtom iterator_atom;
};

static inline uint64_t wall_time_ms(void)
{
    return tilefinch_platform_wall_time_ns() / UINT64_C(1000000);
}

static inline uint64_t monotonic_time_ms(void)
{
    return js_rt_monotonic_time_ns() / UINT64_C(1000000);
}

static inline BudgetAllocationOwner bridge_document_owner_enter(
    const DomBridge *bridge)
{
    return bridge == NULL
        ? BUDGET_ALLOCATION_OWNER_NONE
        : document_allocation_owner_enter(bridge->document);
}

static inline void bridge_document_owner_leave(
    const DomBridge *bridge, BudgetAllocationOwner previous_owner)
{
    if (bridge == NULL) return;
    document_allocation_owner_leave(bridge->document, previous_owner);
}

/* src/js_runtime.c: realm creation and teardown, the bridge state */
ElementScrollIntent *js_rt_bridge_scroll_intent_find(
    DomBridge *bridge, const lxb_dom_node_t *node);
/* Only one that no layout has taken yet. */
ElementScrollIntent *js_rt_bridge_scroll_intent_wanted(
    DomBridge *bridge, const lxb_dom_node_t *node);
ElementScrollIntent *js_rt_bridge_scroll_intent_set(
    DomBridge *bridge, lxb_dom_node_t *node, int scroll_x, int scroll_y);
/* The layout that takes the positions script set: the page's own holds them
   from then on, and what it could not take waits for a later one; a snapshot
   for script says what a box can take; one that is out of date says
   nothing. */
typedef enum {
    SCROLL_INTENT_PAGE,
    SCROLL_INTENT_SNAPSHOT,
    SCROLL_INTENT_STALE_LAYOUT
} ScrollIntentLayout;
void js_rt_bridge_scroll_intents_apply(DomBridge *bridge,
                                       LayoutDocument *layout,
                                       ScrollIntentLayout kind);
/* A script scroll. `moving`: a step of a smooth one, which does not snap. */
void js_rt_bridge_scroll_element(DomBridge *bridge, lxb_dom_node_t *node,
                                 int x, int y, bool moving);
uint64_t js_rt_replay_random_next(uint64_t *state);

/* src/js_runtime/js_runtime_bootstrap.c: the bootstrap and lazy features */
#ifdef JS_RT_TEST_INSTRUMENTS
JSValue js_runtime_test_browser_patch(
    JSContext *context, JSValueConst this_value, int argc, JSValueConst *argv);
#endif
bool js_runtime_interface_snapshot_switch(void);
void js_runtime_snapshot_interfaces(JSContext *context, bool namespaces);
JSValue js_rt_read_bootstrap_bytecode(
    JSContext *context, Budget *budget,
    const BrowserBootstrapBytecode *bytecode, int extra_flags);
#ifndef TILEFINCH_NO_TRACE
#if !defined(TILEFINCH_BOOTSTRAP_BYTECODE_ONLY)
JSValue js_runtime_trace_eval_source(
    JSContext *context, JSValueConst this_value, int argc,
    JSValueConst *argv);
#endif
#endif
#ifndef TILEFINCH_NO_TRACE
void js_runtime_evaluate_lab_init_script(ScriptRuntime *host);
#endif
bool js_runtime_take_host_channel(ScriptRuntime *runtime,
                                      const char *property, JSValue *slot);
bool js_runtime_load_lazy_bootstrap(
    ScriptRuntime *runtime, LazyBootstrapFeature feature);
#if defined(CONFIG_PROPERTY_FAULT_TRACE)
void js_runtime_configure_property_fault_trace(JSRuntime *runtime);
#endif
bool js_runtime_evaluate_bootstrap_sequence(
    ScriptRuntime *host, bool trace_startup, RuntimeStartupClock *clock);
#if !defined(__PSP__) || defined(TILEFINCH_PSP_VALIDATION_LOG)
JSValue js_rt_unresolved_promise_operations(JSContext *context,
                                                JSValueConst this_value,
                                                int argc, JSValueConst *argv);
#endif
void js_runtime_mark_platform_interfaces(ScriptRuntime *host);
bool js_runtime_platform_window_open(ScriptRuntime *runtime);
void js_runtime_platform_window_close(ScriptRuntime *runtime,
                                          bool opened, bool mark);

/* src/js_runtime/js_runtime_host.c: host primitives and native tables */
#if defined(TILEFINCH_QUICKJS_DYNAMIC_CODE_POLICY)
int js_runtime_host_get_code_for_eval(
    JSContext *context, JSValueConst input, JSValue *code_out, void *opaque);
#endif
double js_rt_performance_clock_value(DomBridge *bridge, bool advance,
                                      ScriptDeterministicClockSource source);
double js_rt_scheduler_sample(const DomBridge *bridge);
void js_rt_default_time_zone(const DomBridge *bridge, char *out,
                                    size_t capacity);
bool js_rt_capture_frame_page_names(ScriptRuntime *host, JSValueConst global);
JSValue js_rt_blob_fits(JSContext *context, JSValueConst this_value,
                            int argc, JSValueConst *argv);
int js_rt_string_exceeds_bytes(JSContext *context, JSValueConst string,
                                   uint32_t maximum);
bool js_rt_bridge_set_document_url(DomBridge *bridge, const char *url);
JSValue js_rt_queue_checkpoint_continuation(
    JSContext *context, JSValueConst this_value, int argc,
    JSValueConst *argv);
bool js_runtime_install_globals(ScriptRuntime *host, JSValue global,
                                    JSValue *js_document_slot,
                                    const ScriptRuntimeOptions *options,
                                    uint64_t performance_time_origin_ms);

/* src/js_runtime/js_runtime_data.c: encoding, crypto and other data natives */
JSValue js_rt_utf8_decode_valid(JSContext *context,
                                    JSValueConst this_value,
                                    int argc, JSValueConst *argv);
JSValue js_rt_encoding_name(JSContext *context, JSValueConst this_value,
                                int argc, JSValueConst *argv);
JSValue js_rt_decode_bytes(JSContext *context,
                               JSValueConst this_value,
                               int argc, JSValueConst *argv);
JSValue js_rt_body_byte_limit(JSContext *context, JSValueConst this_value,
                              int argc, JSValueConst *argv);
JSValue js_rt_utf8_encode(JSContext *context,
                              JSValueConst this_value,
                              int argc, JSValueConst *argv);
JSValue js_rt_blob_utf8_chunk(JSContext *context, JSValueConst this_value,
                                 int argc, JSValueConst *argv);
JSValue js_rt_data_url_read(JSContext *context, JSValueConst this_value,
                                int argc, JSValueConst *argv);
JSValue js_rt_media_matches(JSContext *context, JSValueConst this_value,
                                int argc, JSValueConst *argv);
JSValue js_rt_crypto_random_fill(JSContext *context,
                                     JSValueConst this_value,
                                     int argc, JSValueConst *argv);
JSValue js_rt_detach_array_buffer(JSContext *context,
                                      JSValueConst this_value,
                                      int argc, JSValueConst *argv);
JSValue js_rt_is_proxy(JSContext *context, JSValueConst this_value,
                           int argc, JSValueConst *argv);
JSValue js_rt_crypto_digest(JSContext *context,
                                JSValueConst this_value,
                                int argc, JSValueConst *argv);
JSValue js_rt_crypto_key(JSContext *context, JSValueConst this_value,
                             int argc, JSValueConst *argv);
JSValue js_rt_crypto_run(JSContext *context, JSValueConst this_value,
                             int argc, JSValueConst *argv);
JSValue js_rt_opfs_command(JSContext *context, JSValueConst this_value,
                               int argc, JSValueConst *argv);
JSValue js_rt_resource_integrity_verify(
    JSContext *context, JSValueConst this_value,
    int argc, JSValueConst *argv);
JSValue js_rt_compression_run(JSContext *context,
                                  JSValueConst this_value,
                                  int argc, JSValueConst *argv);
JSValue js_rt_base64_encode_bytes(JSContext *context,
                                      JSValueConst this_value,
                                      int argc, JSValueConst *argv);
JSValue js_rt_base64_encode_latin1(JSContext *context,
                                       JSValueConst this_value,
                                       int argc, JSValueConst *argv);
JSValue js_rt_base64_decode_string(JSContext *context,
                                       JSValueConst this_value,
                                       int argc, JSValueConst *argv);

/* src/js_runtime/js_runtime_evaluation.c: script evaluation */
void js_rt_watchdog_add_work(Watchdog *watchdog, size_t units);
void js_rt_watchdog_finish_slice(Watchdog *watchdog);
bool js_rt_watchdog_cooperate(Watchdog *watchdog);
void script_runtime_gc_hook(void *opaque, int begin);
void script_runtime_lazy_compile_hook(void *opaque, int begin);
void js_rt_script_profile_enter(ScriptRuntime *runtime);
JSValue js_rt_script_profile_native_value(JSContext *context,
                                           JSCFunction *function,
                                           const char *name, int arguments);
bool js_rt_script_profile_enabled(void);
ScriptProfileJobSnapshot js_rt_script_profile_job_snapshot(ScriptRuntime *runtime);
void js_rt_script_profile_job_finish(ScriptRuntime *runtime,
    ScriptProfileJobSnapshot before, uint64_t begin_ns);
void js_rt_script_profile_leave(ScriptRuntime *runtime);
void js_rt_script_profile_release(JSContext *context,
                                   struct ScriptProfile *profile);
int js_rt_interrupt_handler(JSRuntime *runtime, void *opaque);
#ifdef TILEFINCH_PSP_VALIDATION_LOG
void js_runtime_report_heap_failure(ScriptRuntime *runtime);
#endif
void js_rt_promise_rejection_tracker(JSContext *context,
                                      JSValueConst promise,
                                      JSValueConst reason,
                                      int is_handled,
                                      void *opaque);
#ifndef TILEFINCH_NO_TRACE
void js_rt_source_store_census(const ScriptRuntime *runtime);
#endif
bool js_rt_evaluate_source_type(JSContext *context, const char *source,
                                 size_t length, const char *name,
                                 int evaluation_type,
                                 ScriptCompileSourceKind source_kind,
                                 ScriptResult *result);
bool js_rt_inline_tracker_blocked(DomBridge *bridge, lxb_dom_node_t *node,
                                         const char *source, size_t length);
bool js_rt_evaluate_scripts(JSContext *context, lxb_dom_node_t *node,
                             ScriptResult *result);

/* src/js_runtime/js_runtime_event_loop.c: job checkpoints and host calls */
bool js_runtime_evaluate_checkpointed(ScriptRuntime *runtime,
                                          const char *source,
                                          size_t length,
                                          const char *source_url);
#if !defined(TILEFINCH_NO_TRACE) || defined(TILEFINCH_PSP_VALIDATION_LOG)
void js_rt_dump_interpreter_stack(void *opaque);
#endif
bool js_runtime_job_exception_is_fatal(const ScriptRuntime *runtime);
void js_runtime_record_author_job_exception(ScriptRuntime *runtime);
bool js_runtime_capture_host_callbacks(ScriptRuntime *runtime,
                                           JSValueConst global);
bool js_runtime_call_host(ScriptRuntime *runtime,
                              ScriptHostCallback callback,
                              int argc, JSValueConst *argv,
                              JSValue *returned);
bool js_runtime_dispatch_viewport_resize(ScriptRuntime *runtime, bool visual);
bool js_runtime_call_captured(ScriptRuntime *runtime,
                                  JSValueConst function,
                                  const char *diagnostic_name,
                                  int argc, JSValueConst *argv,
                                  JSValue *returned);
RuntimeEventCompletion js_runtime_complete_event(
    ScriptRuntime *runtime, bool called, bool resumable, uint64_t *jobs_us);
bool js_runtime_pump_network(ScriptRuntime *runtime,
                                 size_t completion_budget,
                                 unsigned wait_ms,
                                 size_t *completed_out);

/* src/js_runtime/js_runtime_loop.c: timers and the runtime loop */
void js_rt_image_preload_cancel_job(ScriptRuntime *runtime);
void js_rt_image_preloads_destroy(ScriptRuntime *runtime);
void js_rt_image_queue_page_failures(ScriptRuntime *runtime,
                                      const ImageResources *images);
size_t js_rt_image_preloads_pending(const ScriptRuntime *runtime);

/* src/js_runtime/js_runtime_dispatch.c: event dispatch and state reads */
void js_rt_runtime_finish_slice_state(ScriptRuntime *runtime);
void js_rt_runtime_read_lab_summary(ScriptRuntime *runtime,
                                           JSValue global);
size_t js_runtime_image_load_find(const ScriptRuntime *, long, size_t *);

/* src/js_runtime/js_runtime_heap.c: heap limits and GC */
uint64_t js_rt_gc_rearm_threshold(uint64_t live);
size_t script_runtime_current_limit(const ScriptRuntime *runtime);
void script_runtime_heap_pregrow(ScriptRuntime *runtime, size_t want);
long js_rt_gc_growth_knob(void);
long js_rt_gc_growth_pct(void);
long js_rt_gc_slack_kb(void);
size_t js_rt_gc_pacing(void *opaque, size_t live, size_t limit,
                              size_t proposed);

/* src/js_runtime/js_runtime_surface.c: native legacy Web surface */
bool js_rt_legacy_define_frame_window_members(JSContext *realm,
                                               JSValueConst global);
bool js_runtime_install_legacy_surface(ScriptRuntime *host,
                                           JSValueConst global);
bool js_runtime_install_reflected_attributes(ScriptRuntime *host,
                                                 JSValueConst global);
JSValue js_rt_dom_live_node_list(JSContext *context,
                                     JSValueConst this_value, int argc,
                                     JSValueConst *argv);
bool js_runtime_install_page_dialogs(ScriptRuntime *host,
                                         JSValueConst global);

/* src/js_runtime/js_runtime_audio_slots.c: Web Audio slots */
void js_rt_audio_slots_release_values(ScriptRuntime *host);
void js_rt_audio_slots_retire(ScriptRuntime *host);
void js_rt_audio_slots_pump(ScriptRuntime *host);
bool js_rt_audio_slots_initialize(ScriptRuntime *host);

#endif

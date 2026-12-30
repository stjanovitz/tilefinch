#ifndef TILEFINCH_JS_RUNTIME_H
#define TILEFINCH_JS_RUNTIME_H

#include "tilefinch/runtime_types.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "tilefinch/page_dialog.h"
#include "tilefinch/budget.h"
#include "tilefinch/canvas_limits.h"
#include "tilefinch/document.h"
#include "tilefinch/gamepad.h"
#include "tilefinch/session.h"
#include "tilefinch/layout.h"
#include "tilefinch/style.h"
#include "tilefinch/script_admission.h"
#include "tilefinch/validation_cpu.h"
#include "tilefinch/frame_lite.h"

#define SCRIPT_DETACHED_IMAGE_BYTES_MAX (48u * 1024u * 1024u)

/* QuickJS parsing/bytecode generation is a dependency call. The vendored
   parser polls the watchdog, but admission still needs a hard byte ceiling
   before that call begins. This policy does not claim to bound strings which
   author JavaScript later constructs and passes to eval/Function inside QuickJS. */
typedef enum {
    SCRIPT_EXECUTION_PROFILE_LAB = 0,
    SCRIPT_EXECUTION_PROFILE_PSP_STRICT,
    SCRIPT_EXECUTION_PROFILE_PSP_REALISTIC
} ScriptExecutionProfile;

typedef struct {
    /* Zero keeps the existing unbounded lab admission behavior. */
    size_t maximum_host_compile_source_bytes;
    /* Zero selects the default 16 ms observation threshold.  These are
       telemetry thresholds, not deadlines: an uninterruptible dependency
       call can only be classified after it returns. */
    uint64_t slow_compile_threshold_us;
    uint64_t slow_callback_threshold_us;
    /* Projected-time admission is enforced only when both fields are
       nonzero: a source is rejected before QuickJS parsing begins when its
       modeled compile time (length divided by the modeled throughput in
       bytes per millisecond) exceeds the microsecond budget.  The model is
       a calibrated throughput, not a measurement; rejection is as truthful
       and observable as the byte ceiling above. */
    uint64_t maximum_host_compile_projected_us;
    size_t modeled_compile_bytes_per_ms;
    /* Voluntary yield between complete author tasks (including their job
       checkpoint). Zero is unbounded. A single task may exceed this target;
       it is never interrupted/replayed to meet a scheduling deadline. */
    uint64_t maximum_advance_time_us;
    /* Ceiling of the native DOM handle table. Zero selects
       SCRIPT_DOM_HANDLE_SLOT_CAPACITY; larger values (at most
       SCRIPT_DOM_HANDLE_SLOT_CAPACITY_MAX) let the table grow on demand. */
    size_t dom_handle_slot_capacity;
#ifdef TILEFINCH_HOST_VIEWS
    /* A host without a media consumer cannot settle asynchronous play. */
    bool media_disabled;
#endif
} ScriptExecutionPolicy;

typedef enum {
    SCRIPT_COMPILE_SOURCE_INTERNAL = 0,
    SCRIPT_COMPILE_SOURCE_INLINE,
    SCRIPT_COMPILE_SOURCE_EXTERNAL,
    SCRIPT_COMPILE_SOURCE_MODULE,
    SCRIPT_COMPILE_SOURCE_DIAGNOSTIC,
    SCRIPT_COMPILE_SOURCE_LAZY_FACTORY
} ScriptCompileSourceKind;

typedef enum {
    SCRIPT_COMPILE_ADMISSION_NONE = 0,
    SCRIPT_COMPILE_ADMISSION_ACCEPTED,
    SCRIPT_COMPILE_ADMISSION_REJECTED_SOURCE_LIMIT,
    SCRIPT_COMPILE_ADMISSION_REJECTED_PROJECTED_TIME,
    /* Admitted, but the watchdog (deadline or cooperate stop) aborted the
       compile through the parser's bounded interrupt polls. */
    SCRIPT_COMPILE_ADMISSION_ABORTED_WATCHDOG,
    /* Refused for memory: either the unit's smallest possible compile
       working set did not fit the realm's heap (refused before compiling),
       or the compile itself ran into the heap limit and was abandoned with
       the realm intact (script_admission.h). */
    SCRIPT_COMPILE_ADMISSION_REJECTED_MEMORY
} ScriptCompileAdmission;

bool script_execution_policy_for_profile(
    ScriptExecutionProfile profile, ScriptExecutionPolicy *policy);

/* Native DOM handles stay bounded on the PSP.  Generation tags permit safe
   reuse after subtree destruction or collection of an unreachable detached
   wrapper; pressure telemetry distinguishes simultaneous demand from
   lifetime churn.  A handle is (generation << INDEX_BITS) | (slot + 1) and
   stays below 2^31, so 16 slot bits leave every slot 32,767 incarnations. */
#define SCRIPT_DOM_HANDLE_INDEX_BITS 16u
#define SCRIPT_DOM_HANDLE_INDEX_MASK \
    ((1u << SCRIPT_DOM_HANDLE_INDEX_BITS) - 1u)
/* The table's ceiling under the strict profile (and for a policy that names
   no ceiling). */
#define SCRIPT_DOM_HANDLE_SLOT_CAPACITY 8192u
/* The hard bound the indices need: 65,536 less one 32-slot word, the
   largest multiple of 32 whose slot + 1 fits the pointer index's 16-bit
   entries. The realistic PSP profile (32 MiB page envelope) may grow the
   table to it; memory decides first. */
#define SCRIPT_DOM_HANDLE_SLOT_CAPACITY_MAX 65504u
#define SCRIPT_DOM_HANDLE_SLOT_CAPACITY_REALISTIC \
    SCRIPT_DOM_HANDLE_SLOT_CAPACITY_MAX
/* Up to this many slots a table grows whenever the Budget allows, as
   before growth was memory-admitted (news front pages hold 9-10 thousand
   live elements). Past it, each growth step of
   SCRIPT_DOM_HANDLE_SLOT_GROWTH_STEP slots is admitted only while the page
   keeps SCRIPT_ADMISSION_PRESENTATION_RESERVE_BYTES free beside the bytes
   the step keeps, as shadow roots and scripts are. A slot holds a node
   that script has touched while its wrapper lives, or while something
   still names its handle (a listener or other per-node state, a native
   record, a kept bootstrap table); a connected node's slot is released at
   an owner turn once nothing does. A page of web components that clone
   templates can still walk past this. Every slot costs about 25 bytes on
   the PSP: about 15.4 in the slot arrays (bitmaps included), 4 for the
   wrapper reference (one pointer), 1 owner tag and 4 in the pointer index
   (16-bit entries, exactly twice the slots), so a step keeps about 100 KB,
   the index's 16 KiB share included. */
#define SCRIPT_DOM_HANDLE_SLOT_BUDGET_CAPACITY 16352u
#define SCRIPT_DOM_HANDLE_SLOT_GROWTH_STEP 4096u
/* Slots a table starts with; it doubles when every slot is live, up to
   SCRIPT_DOM_HANDLE_SLOT_BUDGET_CAPACITY. A top-level document starts at
   TOP_LEVEL slots, a child frame's realm at CHILD_FRAME (a frame document
   uses tens). Below SCRIPT_DOM_HANDLE_SLOT_CAPACITY a full table grows
   before it reclaims dead wrappers, so no page collects garbage for handles
   earlier than with a table allocated at that size. */
#define SCRIPT_DOM_HANDLE_SLOT_INITIAL_TOP_LEVEL 1024u
#define SCRIPT_DOM_HANDLE_SLOT_INITIAL_CHILD_FRAME 64u
_Static_assert(DOCUMENT_CSSOM_SHEET_LIMIT == SCRIPT_DOM_HANDLE_SLOT_CAPACITY_MAX,
               "the CSSOM override cap matches the DOM handle bound");

typedef struct {
    bool success;
    bool interrupted;
    size_t scripts_evaluated;
    size_t scripts_failed;
    size_t external_scripts_skipped;
    size_t external_scripts_loaded;
    size_t external_scripts_failed;
    size_t external_script_bytes;
    size_t external_script_bytecode_cache_hits;
    size_t external_script_bytecode_cache_misses;
    size_t external_script_bytecode_cache_stores;
    size_t external_script_bytecode_cache_admission_skips;
    size_t external_script_bytecode_cache_restore_failures;
    size_t external_script_bytecode_cache_bytes;
    /* Classic bytecode serialized into the session table; the time spent
       looking it up (source digest included) and restoring it, successfully
       or not; and the time spent storing it (serialization, digest, copy). */
    size_t external_script_bytecode_cache_stored_bytes;
    unsigned long long external_script_bytecode_restore_us;
    unsigned long long external_script_bytecode_store_us;
    /* Stores are deferred: a compiled script is queued during the load
       (store_us is then the queueing: source digest and bookkeeping) and
       serialized into the table by idle work (idle_store_us). A queued
       script the same load evaluates again (a ResourceLoader segment after
       its preflight) runs from the queue (pending_hits, also counted as
       hits). Dropped: discarded unserialized (navigation away, JavaScript
       heap pressure, a cache clear). */
    size_t external_script_bytecode_deferred;
    size_t external_script_bytecode_deferred_dropped;
    size_t external_script_bytecode_pending_hits;
    unsigned long long external_script_bytecode_idle_store_us;
    /* Whole classic script bodies the realm took back when it needed room
       to grow (js_rt_heap_growth_hook): response cache entries released and
       their bytes, and bodies of running scripts released, with theirs. */
    size_t script_body_cache_releases;
    size_t script_body_cache_released_bytes;
    size_t script_body_sources_released;
    size_t script_body_sources_released_bytes;
    /* ES module bytecode (BrowserScriptBytecodeTable). Hits restored a
       module instead of compiling it; misses compiled one the cache could
       have served; restored/stored bytes are serialized bytecode. */
    size_t module_bytecode_cache_hits;
    size_t module_bytecode_cache_misses;
    size_t module_bytecode_cache_stores;
    size_t module_bytecode_cache_admission_skips;
    /* Compiled modules not kept because their response was no-store. */
    size_t module_bytecode_cache_no_store_skips;
    size_t module_bytecode_cache_restore_failures;
    size_t module_bytecode_cache_bytes;
    size_t module_bytecode_cache_stored_bytes;
    /* Compiled modules the RAM table could not keep, queued for the
       persistent tier's writer instead (and their bytes). */
    size_t module_bytecode_cache_disk_queued;
    size_t module_bytecode_cache_disk_queued_bytes;
    unsigned long long module_bytecode_restore_us;
    /* The persistent compiled-script tier (classic and module): restores
       whose record this load read from disk, and the synchronous pack reads,
       verification and copies into RAM, whether or not they hit. Writes are
       idle work and appear in the session's BrowserScriptDiskStats. */
    size_t script_bytecode_disk_hits;
    unsigned long long script_bytecode_disk_load_us;
    bool dom_content_loaded_dispatched;
    bool form_submission_requested;
    bool relayout_required;
    size_t dom_mutations;
    size_t dom_handle_slots_live;
    size_t dom_handle_slots_peak;
    size_t dom_handle_slots_high_water;
    size_t dom_handle_slot_reuses;
    /* Free-slot bitmap words read past while looking for a free slot. */
    size_t dom_handle_slot_search_words;
    size_t dom_handle_exhaustions;
    size_t dom_handle_wrapper_releases;
    size_t dom_handle_connected_preserves;
    /* Connected nodes' slots retired when their wrappers died (nothing
       else named their handles; see bridge_connected_slot_releasable). */
    size_t dom_handle_connected_releases;
    /* Most wrappers one collection held for their expandos or weak-key use. */
    size_t dom_handle_wrappers_held_peak;
    size_t dom_handle_stale_releases;
    /* Current slot-table size, and how often it grew or was refused
       growth by the Budget (see ScriptExecutionPolicy). */
    size_t dom_handle_slot_capacity;
    size_t dom_handle_growths;
    size_t dom_handle_growth_refusals;
    size_t geometry_queries;
    size_t geometry_retained_fast_paths;
    size_t geometry_ancestor_visits;
    /* Geometry answers built as a fresh object (getBoundingClientRect
       refills its own array instead). */
    size_t geometry_result_objects;
    size_t geometry_synchronous_layouts;
    size_t geometry_snapshot_builds;
    size_t geometry_snapshot_hits;
    /* Native admission fact recorded immediately before a trusted event
       dispatcher enters JavaScript.  It deliberately precedes every
       author-observable property lookup so controller defaults can fail
       closed even when a hostile getter aborts before ordinary event
       counters advance. */
    size_t event_dispatches_entered;
    size_t events_dispatched;
    size_t event_handlers_invoked;
    /* Per-call authoritative fact, unlike the saturating telemetry counter
       above. It is published before JS can run and is therefore safe for
       native default-action decisions even after the counter reaches its
       diagnostic ceiling. */
    bool event_dispatch_entered;
    bool last_event_cancelled;
    /* The field's selection after the last input dispatch that asked for
       it: where it began plus SCRIPT_INPUT_SELECTION_SCALE times where the
       caret is, in UTF-16 units. Negative when the page has not set one. */
    double input_selection;
    size_t timer_callbacks_run;
    size_t runtime_ticks;
    size_t pending_tasks;
    size_t network_requests;
    size_t network_failures;
    size_t async_network_queued;
    size_t async_network_completed;
    size_t async_network_quota_rejected;
    size_t async_network_peak_inflight;
    size_t async_network_cancelled;
    size_t async_network_timed_out;
    size_t async_network_logical_admitted;
    size_t async_network_logical_completed;
    size_t async_network_logical_rejected;
    size_t async_network_logical_cancelled;
    size_t async_network_logical_timed_out;
    size_t async_network_logical_peak;
    size_t async_network_logical_peak_bytes;
    size_t async_network_active_native;
    size_t async_network_pending_logical;
    size_t dynamic_scripts_queued;
    size_t dynamic_scripts_started;
    size_t dynamic_scripts_completed;
    size_t dynamic_scripts_failed;
    /* Fixed numeric fetch-failure categories, excluding author source,
       URLs, response bodies and error strings. These partition failures
       while receiving a dynamic script, not later evaluation exceptions. */
    size_t dynamic_script_response_limit_failures;
    size_t dynamic_script_memory_failures;
    size_t dynamic_script_transport_failures;
    size_t dynamic_script_authority_failures;
    size_t dynamic_script_source_failures;
    size_t dynamic_scripts_cancelled;
    size_t dynamic_scripts_cache_hits;
    /* Of those, responses taken from a <link rel=preload as=script>. */
    size_t dynamic_scripts_preload_hits;
    /* Parser-inserted classic scripts that took a preload's response. */
    size_t parser_scripts_preload_hits;
    /* In-flight preloads the realm took over at the end of parsing. */
    size_t preloaded_scripts_adopted;
    /* Entries dropped unconsumed (memory pressure, the unused window after
       load, the byte bound), and their lengths. */
    size_t preloaded_scripts_released;
    size_t preloaded_scripts_released_bytes;
    size_t dynamic_scripts_ordered_waits;
    size_t dynamic_scripts_peak_pending;
    size_t dynamic_scripts_nomodule_skipped;
    /* Nodes walked to put the scripts an insertion made ready in tree
       order; the script-state table rules out most insertions unwalked. */
    size_t dynamic_script_scan_nodes;
    /* document.getElementById calls the id memo could not answer, each a
       walk of the document. */
    size_t element_id_walks;
    /* Children stepped over to reach a live childNodes index from the
       list's starting point (first child, last child or its cursor). */
    size_t node_list_index_steps;
    size_t dynamic_script_bytes;
    size_t dynamic_scripts_quota_rejected;
    /* Script-inserted scripts refused by Subresource Integrity. */
    size_t dynamic_scripts_integrity_rejected;
    /* Host-lab census of cloned script elements (always zero on the PSP):
       clones of started and of not-started scripts, started clones later
       inserted into the document (whose execution the copied "already
       started" flag suppressed), and clones refused because the bounded
       script-state table could not record them. */
    size_t script_clones_started;
    size_t script_clones_unstarted;
    size_t script_clones_suppressed;
    size_t script_clones_refused;
    /* Compile (parse to bytecode, or bytecode restore) and top-level
       execution time by source kind, so a page whose scripts dominate
       its runtime can be read as compile-bound or execution-bound. */
    uint64_t compile_us[6];
    uint64_t execute_us[6];
    size_t indexed_db_opens;
    size_t indexed_db_deletes;
    size_t indexed_db_transactions;
    size_t indexed_db_requests;
    size_t indexed_db_records;
    size_t indexed_db_bytes;
    size_t indexed_db_peak_bytes;
    size_t indexed_db_quota_errors;
    size_t clipboard_writes;
    char last_clipboard_text[4096];
    long last_network_status;
    char last_network_url[256];
    size_t last_network_response_bytes;
    /* FNV-1a of the last response body; zero in TILEFINCH_NO_TRACE builds. */
    unsigned long long last_network_body_hash;
    char last_network_content_type[128];
    char last_network_content_encoding[64];
    char last_network_server[64];
    char last_network_cf_ray[64];
    char last_network_cf_mitigated[32];
    char last_network_body_prefix[65];
    size_t promise_rejections;
    size_t promise_rejections_created;
    size_t promise_rejections_handled;
    size_t promise_rejections_undefined;
    /* Module compilation cost is split from execution so bytecode and lazy
       activation changes have a measured target. */
    size_t module_compile_count;
    unsigned long long module_compile_us;
    /* Inside module_compile_us: the bytecode-cache key (source hash), the
       QuickJS parse/compile itself, and the in-memory bytecode store. */
    unsigned long long module_key_us;
    unsigned long long module_parse_us;
    unsigned long long module_store_us;
    unsigned long long module_source_bytes;
    /* Module source loads (the synchronous module_load callback). */
    unsigned long long module_fetch_us;
    char last_promise_rejection[2048];
    size_t uncaught_callback_errors;
    char last_uncaught_callback_error[512];
    /* Allocation-bounded provenance captured separately from the stack so a
       minified callback cannot truncate away the realm/task which invoked it. */
    char last_uncaught_callback_task[160];
    size_t xhr_send_calls;
    char last_xhr_error[512];
    size_t xhr_response_count;
    long last_xhr_status;
    size_t last_xhr_response_text_units;
    size_t last_xhr_response_bytes;
    char last_xhr_response_type[16];
    char last_xhr_ready_states[32];
    char last_reject_stack[512];
    char summary[2048];
    char error[2048];
    char error_source_context[2048];
    size_t performance_now_calls;
    double performance_now_last_ms;
    size_t date_now_calls;
    double date_now_last_ms;
    size_t watchdog_polls;
    unsigned long watchdog_elapsed_ms;
    uint64_t script_max_slice_us;
    size_t script_work_units;
    size_t script_max_slice_work_units;
    size_t script_cooperative_yields;
    uint64_t max_nonpreemptible_compile_us;
    size_t max_nonpreemptible_compile_bytes;
    size_t nonpreemptible_compile_count;
    size_t host_compile_attempts;
    size_t host_compile_source_bytes;
    uint64_t host_compile_total_us;
    size_t bootstrap_bytecode_restores;
    size_t bootstrap_bytecode_restore_failures;
    size_t bootstrap_bytecode_source_preferences;
    size_t bootstrap_bytecode_preferred_source_bytes;
    size_t bootstrap_bytecode_stored_bytes;
    size_t bootstrap_bytecode_bytes;
    uint64_t bootstrap_bytecode_restore_us;
    size_t bootstrap_lazy_module_loads;
    size_t bootstrap_lazy_module_failures;
    size_t host_compile_rejections;
    size_t host_compile_rejected_source_bytes;
    size_t host_compile_projected_rejections;
    size_t host_compile_projected_rejected_bytes;
    size_t host_compile_watchdog_aborts;
    size_t host_compile_watchdog_aborted_bytes;
    /* Compiles refused for memory (SCRIPT_COMPILE_ADMISSION_REJECTED_MEMORY),
       also counted in host_compile_rejections; the in-compile share is the
       compiles abandoned at the heap limit. */
    size_t host_compile_memory_refusals;
    size_t host_compile_memory_refused_bytes;
    size_t host_compile_memory_abandoned;
    size_t host_compile_source_limit_bytes;
    ScriptCompileAdmission last_compile_admission;
    ScriptCompileSourceKind last_compile_source_kind;
    size_t last_compile_source_bytes;
    ScriptCompileSourceKind max_nonpreemptible_compile_source_kind;
    char last_compile_source_name[256];
    char max_nonpreemptible_compile_source_name[256];
    /* Callback timing covers each complete C-to-JavaScript host call.  A call
       with one or more QuickJS interrupt polls is classified as preemptible;
       the embedding API cannot expose smaller native subsegments. */
    uint64_t max_nonpreemptible_callback_us;
    size_t nonpreemptible_callback_count;
    size_t host_callback_calls;
    size_t host_callback_calls_with_interrupt_polls;
    uint64_t host_callback_total_us;
    char max_nonpreemptible_callback_name[96];
    size_t retention_listener_drops;
    size_t retention_handler_drops;
    size_t retention_observer_drops;
    size_t retention_record_drops;
    /* Current bounded JavaScript root census. These are container/root counts,
       not heap estimates, and are refreshed with the ordinary ScriptResult. */
    size_t root_timers;
    size_t root_node_wrappers;
    size_t root_mutation_observers;
    size_t root_pending_network;
    size_t root_frame_windows;
    size_t root_workers;
    size_t root_worker_starts;
    size_t root_worker_start_completions;
    size_t root_worker_start_failures;
    size_t root_worker_constructor_option_arguments;
    size_t root_worker_timer_callbacks;
    size_t root_worker_pending_timers;
    size_t root_worker_inbound_queued;
    size_t root_worker_inbound_delivered;
    size_t root_worker_inbound_dropped;
    size_t root_worker_outbound_queued;
    size_t root_worker_outbound_delivered;
    size_t root_worker_outbound_dropped;
    size_t root_worker_outbound_dropped_inactive;
    size_t root_worker_outbound_dropped_queue;
    size_t root_worker_inbound_transfer_arguments;
    size_t root_worker_outbound_transfer_arguments;
    size_t root_worker_terminations;
    size_t root_worker_last_id;
    size_t root_worker_last_termination_reason;
    double root_worker_last_task_ms;
    size_t crypto_random_calls;
    size_t crypto_random_bytes;
    size_t crypto_digest_calls;
    size_t crypto_digest_bytes;
    size_t lazy_webpack_candidates;
    size_t lazy_webpack_applied;
    size_t lazy_webpack_fallbacks;
    size_t lazy_webpack_factories_deferred;
    size_t lazy_webpack_factory_source_bytes;
    size_t lazy_webpack_compressed_source_bytes;
    size_t lazy_webpack_bytecode_bytes;
    size_t lazy_webpack_compressed_bytecode_bytes;
    size_t lazy_webpack_source_compiles;
    size_t lazy_webpack_bytecode_restores;
    size_t lazy_webpack_bytecode_demotions;
    size_t lazy_webpack_bytecode_bytes_released;
    size_t lazy_webpack_factories_compiled;
    size_t lazy_webpack_compiled_factory_evictions;
    size_t lazy_webpack_factory_compile_failures;
    size_t lazy_webpack_resident_source_limit_bytes;
    size_t lazy_webpack_residency_rejections;
    size_t lazy_webpack_compile_pressure_collections;
    size_t lazy_webpack_compile_cache_reclaimed_bytes;
    size_t lazy_webpack_compile_admission_rejections;
    size_t lazy_webpack_syntax_preflight_attempts;
    size_t lazy_webpack_syntax_preflight_failures;
    size_t lazy_webpack_syntax_preflight_source_bytes;
    uint64_t lazy_webpack_syntax_preflight_total_us;
    /* Factory text outside the heap (js_lazy_webpack.c): factory compiles
       whose functions read their text through the external-source hooks,
       those reads, the reads that decoded compressed text and the bytes
       (and, outside shipping builds, microseconds) they decoded, plain
       copies dropped for room, and reads that failed. */
    size_t lazy_webpack_external_text_compiles;
    size_t lazy_webpack_external_text_reads;
    size_t lazy_webpack_external_text_read_bytes;
    size_t lazy_webpack_external_text_decodes;
    size_t lazy_webpack_external_text_decoded_bytes;
    uint64_t lazy_webpack_external_text_decode_us;
    size_t lazy_webpack_external_text_plain_drops;
    size_t lazy_webpack_external_text_read_failures;
    /* Lazy webpack bundle records (script_runtime_lazy_webpack_plan):
       keyed lookups, hits (planner skipped), records queued for storing,
       and the time spent planning or restoring plans (lookups and digests
       included). */
    size_t lazy_webpack_record_lookups;
    size_t lazy_webpack_record_hits;
    size_t lazy_webpack_record_queued;
    uint64_t lazy_webpack_plan_total_us;
} ScriptResult;

typedef struct {
    double now_ms;
    double oldest_overdue_ms;
    double nearest_future_ms;
    double last_callback_ms;
    size_t timers;
    size_t due_timers;
    size_t active_cancel_attempts;
    size_t active_cancel_hits;
    size_t timeout_callbacks;
    size_t interval_callbacks;
    size_t checkpoint_continuations;
    bool quickjs_jobs_pending;
    bool classic_script_continuation;
    bool sampled_clock;
} ScriptSchedulerSnapshot;

#if !defined(__PSP__)
/* Host lab only: the private-session XHR history. */
enum { SCRIPT_XHR_DIAGNOSTIC_LIMIT = 32, SCRIPT_XHR_DIAGNOSTIC_COLUMNS = 10 };
enum { SCRIPT_PRIVATE_OUTCOME_COUNT = 13 };
typedef struct {
    size_t count;
    size_t overwritten;
    /* Private diagnostic observer only: counts calls through the installed
       JSON.parse wrapper, not cached aliases obtained before enablement.
       No input, result, exception text or reviver arguments are retained. */
    size_t json_parse_calls;
    size_t json_parse_failures;
    bool json_parse_observer_installed;
    bool outcome_classifier_installed;
    /* Fixed categories only: unrecognized, rejected, verification required,
       redirect, credential transition (not authentication proof), protocol
       error, challenge update, and six credential-handoff subcategories
       (navigation, form POST, native account, close, prerequisite, other).
       Never retain parsed values or strings. */
    size_t outcome_counts[SCRIPT_PRIVATE_OUTCOME_COUNT];
    /* Fixed exception categories observed before a promise is handled:
       type, range, reference, syntax, internal, error, other, undefined.
       No reason or stack contents are retained here. */
    size_t rejection_kinds[8];
    /* Trusted local classifier stage IDs only, including handled rejections. */
    size_t rejection_stages[SCRIPT_PRIVATE_OUTCOME_COUNT];
    /* Host navigation boundaries, without targets or request metadata. */
    size_t navigation_accepted;
    size_t navigation_refused;
    size_t navigation_consumed;
    /* Send sequence, status, bytes, text units, phase, responseText reads,
       response reads, readystatechange events, progress events, load events.
       No request/response contents, URLs, headers or callback identities. */
    uint32_t rows[SCRIPT_XHR_DIAGNOSTIC_LIMIT][SCRIPT_XHR_DIAGNOSTIC_COLUMNS];
    /* Opt-in numeric staging census; never stores request or response text. */
    size_t staging_count;
    size_t staging_overwritten;
    size_t staging_rows[16][12];
} ScriptXHRDiagnostics;
#endif

/* Validation census for the bounded PSP WebGL translator. Shipping builds
   expose an empty snapshot without adding timing work to the frame path. */
typedef struct {
    size_t frames;
    size_t vertices;
    uint64_t seed_us;
    uint64_t command_us;
    uint64_t command_decode_us;
    uint64_t command_cache_us;
    uint64_t command_vertex_us;
    uint64_t command_instance_matrix_us;
    uint64_t command_instance_color_us;
    uint64_t command_state_us;
    uint64_t command_emit_us;
    uint64_t command_antialias_us;
    uint64_t command_writeback_us;
    uint64_t command_finalize_us;
    uint64_t sync_us;
    uint64_t readback_us;
    uint64_t total_us;
    uint64_t maximum_total_us;
    uint64_t maximum_total_seed_us;
    uint64_t maximum_total_command_us;
    uint64_t maximum_total_sync_us;
    uint64_t maximum_total_readback_us;
    size_t maximum_total_vertices;
    size_t maximum_total_antialias_draws;
    size_t maximum_total_antialias_edge_indices;
    uint64_t scratch_bytes;
    size_t maximum_scratch_bytes;
    size_t texture_cache_owner_resets;
    size_t texture_cache_capacity_resets;
    size_t texture_upload_bytes;
    size_t fast_vertices;
    size_t geometry_cache_hit_vertices;
    size_t geometry_cache_misses;
    size_t commands;
    size_t draw_calls;
    size_t matrix_loads;
    size_t matrix_loads_avoided;
    size_t state_changes;
    size_t state_changes_avoided;
    size_t display_list_bytes;
    size_t maximum_display_list_bytes;
    size_t antialias_draws;
    size_t antialias_edge_indices;
    size_t antialias_compact_instances;
    size_t antialias_radius_lt2;
    size_t antialias_radius_lt3;
    size_t antialias_radius_lt4;
    uint64_t median_total_us;
    uint64_t p95_total_us;
    size_t sampled_frames;
} ScriptWebglNativeMetrics;

bool script_runtime_webgl_native_metrics(
    ScriptWebglNativeMetrics *metrics);
/* Cheap validation counter snapshot, without sorting timing samples. Use at
   batch boundaries; metrics() remains the post-window percentile report. */
bool script_runtime_webgl_native_counters(
    ScriptWebglNativeMetrics *metrics);
void script_runtime_webgl_native_metrics_reset(void);

#ifdef TILEFINCH_CANVAS_METRICS
/* Validation only. Batch timing covers resolution/validation of each draw
   and raster work, not the surrounding JS or framebuffer publication. */
typedef struct {
    uint64_t batch_ns, single_ns;
    size_t batches, singles, commands, raster_work;
    size_t integer_commands, integer_pixels;
} ScriptCanvasImageMetrics;
void script_runtime_canvas_image_measure(bool reference, bool active);
ScriptCanvasImageMetrics script_runtime_canvas_image_metrics(void);
#endif

/* Validation-only event-loop phase census. The timer-callback interval
   includes author JavaScript, command serialization and any synchronous
   native calls made by that callback. Comparing it with the WebGL native
   census separates page work from the renderer without exposing a timing
   primitive to page code. Shipping builds return an empty snapshot. */
typedef struct {
    size_t advances;
    size_t timer_callbacks;
    uint64_t total_us;
    uint64_t maximum_total_us;
    uint64_t prelude_us;
    uint64_t network_us;
    uint64_t timer_prepare_us;
    uint64_t timer_callback_us;
    uint64_t maximum_timer_callback_us;
    uint64_t webgl_native_us;
    size_t webgl_native_frames;
    uint64_t microtask_us;
    uint64_t refresh_us;
    uint64_t js_allocation_calls;
    uint64_t js_free_calls;
    uint64_t js_reallocation_calls;
    uint64_t js_allocated_bytes;
    uint64_t js_freed_bytes;
    uint64_t js_reallocated_bytes;
    size_t js_live_bytes;
    /* Exact QuickJS js_malloc census, sampled once per advance from the O(1)
       shim counter that already paces the GC threshold.  Rises accumulate as
       heap-garbage production; a drop of at least the sawtooth threshold is
       a full collection observed between two advances.  Pool-block activity
       above cannot see arena-suballocated garbage; this can. */
    size_t js_heap_samples;
    size_t js_heap_last_bytes;
    size_t js_heap_low_bytes;
    size_t js_heap_high_bytes;
    uint64_t js_heap_risen_bytes;
    size_t js_heap_gc_drops;
    size_t js_heap_gc_drop_max_bytes;
    /* Timer tasks (timeouts, intervals, messages, platform and idle
       tasks) run later than their due time: the sum, the largest in the
       latest advance, and how many ran a whole 16 ms frame late. Frame
       callbacks (animation frames, observer and fixup frames), which run
       at a rendering opportunity rather than when due, are counted apart. */
    uint64_t timer_late_us;
    uint64_t advance_timer_late_max_us;
    size_t timer_late_frames;
    size_t frame_callbacks;
    uint64_t frame_callback_late_us;
} ScriptRuntimeTimingMetrics;

/* Host-testable admission seam for the process-global PSP GE texture owner.
   Production cache metadata uses the same transition helper.  A changed
   realm epoch or canvas handle must clear both retained counters before any
   texture lookup can occur. */
typedef struct {
    uint32_t realm_epoch_high;
    uint32_t realm_epoch_low;
    int64_t canvas_handle;
    size_t cached_entries;
    size_t cached_bytes;
    bool valid;
} ScriptWebglCacheAdmission;

bool script_runtime_webgl_cache_admit(
    ScriptWebglCacheAdmission *state,
    uint32_t realm_epoch_high,
    uint32_t realm_epoch_low,
    int64_t canvas_handle,
    bool *reset);

/* Placement of the PSP GE texture cache in its EDRAM window, host-testable.
   Textures a frame still uses stay where they are; a new texture takes a
   free gap, evicting the least recently used entries the frame does not
   use until one fits. Only when no such eviction makes room (the frame's
   own textures fragment the window) is the cache emptied and the frame's
   textures packed from offset zero. Bytes are the padded upload size. */
#define SCRIPT_WEBGL_TEXTURE_CACHE_ENTRY_LIMIT 8u

typedef struct {
    uint32_t identifier;
    uint32_t generation;
    int width;
    int height;
    size_t bytes;
} ScriptWebglTextureKey;

typedef struct {
    ScriptWebglTextureKey key;
    size_t offset;
    uint32_t last_used;
    bool valid;
} ScriptWebglTextureCacheEntry;

typedef struct {
    ScriptWebglTextureCacheEntry
        entries[SCRIPT_WEBGL_TEXTURE_CACHE_ENTRY_LIMIT];
    uint32_t clock;
} ScriptWebglTextureCache;

/* On success, slots[i] is the entry holding textures[i] and upload[i] says
   it must be written there this frame; *reset reports the full repack.
   False (cache emptied) when the frame's textures cannot fit together or
   count exceeds the entry limit. */
bool script_runtime_webgl_texture_cache_place(
    ScriptWebglTextureCache *cache, size_t capacity,
    const ScriptWebglTextureKey *textures, size_t count,
    size_t slots[], bool upload[], bool *reset);

/* Four exact, Budget-backed translated-geometry entries cover the common
   static/dynamic/instanced/HUD split without the pathological short LRU cycle
   in which every draw evicts the one needed next frame. The byte ceiling is
   unchanged: more entries improve locality, not retained-memory authority.
   The admission state is public only so host tests can pin eviction and
   incarnation semantics; page code cannot observe or select any part of it. */
#define SCRIPT_WEBGL_GEOMETRY_CACHE_ENTRY_LIMIT 4u
/* Cache hits the PSP GE may draw from the retained block itself per frame. */
#define SCRIPT_WEBGL_GEOMETRY_DIRECT_DRAW_LIMIT 8u
/* 37 words describe a draw's inputs; a material draw's lit-vertex block
   adds 14 (tag, texture transform, normal view and identity). */
#define SCRIPT_WEBGL_GEOMETRY_CACHE_SIGNATURE_WORDS 52u
#define SCRIPT_WEBGL_GEOMETRY_CACHE_BYTE_LIMIT (64u * 1024u)

typedef struct {
    uint32_t words[SCRIPT_WEBGL_GEOMETRY_CACHE_SIGNATURE_WORDS];
} ScriptWebglGeometryCacheSignature;

typedef struct {
    ScriptWebglGeometryCacheSignature signature;
    size_t bytes;
    uint32_t age;
    bool valid;
    /* A lit material draw's index span, validated when the record was
       admitted: the lowest index, the span's vertices and the indices
       drawn (0: expanded, not indexed). The signature names the index
       buffer's identity and content generation, so a record whose
       signature still matches has the same indices. */
    bool lit_layout;
    uint32_t lit_base;
    uint32_t lit_vertices;
    uint32_t lit_indices;
} ScriptWebglGeometryCacheRecord;

typedef struct {
    uint32_t realm_epoch_high;
    uint32_t realm_epoch_low;
    int64_t canvas_handle;
    uint32_t clock;
    size_t retained_bytes;
    ScriptWebglGeometryCacheRecord
        records[SCRIPT_WEBGL_GEOMETRY_CACHE_ENTRY_LIMIT];
    bool valid;
} ScriptWebglGeometryCacheState;

bool script_runtime_webgl_geometry_cache_admit(
    ScriptWebglGeometryCacheState *state,
    uint32_t realm_epoch_high,
    uint32_t realm_epoch_low,
    int64_t canvas_handle,
    const ScriptWebglGeometryCacheSignature *signature,
    size_t bytes,
    size_t *slot,
    bool *hit,
    bool *reset);

/* The lit layout kept with SIGNATURE's record for this realm and canvas,
   so a recurring lit draw need not rescan its indices: false when no valid
   record has one. Set by the PSP lit path right after it admitted a record
   (SLOT) for a layout it computed. */
bool script_runtime_webgl_geometry_cache_lit_layout(
    const ScriptWebglGeometryCacheState *state,
    uint32_t realm_epoch_high,
    uint32_t realm_epoch_low,
    int64_t canvas_handle,
    const ScriptWebglGeometryCacheSignature *signature,
    uint32_t *base,
    uint32_t *vertices,
    uint32_t *indices);
void script_runtime_webgl_geometry_cache_set_lit_layout(
    ScriptWebglGeometryCacheState *state, size_t slot, uint32_t base,
    uint32_t vertices, uint32_t indices);
/* INDEX rebased into the lit span [BASE, BASE + VERTICES): false when it
   lies outside. A recalled span is keyed by the index buffer's JS-supplied
   identity, not its bytes, so the PSP lit path checks every index. */
bool script_runtime_webgl_lit_span_index(uint32_t base, uint32_t vertices,
                                         uint32_t index, uint16_t *rebased);

/* Host-testable admission rule for the PSP's bounded temporal edge pass.
   It accepts only small finite camera/projection changes and reports whether
   there was enough movement to make a history sample useful. */
bool script_runtime_webgl_temporal_matrix_admit(
    const float previous[16], const float current[16], bool *moved);
bool script_runtime_webgl_temporal_geometry_admit(
    bool has_instance_matrix, bool has_instance_transform);
/* The PSP may keep a non-preserved, fully-cleared depth plane authoritative
   in EDRAM for the frame instead of copying it back to page memory. */
bool script_runtime_webgl_depth_readback_required(
    bool preserve_drawing_buffer, unsigned initial_clear_mask);
/* AA edge storage and GE work are bounded independently from primary
   geometry. Oversized meshes degrade to their ordinary filled draw. */
bool script_runtime_webgl_antialias_edges_admit(
    size_t admitted_indices, size_t requested_indices);
/* Sub-three-pixel compact instances are better represented by their filled
   coverage alone. A smoothed edge on geometry this small toggles as its
   projected radius crosses a pixel boundary, which reads as shimmer rather
   than antialiasing on the PSP panel. */
bool script_runtime_webgl_antialias_radius_admit(
    float projected_radius_squared);

/* Cheap, allocation-free counters for attributing one host evaluation
   boundary. Unlike ScriptResult, this intentionally does not refresh or copy
   the JavaScript-visible diagnostic census. */
typedef struct {
    uint64_t host_compile_total_us;
    uint64_t host_callback_total_us;
    size_t scripts_evaluated;
    size_t dom_mutations;
} ScriptRuntimeTelemetry;

/* The DOM bridge records a small, allocation-free description of mutations
   between host relayout boundaries.  Known layout-only changes can avoid a
   whole-document resource fingerprint walk; resource-sensitive changes still
   request the existing full style/resource pipeline, and ambiguous changes
   retain the conservative fingerprint oracle. */
/* Hydrated acceptance pages can commit just over 64 distinct connected-node
   changes in one author turn after detached-tree coalescing, and
   chatgpt.com's conversation view swaps in 247 in one turn after a send.
   Component pages commit up to about 600 in one batch of promise jobs,
   and each of those overflows cost a full style and image rebuild on the
   page's largest documents. An overflowed journal resets layout reuse (every
   style re-resolves, 90% of them to the same values) and re-derives the image
   table. 640 records are 46,080 bytes per active realm on the PSP (72 each),
   and as much of the owner's stack while one is consumed. */
#define SCRIPT_MUTATION_JOURNAL_LIMIT 640u
#define SCRIPT_MUTATION_BUCKETS 128u
#define SCRIPT_MUTATION_ATTRIBUTE_LIMIT 32u
/* Changed class/id tokens are kept in one pool per journal. StyleX pages
   (chatgpt.com) swap 10-56 atomic classes per class write, so a small
   per-record array went inexact on nearly every connected class change and
   each one restyled its whole subtree and rescanned images. A record holds
   at most TOKEN_LIMIT tokens; a turn at most TOKEN_POOL in all (relocating
   a coalesced record's run consumes more); beyond either the record is
   inexact, which stays conservative. Pool plus 256 records are 18,432
   bytes on the PSP, 3,072 fewer than inline 8-token arrays. */
#define SCRIPT_MUTATION_TOKEN_LIMIT 64u
#define SCRIPT_MUTATION_TOKEN_POOL 1024u
/* Past the journal's records, the subtrees further changes fell in. */
#define SCRIPT_MUTATION_OVERFLOW_ROOT_LIMIT 16u

typedef enum {
    SCRIPT_MUTATION_UNKNOWN = 0,
    SCRIPT_MUTATION_TEXT,
    SCRIPT_MUTATION_INNER_HTML,
    SCRIPT_MUTATION_ATTRIBUTE,
    SCRIPT_MUTATION_INLINE_STYLE,
    SCRIPT_MUTATION_CHILD_LIST,
    /* Pixel-only canvas publication. The DOM and computed style are
       unchanged; navigation may invalidate just the canvas box. */
    SCRIPT_MUTATION_CANVAS,
    /* A script inserted from a detached tree into the real HTML head, or
       removed/reordered within that head, with another element preserving
       head nonemptiness. Captured before detach: navigation need not
       dereference a retired node to classify the layout effect. */
    SCRIPT_MUTATION_HEAD_SCRIPT
} ScriptMutationKind;

/* What a recorded write is: facts the bridge has in hand when it records
   it (its kind, the class of its attribute name, whether it inserted
   detached content), kept as bits so that a reader tests one instead of
   deriving it again from the kind and the name. A fact describes the
   change. It is never a reader's decision, and never a statement about the
   stylesheet: the sheet can change between the write and the read (a style
   source appended in the same turn), so what a selector names is asked of
   the sheet the reader holds.

   A record carries exactly one of the kind and attribute-class bits (the
   writes coalesced into it share kind and name), plus INSERTED. The
   journal's `effects` is the OR over every write since it was last consumed,
   recorded or not, so one test of it skips a whole journal, also past an
   overflow. script_mutation_effects() is the one definition of the table. */
enum {
    /* SCRIPT_MUTATION_TEXT: character data changed. */
    SCRIPT_MUTATION_EFFECT_TEXT = 1u << 0,
    /* SCRIPT_MUTATION_INNER_HTML: an element's children replaced by a parse. */
    SCRIPT_MUTATION_EFFECT_MARKUP = 1u << 1,
    /* SCRIPT_MUTATION_CHILD_LIST: a child inserted, removed or moved. */
    SCRIPT_MUTATION_EFFECT_CHILD_LIST = 1u << 2,
    /* SCRIPT_MUTATION_HEAD_SCRIPT. */
    SCRIPT_MUTATION_EFFECT_HEAD_SCRIPT = 1u << 3,
    /* The record's first write inserted content from a detached tree
       (inserted_from_detached). Only such a record can make content
       transient: a journal without the bit holds no transient record. */
    SCRIPT_MUTATION_EFFECT_INSERTED = 1u << 4,
    /* SCRIPT_MUTATION_UNKNOWN: a change the bridge could not classify. */
    SCRIPT_MUTATION_EFFECT_UNCLASSIFIED = 1u << 5,
    /* SCRIPT_MUTATION_CANVAS: pixels published or a surface (re)made. */
    SCRIPT_MUTATION_EFFECT_CANVAS = 1u << 6,
    /* SCRIPT_MUTATION_INLINE_STYLE: one inline declaration, by property. */
    SCRIPT_MUTATION_EFFECT_INLINE_STYLE = 1u << 7,
    /* SCRIPT_MUTATION_ATTRIBUTE, by the class of the attribute's name: */
    SCRIPT_MUTATION_EFFECT_CLASS = 1u << 8,           /* class */
    SCRIPT_MUTATION_EFFECT_STYLE_ATTRIBUTE = 1u << 9, /* style */
    /* data-tilefinch-focus, the frontend's focus marker. */
    SCRIPT_MUTATION_EFFECT_FOCUS_MARKER = 1u << 10,
    /* Author bookkeeping: data-*, engine state (data-tilefinch*) apart. */
    SCRIPT_MUTATION_EFFECT_AUTHOR_DATA = 1u << 11,
    /* Any other name (id and engine state included), or none. */
    SCRIPT_MUTATION_EFFECT_ATTRIBUTE = 1u << 12
};
/* Every attribute write, whatever the name's class. */
#define SCRIPT_MUTATION_EFFECTS_ATTRIBUTES \
    (SCRIPT_MUTATION_EFFECT_CLASS | SCRIPT_MUTATION_EFFECT_STYLE_ATTRIBUTE \
     | SCRIPT_MUTATION_EFFECT_FOCUS_MARKER \
     | SCRIPT_MUTATION_EFFECT_AUTHOR_DATA | SCRIPT_MUTATION_EFFECT_ATTRIBUTE)
/* A journal the Budget refused: everything may have happened. */
#define SCRIPT_MUTATION_EFFECTS_ALL 0xffffu

typedef struct {
    lxb_dom_node_t *node;
    /* For a removal or move: the connected parent the child left, captured
       while live, so layout can scope the structural change after the child
       has been detached (its own parent pointer is gone) or destroyed (the
       record's node is then NULL). Cleared when that parent is destroyed. */
    lxb_dom_node_t *scope;
    /* For tree and text changes the bridge probed while the change was
       visible (stylesheet_tree_change_has_entries): which :has() entries
       of the journal's plan build (`has_serial`) the writes coalesced here
       can move, so layout notes only those; UINT64_MAX when unknown. */
    uint64_t has_entries;
    ScriptMutationKind kind;
    /* A full-length buffer is a conservative prefix, including when
       distinct long names coalesce. Consumers must not prove a dependency
       absent by comparing it as a complete attribute name. */
    char attribute[SCRIPT_MUTATION_ATTRIBUTE_LIMIT];
    /* For class/id attribute mutations captured with exact before/after
       values: hashes of the classes or ids that changed, so layout can keep
       retained selector answers that no rule can depend on. Other mutations,
       and changes of more tokens than fit, leave `changed_tokens_exact`
       false and stay conservative. */
    /* The run [changed_token_offset, +changed_token_count) of the
       journal's token pool; see script_mutation_record_tokens. */
    uint16_t changed_token_offset;
    /* SCRIPT_MUTATION_EFFECT_* of the writes coalesced here. */
    uint16_t effects;
    /* 1 + the index of a record that inserted detached content which held
       this record's node at every write coalesced here (0 when none, or
       when the writes were not all inside the same insertion). Once that
       insertion is transient, these writes changed content no connected
       element can still see (navigation_reuse_detached_only). */
    uint16_t inside_insert;
    /* One-based chain through earlier mutations in the same bucket. */
    uint16_t previous_in_bucket;
    uint8_t changed_token_count;
    bool changed_tokens_exact : 1;
    /* First child-list record was an insertion from a detached tree. Only
       valid within this journal; never inferred from the final DOM alone. */
    bool inserted_from_detached : 1;
    /* A read installed this record's stylesheet change ahead of the
       relayout (script_runtime_set_sheet_settle_callback): the sheet holds
       it. Cleared when a later write coalesces here. */
    bool sheet_settled : 1;
    /* Some write this record coalesces may change a :has() answer
       (stylesheet_attribute_change_may_affect_has with the exact before and
       after values; always for tree, text and unclassified changes). The
       journal's relational_selector_sensitive is the OR of these, except
       that the focus marker has its own invalidator. */
    bool relational : 1;
    /* The removal that set `scope` took the child from after every element
       sibling: the siblings left kept their positions from the start. */
    bool removed_last : 1;
    /* An inline style write of only box geometry: which images and SVG rasters
       below this element exist and what they draw is as it was. */
    bool keeps_images : 1;
    /* Set by the layout reuse cache's owner: a geometry build applied this
       record while its node was in the document, so the cache holds styles
       resolved with that content present. Content that turns out to be
       transient (inserted and removed within the turn) still owes the
       removal's invalidation, once. */
    bool reuse_seen : 1;
    /* Set by the same owner when it applied this record to the journal's
       `reuse_cache`; cleared here when a later write coalesces into the
       record or rewrites its scope, so only that record is applied again. */
    bool reuse_applied : 1;
    /* This record is exactly one empty focus-marker insertion or removal,
       not a value change or a series of coalesced writes. */
    bool focus_edge : 1;
    /* A tree or text write coalesced here took, brought or filled a form
       control: :checked, :invalid and the like may answer differently for
       elements outside it. Kept once the node itself is gone. */
    bool touches_controls : 1;
} ScriptMutationRecord;

typedef struct {
    ScriptMutationRecord records[SCRIPT_MUTATION_JOURNAL_LIMIT];
    /* One-based indices survive a journal copy. Only the records own nodes. */
    uint16_t node_heads[SCRIPT_MUTATION_BUCKETS];
    size_t count;
    uint32_t tokens[SCRIPT_MUTATION_TOKEN_POOL];
    size_t token_count;
    /* The :has() plan build the records' has_entries index; 0 when none
       did, or when builds were mixed (every summary then means "all"). */
    uint32_t has_serial;
    bool has_serial_mixed;
    /* SCRIPT_MUTATION_EFFECT_* of every write since the last consume, those
       an overflow left without a record included. */
    uint16_t effects;
    /* Once `overflowed`: connected elements whose subtrees hold every
       change the records could not (for a change at an element, its
       parent; for a tree or text change, its parent's parent), merged into
       common ancestors past the limit. Layout restyles those subtrees
       instead of everything. `overflow_roots_lost` when one could not be
       named or a root was later freed: layout then resets. */
    lxb_dom_node_t *overflow_roots[SCRIPT_MUTATION_OVERFLOW_ROOT_LIMIT];
    uint8_t overflow_root_count;
    bool overflow_roots_lost;
    bool overflowed;
    bool resource_rebuild_required;
    /* Why resource_rebuild_required was raised: a stylesheet source
       (<style>, stylesheet or style-preload <link>, <base>) and/or an image
       resource the refresh and additive lanes cannot retire (a removed image,
       an image-bearing inline declaration, a <source> or poster change). */
    bool stylesheet_rebuild_required;
    bool image_rebuild_required;
    /* A detached subtree was freed while no retirement listener observed
       it: native pointers the host retains may now dangle. */
    bool retirement_unobserved;
    bool image_resource_scan_required;
    bool image_resource_refresh_required;
    /* Some selector or ancestor may now show an image the records don't name:
       the next layout says which. */
    bool image_reveal_possible;
    bool conservative_resource_scan;
    bool relational_selector_sensitive;
    /* The layout reuse cache, at the epoch (layout_reuse_cache_epoch), that
       the records marked reuse_applied were applied to; NULL when none,
       and cleared when the plan builds mix. Geometry builds part way
       through the turn and the turn's relayout then apply each record
       once. Zeroed with the journal when it is consumed. */
    const LayoutReuseCache *reuse_cache;
    uint64_t reuse_epoch;
} ScriptMutationJournal;

/* Earliest insertion through end (exclusive) enclosing node. With
   detached_only, connected content is never a temporary probe. */
uint16_t script_mutation_containing_insert(const ScriptMutationJournal *journal,
    const lxb_dom_node_t *node, size_t end, bool detached_only);

/* Whether `length` bytes of `name` are `lower` (lower-case ASCII), letters
   compared without case as attribute names are. Inline and locale-free:
   this runs for every attribute write. */
static inline bool script_mutation_name_has(const char *name,
                                            const char *lower, size_t length)
{
    for (size_t i = 0; i < length; i++) {
        unsigned char c = (unsigned char) name[i];
        if (c >= 'A' && c <= 'Z') c = (unsigned char) (c + ('a' - 'A'));
        if (c != (unsigned char) lower[i]) return false;
    }
    return true;
}

/* The kind and attribute-class fact of one write (the table above).
   `name` is the attribute as written or as a record keeps it (case is
   folded here; a record's truncated name keeps its class, which reads at
   most the first 20 bytes). The bridge calls this once per write and reuses
   the answer for its own focus-marker and style-attribute tests. Most
   names (id, href, aria-*) leave at their first byte. */
static inline uint16_t script_mutation_effects(ScriptMutationKind kind,
                                               const char *name,
                                               size_t length)
{
    switch (kind) {
    case SCRIPT_MUTATION_TEXT: return SCRIPT_MUTATION_EFFECT_TEXT;
    case SCRIPT_MUTATION_INNER_HTML: return SCRIPT_MUTATION_EFFECT_MARKUP;
    case SCRIPT_MUTATION_CHILD_LIST: return SCRIPT_MUTATION_EFFECT_CHILD_LIST;
    case SCRIPT_MUTATION_HEAD_SCRIPT:
        return SCRIPT_MUTATION_EFFECT_HEAD_SCRIPT;
    case SCRIPT_MUTATION_CANVAS: return SCRIPT_MUTATION_EFFECT_CANVAS;
    case SCRIPT_MUTATION_INLINE_STYLE:
        return SCRIPT_MUTATION_EFFECT_INLINE_STYLE;
    case SCRIPT_MUTATION_ATTRIBUTE: break;
    case SCRIPT_MUTATION_UNKNOWN:
    default: return SCRIPT_MUTATION_EFFECT_UNCLASSIFIED;
    }
    if (name == NULL || length < 5u)
        return SCRIPT_MUTATION_EFFECT_ATTRIBUTE;
    switch (name[0]) {
    case 'c': case 'C':
        return length == 5u && script_mutation_name_has(name, "class", 5u)
            ? SCRIPT_MUTATION_EFFECT_CLASS : SCRIPT_MUTATION_EFFECT_ATTRIBUTE;
    case 's': case 'S':
        return length == 5u && script_mutation_name_has(name, "style", 5u)
            ? SCRIPT_MUTATION_EFFECT_STYLE_ATTRIBUTE
            : SCRIPT_MUTATION_EFFECT_ATTRIBUTE;
    case 'd': case 'D': break;
    default: return SCRIPT_MUTATION_EFFECT_ATTRIBUTE;
    }
    if (!script_mutation_name_has(name, "data-", 5u))
        return SCRIPT_MUTATION_EFFECT_ATTRIBUTE;
    if (length < 14u || !script_mutation_name_has(name + 5, "tilefinch", 9u))
        return SCRIPT_MUTATION_EFFECT_AUTHOR_DATA;
    return length == 20u && script_mutation_name_has(name + 14, "-focus", 6u)
        ? SCRIPT_MUTATION_EFFECT_FOCUS_MARKER
        : SCRIPT_MUTATION_EFFECT_ATTRIBUTE;
}

/* The facts a record's own fields give, which is what the bridge set as it
   recorded it. Code that writes a record by hand (tests) sets `effects`
   and ORs it into the journal's with this. */
static inline uint16_t script_mutation_record_effects(
    const ScriptMutationRecord *record)
{
    return (uint16_t) (script_mutation_effects(
                           record->kind, record->attribute,
                           strlen(record->attribute))
                       | (record->inserted_from_detached
                              ? SCRIPT_MUTATION_EFFECT_INSERTED : 0));
}

/* Host-only validation of the facts (TILEFINCH_TRACE_MUTATION_FACTS,
   src/js_runtime/mutation_facts_check.inc), compiled out of the PSP and
   trace-free builds. CHECK holds every record of a journal a reader is
   about to walk against the table; ACTED is a reader saying "the record's
   own fields made me act on it as `effects`", which the record's and the
   journal's bits must then show; WITHIN is below. */
#if !defined(TILEFINCH_NO_TRACE) && !defined(__PSP__)
bool script_mutation_facts_checking(void);
void script_mutation_facts_check(const ScriptMutationJournal *journal,
                                 const char *site);
void script_mutation_facts_acted(const ScriptMutationJournal *journal,
                                 const ScriptMutationRecord *record,
                                 unsigned effects, const char *site);
void script_mutation_facts_within(const ScriptMutationJournal *journal,
                                  unsigned allowed, const char *site);
void script_mutation_facts_skipped(const ScriptMutationJournal *journal,
                                   unsigned effects);
/* A reader skipped a journal for lacking `effects`: no record has them. */
#define SCRIPT_MUTATION_FACTS_SKIPPED(journal, effects, any) \
    do { \
        if (!(any) && script_mutation_facts_checking()) \
            script_mutation_facts_skipped((journal), (effects)); \
    } while (0)
#define SCRIPT_MUTATION_FACTS_CHECK(journal, site) \
    do { \
        if (script_mutation_facts_checking()) \
            script_mutation_facts_check((journal), (site)); \
    } while (0)
#define SCRIPT_MUTATION_FACT_ACTED(journal, record, effects, site) \
    do { \
        if (script_mutation_facts_checking()) \
            script_mutation_facts_acted((journal), (record), (effects), \
                                        (site)); \
    } while (0)
/* A reader about to ask "is every record one of `allowed`": walking the
   records and testing the journal's bits must agree. */
#define SCRIPT_MUTATION_FACTS_WITHIN(journal, allowed, site) \
    do { \
        if (script_mutation_facts_checking()) \
            script_mutation_facts_within((journal), (allowed), (site)); \
    } while (0)
#else
#define SCRIPT_MUTATION_FACTS_SKIPPED(journal, effects, any) ((void) 0)
#define SCRIPT_MUTATION_FACTS_CHECK(journal, site) ((void) 0)
#define SCRIPT_MUTATION_FACT_ACTED(journal, record, effects, site) ((void) 0)
#define SCRIPT_MUTATION_FACTS_WITHIN(journal, allowed, site) ((void) 0)
#endif

/* Whether any write since the last consume was one of `effects`. A journal
   without the bit holds no such record, so a reader that looks for one
   skips the journal whole; exact also past an overflow, since the journal's
   bits count the writes that got no record. */
static inline bool script_mutations_any(const ScriptMutationJournal *journal,
                                        unsigned effects)
{
    const bool any = (journal->effects & effects) != 0;
    SCRIPT_MUTATION_FACTS_SKIPPED(journal, effects, any);
    return any;
}

/* Whether every write since the last consume was one of `effects`. Of a
   COMPLETE journal (script_mutations_trust) this is "every record is one
   of them", which is what its callers ask; past an overflow it also holds
   the writes without a record to the answer. */
static inline bool script_mutations_only(const ScriptMutationJournal *journal,
                                         unsigned effects)
{
    return (journal->effects & ~effects) == 0;
}

/* How far a journal's records can be trusted to be everything that
   changed: the one answer a reader starts from, instead of its own
   selection of the flags above.

     COMPLETE  every change has a record, and every node the turn freed was
               reported, so no record names freed memory;
     ROOTS     the journal overflowed: the changes without a record are
               inside the subtrees of overflow_roots, each still connected;
     UNKNOWN   anything may have changed anywhere: no journal, an overflow
               whose roots could not all be kept, or a freed node nobody
               reported.

   The bridge raises `overflowed` whenever it raises
   `retirement_unobserved`, so "not overflowed" and COMPLETE are the same
   journals; a reader asks for COMPLETE either way. */
typedef enum {
    SCRIPT_MUTATIONS_UNKNOWN,
    SCRIPT_MUTATIONS_ROOTS,
    SCRIPT_MUTATIONS_COMPLETE
} ScriptMutationsTrust;

static inline ScriptMutationsTrust script_mutations_trust(
    const ScriptMutationJournal *journal)
{
    if (journal == NULL || journal->retirement_unobserved)
        return SCRIPT_MUTATIONS_UNKNOWN;
    if (!journal->overflowed) return SCRIPT_MUTATIONS_COMPLETE;
    return journal->overflow_root_count != 0 && !journal->overflow_roots_lost
        ? SCRIPT_MUTATIONS_ROOTS : SCRIPT_MUTATIONS_UNKNOWN;
}

/* Work a journal says the turn still owes before what the page derived
   from the DOM matches it again. Trust is about the records; this is about
   what they, or an overflow, ask for. The relayout plan reads the flags
   themselves, since it schedules each piece of work; every other reader
   asks whether any of the work it cannot stand is owed. */
enum {
    /* resource_rebuild_required: a style source or resource element
       changed. */
    SCRIPT_MUTATIONS_OWE_SOURCES = 1u << 0,
    /* stylesheet_rebuild_required: ... and the sheet has not taken it. The
       bridge raises it only with SOURCES; a settled read clears it alone. */
    SCRIPT_MUTATIONS_OWE_SHEET = 1u << 1,
    /* image_rebuild_required: the image table must be derived again. */
    SCRIPT_MUTATIONS_OWE_IMAGE_TABLE = 1u << 2,
    /* image_resource_scan_required: images to discover. */
    SCRIPT_MUTATIONS_OWE_IMAGE_SCAN = 1u << 3,
    /* image_resource_refresh_required: known images to load or draw again. */
    SCRIPT_MUTATIONS_OWE_IMAGE_REFRESH = 1u << 4,
    /* conservative_resource_scan: the resource consequences could not be
       itemized; the whole document's are compared. Every overflow owes it. */
    SCRIPT_MUTATIONS_OWE_RESOURCE_AUDIT = 1u << 5
};
/* The named needs. A reader names the one it needs; these are the only
   places the flags are combined.

   FOR_STYLE: the installed sheet is the one the DOM's style sources give,
   so a style resolved from it is the page's. A style read does not look at
   the image table, so image work may be owed.
   DISCOVERY: resources the page does not know yet. A refresh of an image it
   already knows is not discovery: the image hold waits for exactly those.
   FOR_LAYOUT: the published layout's boxes stand: nothing to discover and
   no known image about to change its box. */
#define SCRIPT_MUTATIONS_OWE_FOR_STYLE \
    (SCRIPT_MUTATIONS_OWE_SOURCES | SCRIPT_MUTATIONS_OWE_SHEET \
     | SCRIPT_MUTATIONS_OWE_RESOURCE_AUDIT)
#define SCRIPT_MUTATIONS_OWE_DISCOVERY \
    (SCRIPT_MUTATIONS_OWE_SOURCES | SCRIPT_MUTATIONS_OWE_IMAGE_SCAN \
     | SCRIPT_MUTATIONS_OWE_RESOURCE_AUDIT)
#define SCRIPT_MUTATIONS_OWE_FOR_LAYOUT \
    (SCRIPT_MUTATIONS_OWE_DISCOVERY | SCRIPT_MUTATIONS_OWE_IMAGE_REFRESH)

static inline bool script_mutations_owe(const ScriptMutationJournal *journal,
                                        unsigned work)
{
    return ((work & SCRIPT_MUTATIONS_OWE_SOURCES) != 0
            && journal->resource_rebuild_required)
        || ((work & SCRIPT_MUTATIONS_OWE_SHEET) != 0
            && journal->stylesheet_rebuild_required)
        || ((work & SCRIPT_MUTATIONS_OWE_IMAGE_TABLE) != 0
            && journal->image_rebuild_required)
        || ((work & SCRIPT_MUTATIONS_OWE_IMAGE_SCAN) != 0
            && journal->image_resource_scan_required)
        || ((work & SCRIPT_MUTATIONS_OWE_IMAGE_REFRESH) != 0
            && journal->image_resource_refresh_required)
        || ((work & SCRIPT_MUTATIONS_OWE_RESOURCE_AUDIT) != 0
            && journal->conservative_resource_scan);
}

/* A reader's whole question: the records are everything that changed, and
   none of `work` is owed. False without a journal. */
static inline bool script_mutations_exact(const ScriptMutationJournal *journal,
                                          unsigned work)
{
    return script_mutations_trust(journal) == SCRIPT_MUTATIONS_COMPLETE
        && !script_mutations_owe(journal, work);
}

/* A record's exact changed tokens, or NULL when it has none. */
static inline const uint32_t *script_mutation_record_tokens(
    const ScriptMutationJournal *journal, const ScriptMutationRecord *record)
{
    return record->changed_tokens_exact
        ? journal->tokens + record->changed_token_offset : NULL;
}

typedef struct ScriptRuntime ScriptRuntime;
/* Called with a detached subtree root immediately before the runtime frees
   it, while every node in it is still valid. A layout reuse cache that keys
   entries by node pointer evicts the subtree here, which lets removals and
   innerHTML replacements invalidate their scope instead of resetting. */
typedef void (*ScriptNodeRetirementCallback)(void *opaque,
                                             const lxb_dom_node_t *root);
/* Validation-only owner-thread CPU brackets around entire batches. Host and
   ordinary builds refuse measurement and expose zero metrics. */
bool script_runtime_validation_cpu_measure(ScriptRuntime *runtime, bool enabled);
bool script_runtime_validation_cpu_metrics(const ScriptRuntime *runtime,
                                           ScriptRuntimeCpuMetrics *out);

bool script_runtime_timing_metrics(
    const ScriptRuntime *runtime, ScriptRuntimeTimingMetrics *metrics);
void script_runtime_timing_metrics_reset(ScriptRuntime *runtime);
/* Suppress routine checkpoint tracing in a validation timing window, not
   exceptions or failure diagnostics. Shipping/host builds are unaffected. */
void script_runtime_suppress_checkpoint_trace(ScriptRuntime *runtime, bool suppress);

#ifdef TILEFINCH_PSP_VALIDATION_LOG
/* Intrusive native-boundary attribution, enabled explicitly by a validation
   mark. Durations include argument collection and native service, and nest
   inside the page callback. No script-visible hook or shipping counters. */
#define SCRIPT_GAME_AUDIO_NATIVE_COMMANDS 13u
typedef struct {
    uint64_t command_us[SCRIPT_GAME_AUDIO_NATIVE_COMMANDS];
    uint32_t command_calls[SCRIPT_GAME_AUDIO_NATIVE_COMMANDS];
    uint32_t nested_calls;
} ScriptGameAudioNativeMetrics;
void script_runtime_game_audio_native_measure(bool enabled);
void script_runtime_game_audio_native_take(ScriptGameAudioNativeMetrics *metrics);
#if defined(__PSP__)
/* Instances sharing a colored slice when their tints match (on by default);
   off gives every colored instance its own slice, as before. */
void script_runtime_webgl_validation_tint_share(bool enabled);
void script_runtime_webgl_validation_tint_counts(uint64_t *instances,
                                                 uint64_t *slices);
/* Cache hits drawn from the retained block (on by default); off copies
   every hit into the frame's scratch vertices first, as before. */
void script_runtime_webgl_validation_direct_geometry(bool enabled);
void script_runtime_webgl_validation_direct_counts(uint64_t *direct,
                                                   uint64_t *retired);
bool script_runtime_webgl_validation_history(ScriptRuntime *runtime, bool restore);
#endif
#endif

/* Validation diagnostics: what the page's event loop could run now, read
   from native state without entering script. The frame loop samples it
   before it sleeps, so a wait can be told apart from a wait with work due
   (docs/engineering/VALIDATION_RECORDS.md, "Where a frame's time goes").
   Host builds and PSP validation builds only. */
typedef struct {
    size_t timers;             /* timers, frames, messages, platform tasks */
    bool timer_known;          /* the earliest due time below is valid */
    int64_t timer_due_in_us;   /* earliest due minus now; <= 0: due */
    bool timer_frame_callback; /* ... and it is a frame callback (rAF) */
    bool task_known;           /* a timer other than a frame callback... */
    int64_t task_due_in_us;    /* ... its earliest due minus now */
    bool jobs_pending;         /* promise jobs or checkpoint continuations */
    bool cleanup_pending;      /* finalization-registry cleanup tasks */
    size_t responses_ready;    /* fetch responses complete, not delivered */
    size_t requests_in_flight; /* this realm's requests still in transport */
    bool continuation_pending; /* a segmented classic script's next slice */
} ScriptRunnableState;

bool script_runtime_runnable_state(ScriptRuntime *runtime,
                                   ScriptRunnableState *state);

/* Whether the page's event loop has a task it could run right now: a
   microtask checkpoint left pending, a segmented classic script's next
   slice, a due timer task (not a frame callback, which waits for a
   rendering opportunity), or a complete fetch response to deliver. A frame
   loop uses it to start the next turn without waiting for vblank. */
/* Pass NULL for the latency-sensitive ready-only query. Otherwise fold
   each realm's deadline into the caller's maximum sleep in one scan. */
typedef struct {
    unsigned delay_ms;
    bool poll;
    bool cleanup;
} ScriptTaskSchedule;
bool script_runtime_poll_tasks(ScriptRuntime *runtime, ScriptTaskSchedule *schedule);
static inline bool script_runtime_task_runnable(ScriptRuntime *runtime)
{
    return script_runtime_poll_tasks(runtime, NULL);
}
/* Head frame callback's remaining virtual timer-clock milliseconds. This
   native mirror read never invokes author code. Refuses wall-clock wheels,
   ordinary task heads, and unavailable deadlines. */
bool script_runtime_frame_clock_delay_ms(ScriptRuntime *runtime,
                                         unsigned *delay_ms);
uint64_t script_runtime_gc_probe_us(ScriptRuntime *runtime);

/* Temporarily cap newly armed JavaScript watchdog slices to one absolute
   monotonic deadline.  Navigation uses this around parser-blocking work so
   time already spent fetching a script is deducted from that same bounded
   stage.  Passing zero makes the next slice immediately interrupt. */
void script_runtime_limit_execution_for_us(ScriptRuntime *runtime,
                                           uint64_t remaining_us);
void script_runtime_clear_execution_limit(ScriptRuntime *runtime);

#include "tilefinch/media_commands.h"

/* Executable script resources share one cumulative per-realm quota. Static
   and dynamic roots claim their count before reaching the loader, while each
   transitive module is a new executable. Byte reservations bound concurrent
   fetches before cache bodies or network responses are acquired. */
typedef enum {
    SCRIPT_QUOTA_NEW_EXECUTABLE = 0,
    SCRIPT_QUOTA_PRECOUNTED_EXECUTABLE
} ScriptQuotaCountMode;

typedef enum {
    SCRIPT_QUOTA_RESERVE_GRANTED = 0,
    SCRIPT_QUOTA_RESERVE_DEFERRED,
    SCRIPT_QUOTA_RESERVE_REJECTED
} ScriptQuotaReserveResult;

typedef enum {
    SCRIPT_QUOTA_PROGRESS_FAILED = 0,
    SCRIPT_QUOTA_PROGRESS_EXHAUSTED,
    SCRIPT_QUOTA_PROGRESS_PENDING,
    SCRIPT_QUOTA_PROGRESS_SETTLED
} ScriptQuotaProgressResult;

typedef struct {
    size_t reserved_bytes;
    bool active;
} ScriptQuotaReservation;
struct ScriptLazyWebpackPlan;
typedef void (*ScriptSourceLeaseReleaseCallback)(void *opaque);
typedef enum {
    /* No author code ran and ownership stayed with the caller. */
    SCRIPT_LAZY_EVALUATION_FALLBACK = 0,
    /* The transformed registration and its ordinary load event completed. */
    SCRIPT_LAZY_EVALUATION_SUCCEEDED,
    /* Author-visible transformed execution began and then failed. */
    SCRIPT_LAZY_EVALUATION_FAILED
} ScriptLazyEvaluation;
#define SCRIPT_FRAME_MESSAGE_BYTE_LIMIT 65536u
/* A nonempty private byte sidecar is borrowed only for this call. Copy it
   before re-entering script, which can invalidate a sender's typed array. */
typedef bool (*ScriptPostMessageCallback)(void *opaque,
                                          ScriptRuntime *source,
                                          long target_frame_handle,
                                          const char *json,
                                          const char *target_origin,
                                          const char *task_kind,
                                          uint64_t task_sequence,
                                          const uint8_t *key_bytes,
                                          size_t key_length);
/* CSSOM View and getComputedStyle() are synchronous APIs. Embedders with a
   staged parser/layout pipeline provide this narrowly scoped callback so a
   read after author mutation can flush style and layout without re-entering
   JavaScript. */
typedef bool (*ScriptSynchronousLayoutCallback)(void *opaque);
typedef struct {
    /* Absolute module-map request URL. */
    const char *request_url;
    /* Final response/base URL of the referring module. */
    const char *referrer_url;
    /* Effective policy inherited from the referring module response. */
    const char *referrer_policy;
    TilefinchCredentialsMode credentials;
    /* CSP grant inherited from the graph's root script. */
    uint8_t csp_grant;
} ScriptModuleLoadRequest;
typedef struct {
    char *source;
    size_t source_length;
    /* Absolute final response URL. The runtime keeps the requested URL as the
       QuickJS/module-map identity and uses this URL only as the module base and
       import.meta.url. Both strings remain owned by the loader until release. */
    char *response_url;
    /* Normalized policy selected from the final response only. Empty means
       that the referring module's effective policy remains inherited. */
    char response_referrer_policy[BROWSER_MODULE_REFERRER_POLICY_LIMIT];
    /* The response's Cache-Control carried no-store: the module runs, but
       its compiled bytecode is not kept. */
    bool response_no_store;
} ScriptModuleLoadResult;
typedef bool (*ScriptModuleLoadCallback)(void *opaque,
                                         const ScriptModuleLoadRequest *request,
                                         ScriptModuleLoadResult *result);
typedef void (*ScriptModuleFreeCallback)(void *opaque,
                                         ScriptModuleLoadResult *result);
typedef void (*ScriptModuleOpaqueDestroyCallback)(void *opaque);
/* Module scripts require a JavaScript MIME essence; missing and generic text
   types fail even without X-Content-Type-Options. Parameters are ignored. */
bool script_module_mime_type_allowed(const char *content_type);
/* Compiles one bounded classic script without evaluating it. The returned
   compiler artifact is Budget-owned and remains only an optional accelerator;
   callers must retain the source as the authoritative fallback. The input is
   an exact byte span and need not have a readable trailing NUL. */
bool script_compile_classic_bytecode(
    Budget *budget, const char *source, size_t source_length,
    const char *source_url, size_t maximum_bytecode_length,
    unsigned char **bytecode, size_t *bytecode_length);
/* Classify an HTML script type attribute without assuming NUL termination.
   Empty/whitespace and JavaScript MIME values are classic; `module` is the
   module keyword. Matching is ASCII-case-insensitive. */
bool script_type_attribute_classify(
    const char *type, size_t length, bool *module);
/* A 304 inherits the stored representation MIME only when the response omits
   Content-Type. Any supplied conflicting/non-JavaScript type fails closed. */
bool script_module_revalidated_mime_allowed(
    const char *cached_content_type, const char *response_content_type);
/* Child-frame runtimes have independent documents and origins from the
   top-level document realm. */
typedef enum {
    SCRIPT_DOCUMENT_SCOPE_TOP_LEVEL = 0,
    SCRIPT_DOCUMENT_SCOPE_CHILD_FRAME
} ScriptDocumentScope;

/* `dual-domain-ms-call-v2`: deterministic wall and monotonic observations
   return their current realm-local millisecond and then advance only that
   domain by one. Stable timestamp samples are counted but do not advance the
   monotonic domain. Event-loop advances add their explicit elapsed_ms to both
   domains before callbacks. QuickJS watchdog polls never affect page-visible
   time. */
#define SCRIPT_DETERMINISTIC_CLOCK_CONTRACT "dual-domain-ms-call-v2"
#define SCRIPT_DETERMINISTIC_FIXED_WALL_CLOCK_CONTRACT \
    "fixed-origin-wall-observed-monotonic-v1"
#define SCRIPT_DETERMINISTIC_CLOCK_CALL_QUANTUM_MS UINT64_C(1)
#define SCRIPT_DETERMINISTIC_CLOCK_MAX_HOST_ELAPSED_MS UINT64_C(60000000)
#define SCRIPT_DETERMINISTIC_CLOCK_MAX_SOURCE_EVENTS UINT64_C(1000000)
#define SCRIPT_DETERMINISTIC_CLOCK_MAX_DOMAIN_ELAPSED_MS \
    (SCRIPT_DETERMINISTIC_CLOCK_MAX_HOST_ELAPSED_MS \
     + SCRIPT_DETERMINISTIC_CLOCK_MAX_SOURCE_EVENTS)
#define SCRIPT_DETERMINISTIC_CLOCK_EVIDENCE_SCOPE "top-level-realm-v1"
#define SCRIPT_DETERMINISTIC_REPLAY_ENVIRONMENT \
    "deterministic-hermetic-v3"
#define SCRIPT_DETERMINISTIC_REPLAY_SEED_SOURCE "trace-origin-ms-v1"
#define SCRIPT_DETERMINISTIC_CONFIGURED_SEED_SOURCE "configured-u64-v1"
#define SCRIPT_DETERMINISTIC_ENTROPY_CONTRACT \
    "splitmix64-url-scope-v1"
#define SCRIPT_DETERMINISTIC_PERFORMANCE_ENTRIES \
    "normalized-navigation-v2"
#define SCRIPT_DETERMINISTIC_INTL_SURFACE "bounded-en-us-utc-v1"

typedef enum {
    SCRIPT_CLOCK_SOURCE_DATE_NOW = 0,
    SCRIPT_CLOCK_SOURCE_DATE_FUNCTION,
    SCRIPT_CLOCK_SOURCE_DATE_CONSTRUCTOR,
    SCRIPT_CLOCK_SOURCE_PERFORMANCE_NOW,
    SCRIPT_CLOCK_SOURCE_PERFORMANCE_MARK,
    SCRIPT_CLOCK_SOURCE_PERFORMANCE_MEASURE,
    SCRIPT_CLOCK_SOURCE_ANIMATION_TIMELINE,
    SCRIPT_CLOCK_SOURCE_IDLE_DEADLINE_TIME_REMAINING,
    SCRIPT_CLOCK_SOURCE_ANIMATION_FRAME,
    SCRIPT_CLOCK_SOURCE_EVENT_TIMESTAMP,
    SCRIPT_CLOCK_SOURCE_INTERSECTION_OBSERVER,
    SCRIPT_CLOCK_SOURCE_IDLE_CALLBACK_START,
    SCRIPT_CLOCK_SOURCE_COUNT
} ScriptDeterministicClockSource;

typedef struct {
    uint64_t date_now;
    uint64_t date_function;
    uint64_t date_constructor;
    uint64_t performance_now;
    uint64_t performance_mark;
    uint64_t performance_measure;
    uint64_t animation_timeline;
    uint64_t idle_deadline_time_remaining;
    uint64_t animation_frame;
    uint64_t event_timestamp;
    uint64_t intersection_observer;
    uint64_t idle_callback_start;
} ScriptDeterministicClockSourceCounts;

typedef struct {
    uint64_t seed;
    uint64_t clock_origin_ms;
    uint64_t host_elapsed_ms;
    uint64_t wall_elapsed_ms;
    uint64_t monotonic_elapsed_ms;
    uint64_t wall_observations;
    uint64_t monotonic_observations;
    uint64_t monotonic_samples;
    ScriptDeterministicClockSourceCounts sources;
    bool fixed_wall_clock;
} ScriptDeterministicReplayDiagnostics;

/* A top-level navigable's name (HTML's browsing context name), owned by the
   navigation session so that window.name outlives the document that set it.
   The navigation clears it when a top-level document of another site
   replaces the one that set it (script_window_name_enter). A name longer
   than SCRIPT_WINDOW_NAME_LIMIT bytes stays with its document and is not
   carried to the next one. */
#define SCRIPT_WINDOW_NAME_LIMIT (32u * 1024u)
typedef struct ScriptWindowName {
    Budget *budget;
    char *value;
    size_t length;
    /* The schemeful site of the document that last set or kept it. */
    char site[320];
} ScriptWindowName;
/* Prepares `name` for a top-level document at `url`: a document of another
   site starts with an empty name. */
void script_window_name_enter(ScriptWindowName *name, const char *url);
bool script_window_name_store(ScriptWindowName *name, const char *value,
                              size_t length);
void script_window_name_release(ScriptWindowName *name);

/* Whether a realm may load fonts of its own: false while web fonts are off
   or refused. For the main document it also says how far the faces of its
   rules are. */
typedef struct {
    bool main_document;
    /* A face was newly asked for (stylesheet_use_web_font). */
    bool asked;
    /* The rest is set. */
    bool known;
    /* A layout with other faces than the last may still come. */
    bool pending;
    /* The faces text uses, a bit for each slot. */
    uint64_t used;
} ScriptAuthorFonts;
typedef bool (*ScriptAuthorFontsCallback)(void *opaque,
                                          ScriptAuthorFonts *fonts);

typedef struct {
    BrowserSession *session;
    /* Borrowed immutable application faces used by Canvas 2D. A NULL set is
       valid for standalone/test runtimes and retains the bounded metric
       fallback in the JavaScript facade. */
    const FontSet *fonts;
    /* Borrowed policy for author-supplied fonts. NULL keeps the standalone
       realm's default. Rechecked before fetch, decode and use. */
    ScriptAuthorFontsCallback author_fonts;
    void *author_fonts_opaque;
    /* As script_runtime_set_node_retirement_callback(), in place before the
       document's own scripts run: creation may already evaluate them. */
    ScriptNodeRetirementCallback node_retirement;
    void *node_retirement_opaque;
    /* Immutable top-level document URL for network partitioning. Child
       runtimes receive their embedder's top-level URL, not their own URL. */
    const char *top_level_url;
    /* Optional borrowed page-wide scheduler domain from the same Budget. The
       runtime retains it for its lifetime; standalone runtimes lazily create
       a private bounded domain only if asynchronous network work begins. */
    struct FetchSchedulerDomain *fetch_scheduler_domain;
    /* Borrowed current cascade for CSS.supports() during bootstrap-time
       author execution. Deferred parsers may attach it before scripts run. */
    const Stylesheet *stylesheet;
    ViewportContext viewport;
    ScriptExecutionPolicy execution_policy;
    Canvas2DLimits canvas_2d;
    /* Zero keeps the 1 MiB preload and default canvas image-source ceilings.
       A nonzero limit can extend imports but not destination surfaces. */
    size_t maximum_detached_image_bytes;
#ifdef TILEFINCH_MULTITOUCH
    bool multitouch;
#endif
#ifdef TILEFINCH_WINDOW_ACTIONS
    bool offer_new_windows;
#endif
    /* Zero selects the bounded standalone defaults. Navigation supplies the
       same limits used by its parser-oriented document script pipeline. */
    size_t maximum_scripts;
    size_t maximum_script_bytes;
    size_t maximum_script_file_bytes;
    bool defer_document_scripts;
    /* A navigation will publish layout after its early script callbacks.
       Standalone realms have no layout owner and must not wait for it. */
    bool expect_navigation_layout;
    /* The page's owner loads its frames; without it the bootstrap keeps a
       frame's document to itself. */
    bool frames_owned;
    /* The owner says when the resources of the page are in
       (script_runtime_settle_load); without it the load event follows
       DOMContentLoaded at once. */
    bool load_owned;
    /* Host-test seam for deterministic transport fakes. Production and lab
       callers must leave this false: native realm primitives are otherwise
       installed non-writable, non-configurable, and non-enumerable. */
    bool allow_test_network_primitive_overrides;
    /* Host-test seam: build the realm without the bootstrap's test-only
       probes, as the shipping PSP build always does. Ignored there. */
    bool omit_test_probes;
    /* Host-test seam: build the realm from the shipping PSP build's copy of
       the bootstrap, without its test-probe regions (src/bootstrap/
       README.md), and without the probes, as omit_test_probes. Only host
       builds with the test suite enabled carry this copy. */
    bool shipping_bootstrap_copy;
    /* Build the realm without the interface snapshot: the browser's own
       script then reads the built-ins as the page left them. Host tests
       that inject a fault by replacing a built-in set it; the PSP app's
       boot.cfg `interface_snapshot=0` reaches every realm through
       TILEFINCH_JS_INTERFACE_SNAPSHOT instead. */
    bool interface_snapshot_disabled;
    /* Trusted audio backend selection, not a page-visible capability. Browser
       configuration selects native slots; zero-initialized standalone callers
       retain the reference JavaScript implementation for differential tests.
       Shipping PSP builds omit the reference and always use native slots. */
    bool game_audio_internal_slots;
    /* Applied only after trusted browser bootstrap evaluation. */
    bool dynamic_code_disabled;
    ScriptDocumentScope document_scope;
    /* Policy-filtered referrer which created this document. This is distinct
       from referrer_policy, which governs requests the new document emits. */
    const char *document_referrer;
    /* Monotonic start of the navigation which created this Window, in the
       same process clock domain as tilefinch_platform_monotonic_time_us().
       Zero selects runtime creation for standalone and synthetic realms. */
    uint64_t navigation_started_us;
    const char *referrer_policy;
    /* Borrowed for the runtime's lifetime: the top-level navigable's name,
       read and written by window.name. NULL keeps the name in the realm
       (a frame's, set with script_runtime_set_window_name). */
    ScriptWindowName *window_name;
    /* The address Location shows when it is not the document URL that gives
       the realm its origin and base: about:srcdoc, about:blank, a blob: or
       data: address. NULL otherwise. */
    const char *location_href;
} ScriptRuntimeOptions;
void script_runtime_set_author_fonts(ScriptRuntime *runtime,
                                     ScriptAuthorFontsCallback fonts,
                                     void *opaque);
/* The face of the FontFace object with this number, NULL when it is gone. */
const FontFace *script_runtime_author_font(const ScriptRuntime *runtime,
                                           uint32_t number);

/* Lab-only repeatability hook. It affects JavaScript entropy sources for
   subsequently-created runtimes; production/live callers leave it disabled.
   Each realm's stream is derived from the numeric seed, its serialized
   document URL, and its top-level/child-frame scope, so creation order and
   unrelated runtime scheduling cannot alter replay entropy. */
void script_runtime_configure_deterministic_replay(bool enabled,
                                                   unsigned long long seed);
/* Live views can cap timer advances without changing the time origin
   of public animation callbacks. Scripted steps instead own both clocks.
   Deterministic replay always uses its recorded performance timeline. */
typedef enum {
    SCRIPT_TIMERS_ELAPSED,
    SCRIPT_TIMERS_WALL,
    SCRIPT_TIMERS_SCRIPTED
} ScriptTimerClock;
void script_runtime_configure_timer_clock(ScriptTimerClock clock);
/* Pure, allocation-free reference for the native
   `splitmix64-url-scope-v1` derivation. Exposing the initial state keeps lab
   capture tooling and C/JavaScript conformance vectors pinned to one exact
   byte-level contract without exposing mutable runtime state. The URL must
   already be the exact canonical serialized HTTP(S) URL; invalid,
   non-canonical, or overlong input returns zero. V1 intentionally gives
   same-URL sibling realms of the same scope the same stream because no stable
   frame-tree identity is yet available; creation order is never used. */
uint64_t script_runtime_deterministic_entropy_state_v1(
    uint64_t seed, const char *serialized_document_url,
    ScriptDocumentScope scope);
/* Returns a stable snapshot only for a successfully-created deterministic
   runtime. Before uint64_t saturation, each domain elapsed value is its host
   elapsed value plus the advancing observations assigned to that domain;
   stable monotonic samples are accounted separately. */
bool script_runtime_deterministic_replay_diagnostics(
    const ScriptRuntime *runtime,
    ScriptDeterministicReplayDiagnostics *diagnostics);
/* Returns only numeric scheduler liveness state. No timer callbacks,
   arguments, URLs, or page values cross this diagnostic seam. */
bool script_runtime_scheduler_snapshot(
    ScriptRuntime *runtime, ScriptSchedulerSnapshot *snapshot);
/* Opt-in RAM-only history. Enabling is idempotent; ordinary runtimes allocate
   no history. The captured bootstrap function cannot be replaced by authors.
   The private JSON observer changes JSON.parse identity, but preserves its
   arguments, receiver, return value and exception; it does not see aliases
   captured before enablement. It is diagnostic, not ordinary browsing. */
#if !defined(__PSP__)
bool script_runtime_xhr_diagnostics(
    ScriptRuntime *runtime, bool enable, ScriptXHRDiagnostics *snapshot);
/* Trusted local diagnostic source only, never called for ordinary browsing.
   A function expression receives (parsedValue, originalParse); only a numeric
   category in [0, SCRIPT_PRIVATE_OUTCOME_COUNT) crosses the reporting boundary.
   Source is limited to 16 KiB and no parser values are retained by native code. */
bool script_runtime_private_outcome_classifier(
    ScriptRuntime *runtime, const char *source, size_t length);
/* Explicit local diagnostic sampling only: bounded 13-bit stage masks. */
unsigned script_runtime_private_probe(ScriptRuntime *runtime, bool failures);
/* The bootstrap modules a realm built with shipping_bootstrap_copy took
   from the shipping copy; 0 for any other realm. */
size_t script_runtime_shipping_bootstrap_modules(const ScriptRuntime *runtime);
#endif

typedef struct {
    bool selected_native;
    bool lazy_installed;
    bool native_present;
    bool failed;
} ScriptGameAudioStatus;

/* Read-only, allocation-free observation; never triggers lazy installation.
   Call only on the runtime's owner thread with a live runtime, outside
   execution/retirement/destruction. This is not a cross-thread query and
   supplies no synchronization or lifetime protection. Returns false for a
   NULL runtime/output, zeroing any provided output for a NULL runtime.
   native_present alone is not success: failed initialization may retain an
   arena until teardown. Native success also requires selected_native,
   lazy_installed, and !failed. */
bool script_runtime_game_audio_status(
    const ScriptRuntime *runtime, ScriptGameAudioStatus *status);

ScriptRuntime *script_runtime_create(PocDocument *document, Budget *budget,
                                     size_t js_memory_limit,
                                     unsigned timeout_ms,
                                     const char *document_url,
                                     ScriptResult *result);
/* Repairs host pointers after an embedding struct containing an unchanged
   document/runtime pair is moved. This is allocation-free and does not run
   author JavaScript or invalidate still-valid DOM handles. */
void script_runtime_relocate_document_storage(ScriptRuntime *runtime,
                                              PocDocument *document);
/* Replaces body children without running author code. Existing JavaScript
   wrappers keep detached subtrees alive; unretained handles, mutation targets,
   script states, and native control state retire before Lexbor frees nodes.
   Parsed script elements in the replacement are inert, matching innerHTML. */
bool script_runtime_replace_document_body(
    ScriptRuntime *runtime, PocDocument *document,
    const char *markup, size_t length);
/* The same for any element of the runtime's document: native recovery that
   replaces author children (static shell fallbacks) must not free nodes a
   wrapper still names, or the bridge frees them a second time when that
   wrapper dies. Matches DocumentInnerHtmlReplaceCallback with the runtime
   as `opaque`. */
bool script_runtime_replace_element_inner_html(
    ScriptRuntime *runtime, PocDocument *document, lxb_dom_node_t *element,
    const char *markup, size_t length);
typedef enum {
    SCRIPT_RUNTIME_COLLECT_FIRST_GC = 0,
    SCRIPT_RUNTIME_COLLECT_SECOND_GC,
    SCRIPT_RUNTIME_COLLECT_TRIM,
    SCRIPT_RUNTIME_COLLECT_PHASE_COUNT
} ScriptRuntimeCollectPhase;
/* One allocation-free collection phase. The two QuickJS graph passes remain
   indivisible, but callers can put a frame/input boundary between them and
   the allocator trim. */
size_t script_runtime_collect_and_trim_phase(
    ScriptRuntime *runtime, ScriptRuntimeCollectPhase phase);
size_t script_runtime_collect_and_trim(ScriptRuntime *runtime);
/* For a boundary that collects only in case garbage is waiting: collect and
   trim once the realm has allocated an amortized step since its last
   collection, so a second boundary soon after the first does not mark the
   same graph again. When no collection is due it still returns the pool's
   cached free blocks to the page Budget. Returns the bytes collect-and-trim
   or the pool trim released. */
size_t script_runtime_collect_and_trim_when_due(ScriptRuntime *runtime);
/* An idle realm gives its garbage back to the page Budget for another realm
   of the page: once its heap has grown an amortized step since its last
   collection, one collection and then its cached pool blocks. Returns the
   Budget bytes freed. Call only between the realm's tasks. */
size_t script_runtime_collect_idle(ScriptRuntime *runtime);
/* Remaining active QuickJS heap allowance. Unlike the browser Budget this
   excludes allocator cache capacity and reflects JS_SetMemoryLimit(). */
size_t script_runtime_heap_remaining(const ScriptRuntime *runtime);
/* Bytes the realm's QuickJS heap currently holds. */
size_t script_runtime_heap_used(const ScriptRuntime *runtime);
/* Memory-study diagnostics (TILEFINCH_MEMORY_DIAGNOSTICS builds; see
   docs/engineering/VALIDATION_RECORDS.md, "Memory make-up"). Bytes are
   Budget charges, headers included, unless named heap_*. */
typedef struct {
    size_t heap_used;             /* QuickJS malloc_size now */
    size_t heap_limit;
    size_t heap_after_bootstrap;  /* malloc_size once the bootstrap ran */
    size_t budget_after_bootstrap;/* pool + source store then */
    size_t pool_requested;        /* bytes QuickJS asked the pool for */
    size_t pool_budget_bytes;     /* all the realm's pool holds */
    size_t pool_header_bytes;     /* pool + Budget headers, live blocks */
    size_t pool_live_blocks;
    size_t pool_cached_blocks;
    size_t pool_cached_bytes;     /* idle blocks in the class caches */
    size_t pool_slack_bytes;      /* class rounding of the live blocks */
    size_t source_entries;
    size_t source_text_bytes;
    size_t source_held_bytes;     /* function-source store, Budget bytes */
    size_t source_plain_bytes;
    size_t net_buffer_bytes;      /* EventSource/WebSocket/loader buffers */
    size_t classic_queue_count;   /* deferred classic bytecode stores */
    size_t classic_queue_source_bytes;
    size_t classic_queue_bytes;   /* the queue array itself */
    size_t memory_rescue_bytes;
    size_t bridge_table_bytes;    /* DOM handle slot table, wrapper cache */
    size_t wrappers;
} ScriptRuntimeMemorySplit;
bool script_runtime_memory_split(const ScriptRuntime *runtime,
                                 ScriptRuntimeMemorySplit *split);
/* Returns the realm's cached free QuickJS pool blocks to the page Budget;
   returns the bytes released. A child frame's realm does so after its
   bootstrap and again once its document has loaded. */
size_t script_runtime_trim_pool(ScriptRuntime *runtime);
/* The compact jsmem-census / jsmem-row record (tools/jsmem_report.py) of
   this realm, through the validation log on a PSP. Builds with the heap
   census compiled in only (host lab, PSP validation). */
void script_runtime_heap_detail_census(ScriptRuntime *runtime,
                                       const char *reason);
/* Raise the realm's QuickJS limit by `additional` bytes, not past
   `ceiling`. The heap is charged to the page budget, which stays the
   authority; this only lets a realm whose budget has room keep loading
   code. False when already at the ceiling. */
bool script_runtime_grow_heap_limit(ScriptRuntime *runtime,
                                    size_t additional, size_t ceiling);
/* O(1) monotonic count of actual allocator refusals for this realm. */
/* In builds with tracing compiled out, advances and input dispatch refresh
   only what the page loop acts on; ScriptResult's diagnostic counters are
   refreshed at load boundaries and failures. Call this before reporting
   them. */
void script_runtime_refresh_result(ScriptRuntime *runtime,
                                   ScriptResult *result);
size_t script_runtime_heap_rejections(const ScriptRuntime *runtime);
/* Monotonic: the heap rejections above plus allocations the limit admitted
   but the shared page Budget refused (either one throws "out of memory"),
   and the page Budget's refusals of a response the realm had to take. */
size_t script_runtime_allocation_refusals(const ScriptRuntime *runtime);
/* HTML's map of preloaded resources, for classic scripts: keeps the
   completed response of the document's <link rel=preload as=script> under
   its preload key (url, destination "script", mode, credentials mode) with
   the link's integrity metadata (NULL or empty: none). The first
   dynamically inserted classic script with the same key consumes it, as
   HTML's "consume a preloaded resource" does, instead of fetching the URL
   again. The caller has already authorized the response for a script
   (CORS, MIME); the runtime takes its own reference to body. False when
   nothing was kept (no room, a duplicate key, or out of memory). */
/* Entries the map has room for: one for each preload a navigation keeps
   (NAVIGATION_PRELOAD_LIMIT), so none of them is fetched a second time. */
#define SCRIPT_PRELOADED_SCRIPT_LIMIT 24u
/* Bytes of READY bodies the map may hold at once, and of the responses a
   navigation holds for the map before the realm exists. HTML sets no
   bound; login.live.com's bundle is 1.02 MiB. */
#define SCRIPT_PRELOADED_SCRIPT_BYTE_LIMIT (2u * 1024u * 1024u)
/* csp_policies, here and below: how many of the document's CSP policies
   existed when the preload's request was made. A policy a later <meta>
   adds never saw its URL or redirects, so no consumer takes it then. */
bool script_runtime_offer_preloaded_script(
    ScriptRuntime *runtime, const char *url, TilefinchRequestMode mode,
    TilefinchCredentialsMode credentials, const char *integrity,
    BrowserSharedBody *body, size_t length, const char *response_url,
    const char *content_type, uint8_t csp_policies);
/* Takes over the navigation's in-flight preload request_id on scheduler,
   which must outlive the realm: the key gets a pending entry that its
   first consumer waits for, as HTML's "consume a preloaded resource" does
   with a response that is not yet available. False when nothing was
   taken; the caller still owns the request. */
bool script_runtime_adopt_preload_request(
    ScriptRuntime *runtime, struct FetchScheduler *scheduler,
    uint64_t request_id, const char *url, TilefinchRequestMode mode,
    TilefinchCredentialsMode credentials, uint8_t csp_grant,
    uint8_t csp_policies, const char *integrity);
/* The same for a module preload (<link rel=modulepreload>, the scanner's
   <script type=module src>): a CORS request the navigation made with
   initiator_url and top_level_url, taken only when initiator_url has this
   realm's document origin (a same-document URL change keeps it) and
   top_level_url is its top-level URL: Sec-Fetch-Site, cookies and the
   module HTTP cache key depend on those alone. The first module fetch with
   the same key takes the request (script_runtime_take_module_preload). */
bool script_runtime_adopt_module_preload_request(
    ScriptRuntime *runtime, struct FetchScheduler *scheduler,
    uint64_t request_id, const char *url,
    TilefinchCredentialsMode credentials, uint8_t csp_grant,
    uint8_t csp_policies, const char *integrity, const char *initiator_url,
    const char *top_level_url);
/* A parser-inserted module script's or an import's use of an adopted
   module preload still in flight: the request id, on *scheduler, that the
   caller now owns (to wait for and take, its response checked as the
   fetch's own), of the entry with key url, mode "cors" and credentials,
   whose integrity metadata is the fetch's (integrity[0..integrity_length),
   none for none) and whose CSP grant admits nothing csp_grant would not;
   0 for none (also when its request is gone). A completed one is in the
   module HTTP cache unless it was redirected. */
uint64_t script_runtime_take_module_preload(
    ScriptRuntime *runtime, const char *url,
    TilefinchCredentialsMode credentials, const char *integrity,
    size_t integrity_length, uint8_t csp_grant,
    struct FetchScheduler **scheduler);
/* Whether an import with this key would take one (without taking it):
   the module prefetcher leaves its URL to that request. */
bool script_runtime_module_preload_pending(
    ScriptRuntime *runtime, const char *url,
    TilefinchCredentialsMode credentials, uint8_t csp_grant);
/* Cancels and drops the adopted requests still in flight; before the
   realm is retired while their scheduler lives on. */
void script_runtime_cancel_preload_requests(ScriptRuntime *runtime);
/* A preload response taken by a parser-inserted script. */
typedef struct {
    BrowserSharedBody *body;
    size_t length;
    /* NULL when the response came from the request URL. */
    char *response_url;
    /* The preload's response failed its own integrity metadata: the
       script's fetch is a network error (no body). */
    bool network_error;
} ScriptPreloadedResponse;
/* HTML's "consume a preloaded resource" for a parser-inserted classic
   script: Fetch consults the map for every request, so the entry with the
   script's key is taken when the script has no integrity metadata or the
   preload's (integrity, integrity_length, as written). An entry still in
   flight is waited for, up to timeout_ms, then cancelled. True moves the
   response to out; script_runtime_preloaded_response_release frees it. */
bool script_runtime_consume_preloaded_script(
    ScriptRuntime *runtime, const char *url, TilefinchRequestMode mode,
    TilefinchCredentialsMode credentials, const char *integrity,
    size_t integrity_length, long timeout_ms, ScriptPreloadedResponse *out);
void script_runtime_preloaded_response_release(
    ScriptRuntime *runtime, ScriptPreloadedResponse *response);
/* Memory pressure: drops unconsumed preload responses until about needed
   bytes are free. Allocates nothing; returns the bytes freed (a body the
   HTTP cache still shares frees nothing). */
size_t script_runtime_release_preloaded_scripts(ScriptRuntime *runtime,
                                                size_t needed);
/* Before a script is refused for memory: the releases the heap growth hook
   makes before it refuses growth (optional caches, then the image responses
   the realm parked for adoption (fetch_scheduler_park), the cached bodies
   of classic scripts, unconsumed preload responses, and, with
   `include_store`, function text no uncompiled function needs), until about
   `needed` more Budget bytes are free. The body of a running script is
   kept. Allocates no QuickJS heap; returns the Budget bytes freed. */
size_t script_runtime_reclaim_for_admission(ScriptRuntime *runtime,
                                            size_t needed, bool include_store);
size_t script_runtime_reclaim_source_store(ScriptRuntime *runtime,
                                           size_t needed);
/* At most what script_runtime_reclaim_for_admission() could free now. */
size_t script_runtime_admission_reclaimable(const ScriptRuntime *runtime,
                                            bool include_store);
/* script_runtime_heap_reachable() once `budget_freed` more Budget bytes are
   free. */
size_t script_runtime_heap_reachable_after_release(
    const ScriptRuntime *runtime, size_t budget_freed);
/* Fixed numeric diagnostics only; never includes script or account text. */
void script_runtime_last_allocation_refusal(const ScriptRuntime *runtime,
    size_t *old_bytes, size_t *new_bytes, size_t *live_bytes);
/* Let the realm's heap limit follow memory pressure instead of a fixed
   size: the limit set at creation becomes a floor, an allocation past it
   raises the limit while at least `page_reserve` bytes of the page Budget
   stay free for DOM, layout, paint and images, never past `ceiling`, and
   growth is returned when later collections show it unused. */
void script_runtime_enable_heap_growth(ScriptRuntime *runtime,
                                       size_t ceiling, size_t page_reserve);
/* Heap an allocation could still obtain: what remains under the current
   limit plus the growth memory pressure would still grant. Refusal and
   exhaustion decisions use this; "collect first" triggers keep using
   script_runtime_heap_remaining so a realm collects before it grows. */
size_t script_runtime_heap_available(const ScriptRuntime *runtime);
/* The same, as if script text kept outside the heap (the function-source
   store, docs/engineering/SCRIPT_MEMORY.md) were still in it: what admission and
   loading-pressure decisions use, so moving text out of the heap leaves
   which scripts a page admits as it was, and the room it frees goes to
   the scripts the page already runs. */
size_t script_runtime_heap_admission_available(const ScriptRuntime *runtime);
/* The heap a compile could actually reach after `budget_taken_first` more
   bytes of the page Budget are taken (a source copy made before it), with
   stored function text counted as in the heap, once (the store's own
   Budget bytes are already out of the free Budget). Unlike
   script_runtime_heap_available it follows js_rt_heap_growth_hook's
   arithmetic: headroom under the current limit is reachable only as far
   as the Budget backs it, and growth only from Budget beyond the growth
   reserve and that headroom. Script admission (inline, external and
   module scripts, module imports) decides on it. */
size_t script_runtime_heap_reachable(const ScriptRuntime *runtime,
                                     size_t budget_taken_first);
/* The same with nothing taken first and stored function text not counted:
   the heap an allocation could actually obtain now. Dynamic-script
   admission decides on it (it never counted that text). */
size_t script_runtime_heap_obtainable(const ScriptRuntime *runtime);
/* The memory stop rule's reclaim (navigation_judge_realm_memory): give
   the page Budget back what admission reclaims (optional caches, script
   bodies, preloaded scripts, stored function text), then the session's
   cached responses, until `wanted` bytes of usable heap are backed. Only
   when that much can actually be backed by more page Budget; the realm's
   hard heap ceiling cannot be reclaimed. */
void script_runtime_reclaim_heap_headroom(ScriptRuntime *runtime,
                                          size_t wanted);
/* Deferred classic bytecode stores (js_module_loader.c). One idle turn:
   serializes the oldest queued compile into the session's classic table;
   returns whether a queued store was handled. Only between scripts, from
   idle work. The store counters are copied into `result` (the realm's
   snapshot; no script turn need follow). */
bool script_runtime_store_pending_bytecode(ScriptRuntime *runtime,
                                           ScriptResult *result);
/* Discards every queued store (counted as dropped, with `reason` in the
   census ledger). Teardown does this. */
void script_runtime_drop_pending_bytecode(ScriptRuntime *runtime,
                                          const char *reason);
/* Teardown: stores queued compiles, oldest first, while their sources total
   at most `source_budget` bytes, and drops the rest. */
#define SCRIPT_BYTECODE_TEARDOWN_FLUSH_BYTES (256u * 1024u)
void script_runtime_flush_pending_bytecode(ScriptRuntime *runtime,
                                           size_t source_budget);
size_t script_runtime_pending_bytecode_count(const ScriptRuntime *runtime);
/*
 * Whole classic script bodies give way when the page realm needs room to
 * grow (js_rt_heap_growth_hook), before growth is refused: first the
 * bodies the response cache alone holds, then the body of the script that
 * is running, which was compiled before it started (QuickJS keeps its own
 * copies of whatever text it still needs). They are only source the page
 * has compiled; each costs at most a revisit a refetch, and the compiled
 * bytecode is kept apart, by source digest.
 */
typedef void (*ScriptSourceReleaseFn)(void *opaque);
/* Offers the next external classic evaluation a way to release its source
   while it runs. The callback must only free (it runs inside an
   allocation). The offering caller must withdraw it after the evaluation
   returns; withdraw reports whether the source was released (the caller's
   pointer to it is then dangling). */
void script_runtime_offer_source_release(ScriptRuntime *runtime,
                                         ScriptSourceReleaseFn release,
                                         void *opaque);
bool script_runtime_withdraw_source_release(ScriptRuntime *runtime);

/* A safe point between tasks: queued stores give their compiles' function
   trees back to the page once idle work could no longer store them (less
   heap available than the store would need), and all of them once the
   realm has been refused heap growth. Returns how many it dropped. */
size_t script_runtime_release_pending_bytecode_for_heap(
    ScriptRuntime *runtime, bool growth_refused);

/*
 * Heavy pages (include/tilefinch/script_admission.h). The realm weighs the
 * author script it loads: every external, module and dynamic script it
 * compiles counts, and a dynamic script of at least SCRIPT_HEAVY_UNIT_BYTES
 * counts from the moment its body arrives. With the ASK policy, once the
 * page is a heavy empty shell or the waiting scripts cannot fit, those big
 * dynamic scripts wait (complete, but not run) until
 * script_runtime_answer_heavy(); smaller scripts keep running. REFUSE
 * fails them with an error event instead, as a script that did not load.
 * RUN, the default, never holds anything; the state is still reported.
 */

/* Below this much reachable heap, a page whose scripts were already refused
   memory is running low (script_heavy_state_low_on_memory). */
#define SCRIPT_HEAVY_LOW_MEMORY_BYTES (2u * 1024u * 1024u)
/* Whether the page's scripts are running low on memory: something was
   refused for memory and little is left. Little left alone is not enough:
   a page that fills its heap to the reserve and loads every script it asks
   for (a bbc.co.uk article: 65 scripts, 0.8 MB admission headroom) has
   nothing to warn about. */
bool script_heavy_state_low_on_memory(const ScriptHeavyState *state);

void script_runtime_set_heavy_policy(ScriptRuntime *runtime,
                                     ScriptHeavyPolicy policy);
/* Counts `bytes` of author source this realm is about to compile; called by
   the loaders for external and module scripts. */
void script_runtime_note_script_source(ScriptRuntime *runtime, size_t bytes,
                                       size_t largest_unit_bytes);
bool script_runtime_heavy_state(ScriptRuntime *runtime,
                                ScriptHeavyState *state);
/* Records a script refused because it is too large for the page: over the
   per-script source ceiling, or its compile cannot fit the heap. Such a
   page is over the best case (SCRIPT_HEAVY_CLASS_OVER). */
void script_runtime_note_oversized_script(ScriptRuntime *runtime,
                                          size_t bytes);
/* Records that one of the page's scripts was refused memory: skipped or
   not compiled because its working set did not fit (ScriptHeavyState's
   memory_refusals). */
void script_runtime_note_memory_refusal(ScriptRuntime *runtime);
/* Measures the text the server sent once the page commits, before later
   author scripts change it (navigation commit). */
void script_runtime_heavy_commit(ScriptRuntime *runtime);
/* Memory rescue for a committed top-level page. Once armed, the first time
   the realm's heap is refused more memory the runtime copies the body as it
   stands then, without its scripts (bounded by the body snapshot limit,
   from the page Budget, at most SCRIPT_MEMORY_RESCUE_CAPTURES times per
   realm). An app that runs out of memory often tears the server-rendered
   page down in the same task (React unmounts its root on an uncaught
   error), so this is the last moment the content still exists. The
   navigation pump takes the copy after each turn: it restores it when the
   turn ended with the body degraded, and frees it otherwise. */
#define SCRIPT_MEMORY_RESCUE_CAPTURES 3u
void script_runtime_arm_memory_rescue(ScriptRuntime *runtime);
/* Moves the copy taken since the last call (if any) into `snapshot`; the
   caller destroys it. */
bool script_runtime_take_memory_rescue(ScriptRuntime *runtime,
                                       DocumentBodySnapshot *snapshot);
/* Run (true) or refuse (false) the scripts waiting now and any later big
   ones on this page. Returns false when nothing was waiting. */
bool script_runtime_answer_heavy(ScriptRuntime *runtime, bool run);
/*
 * Heavy scripts in child frames (script_admission.h): one answer per page
 * load for all its frames, kept apart from the page's own answer (a
 * frame's bot check answered "Not now" does not refuse the page's own
 * later scripts, and "Start" does not start them) and from the site's
 * "always" allowance. A frame's realm takes the top-level realm's policy
 * and its frame answer as it is created, then weighs each of its classic
 * and dynamic scripts of at least SCRIPT_HEAVY_UNIT_BYTES by size alone.
 * A dynamic one waits like a top-level one. A parser or deferred one
 * cannot wait in the middle of the frame's load, so the loader stops there
 * (SCRIPT_HEAVY_FRAME_HOLD) without running it. A frame with no earlier
 * scripts may be loaded again from its kept response; otherwise its live
 * realm and document resume in place so earlier effects do not repeat.
 * A refused script fails with an error event, as one that did not load.
 */
typedef enum {
    SCRIPT_HEAVY_FRAME_RUN = 0,
    SCRIPT_HEAVY_FRAME_REFUSE,
    SCRIPT_HEAVY_FRAME_HOLD
} ScriptHeavyFrameVerdict;
/* Whether TOP, the top-level realm, would ask about a frame's big script
   now: the ASK policy, its frames not yet answered. */
bool script_runtime_heavy_frames_ask(const ScriptRuntime *top);
/* Records the page's answer for its frames on TOP (frame realms created
   from now on take it; live ones are answered with
   script_runtime_answer_heavy). */
void script_runtime_answer_heavy_frames(ScriptRuntime *top, bool run);
/* CAN_HOLD: the frame kept its response, so a parser or deferred big
   script may stop its load to wait; without it such a script runs. */
void script_runtime_heavy_frame_begin(ScriptRuntime *frame,
                                      const ScriptRuntime *top,
                                      bool can_hold);
/* For a parser or deferred classic script of `bytes` about to run. */
ScriptHeavyFrameVerdict script_runtime_heavy_frame_verdict(
    ScriptRuntime *runtime, size_t bytes);
/* A frame realm's part of its page's heavy state, without measuring it:
   its big dynamic scripts waiting for the answer and the scripts it
   refused. */
void script_runtime_heavy_frame_counts(const ScriptRuntime *runtime,
                                       size_t *waiting_scripts,
                                       size_t *waiting_bytes,
                                       size_t *refused_scripts);
/* The frame's load stopped at a script waiting for the answer; `bytes` is
   its size. */
bool script_runtime_heavy_frame_held(const ScriptRuntime *runtime,
                                     size_t *bytes);
/* A frame can be rebuilt only if no earlier script completed. */
bool script_runtime_heavy_frame_replay_safe(const ScriptRuntime *runtime);
/* A held script has not executed. Undo its committed source bytes and any
   executable slots that the interrupted plan reserved but did not use. */
bool script_runtime_heavy_frame_rollback_quota(ScriptRuntime *runtime,
                                               size_t slots, size_t bytes);
/* Print and clear the sampling profile (no-op unless profiling is on). */
void script_runtime_profile_report(ScriptRuntime *runtime, const char *label);
/* Deterministic work of one realm (its QuickJS runtime and worker realms)
   for the tilefinch-work record: plain counts, cumulative since the realm
   was created, identical for identical execution; never timings. The
   first eight follow the engine's JS_WORK_* order. Returns the mask
   (1u << index) of counters this build or realm does not count (they read
   0): CALLS needs a PSP_BROWSER_JS_CALL_COUNTS or PSP_BROWSER_JS_OP_COUNTS
   engine, BYTECODE_OPS and FLOAT64_BOXES a PSP_BROWSER_JS_OP_COUNTS one,
   and NATIVE_CALLS the sampling profiler (natives are wrapped only while
   it runs). */
enum {
    SCRIPT_WORK_UNITS,            /* interrupt-poll budget consumed */
    SCRIPT_WORK_POLLS,
    SCRIPT_WORK_GC_RUNS,
    SCRIPT_WORK_CALLS,
    SCRIPT_WORK_BYTECODE_OPS,
    SCRIPT_WORK_FLOAT64_BOXES,
    SCRIPT_WORK_LAZY_COMPILES,    /* lazy bodies compiled on first call */
    SCRIPT_WORK_LAZY_BYTES,
    SCRIPT_WORK_NATIVE_CALLS,     /* profiled host natives called */
    SCRIPT_WORK_ATTRIBUTE_WRITES, /* native setAttribute calls */
    SCRIPT_WORK_ALLOCS,           /* QuickJS malloc + realloc calls */
    SCRIPT_WORK_ALLOC_BYTES,      /* bytes those requested */
    SCRIPT_WORK_SOURCE_BYTES,     /* script source admitted to the realm */
    SCRIPT_WORK_MODULE_COMPILES,  /* modules compiled from source */
    SCRIPT_WORK_MODULE_RESTORES,  /* modules restored from cached bytecode */
    SCRIPT_WORK_DOM_MUTATIONS,    /* native DOM mutations */
    SCRIPT_WORK_MUTATION_RECORDS, /* MutationRecords queued for observers */
    SCRIPT_WORK_OBSERVER_VISITS,  /* observers examined per routed mutation */
    SCRIPT_WORK_COUNT
};
uint32_t script_runtime_work_counters(const ScriptRuntime *runtime,
                                      uint64_t work[SCRIPT_WORK_COUNT]);
/* The `limit` most-called profiled natives, by calls then registration
   order; returns how many were written (0 unless natives_counted). */
/* Per-opcode dispatch counts of the page realm's engine (op-count builds
   only; returns 0 entries otherwise): names[i]/counts[i] for opcode byte
   i, capacity at least 256. Diagnostic: the opcode mix of a journey. */
size_t script_runtime_opcode_counts(const ScriptRuntime *runtime,
                                    const char **names, uint64_t *counts,
                                    size_t capacity);
size_t script_runtime_work_top_natives(const ScriptRuntime *runtime,
                                       size_t limit, const char **names,
                                       uint64_t *calls);
/* Opt-in allocator census for work marks: the page realm's QuickJS pool
   per-class traffic as `tilefinch-js-pool:` lines (host and validation
   builds; see budget_quickjs_pool_report_traffic). */
void script_runtime_report_pool_traffic(const ScriptRuntime *runtime,
                                        const char *label, FILE *output);
typedef struct {
    size_t floor;
    size_t limit;
    size_t peak_limit;
    size_t grown;
    size_t raises;
    size_t pregrows;           /* raises ahead of need, for GC headroom */
    size_t refusals;
    size_t returns;
    size_t source_committed;   /* script source admitted to the realm */
    size_t source_limit;       /* its current (possibly raised) total */
    size_t source_raises;
    size_t refused_bytes;     /* last refused request's shortfall */
    uint8_t refused_reason;   /* 1 page reserve, 2 ceiling, 3 spare */
    size_t lazy_compile_failures;
    size_t reentrant_checkpoints;  /* microtask checkpoints left to the
                                      outer, empty-stack checkpoint */
    /* Collections: all, those the allocation threshold ran, the most in
       one advance and in one microtask checkpoint, starved collections
       (less than an amortized step left), automatic collection backed off
       for the rest of an advance, and total collection time (timed builds;
       0 in shipping builds). */
    size_t collections;
    size_t threshold_collections;
    size_t max_advance_collections;
    size_t max_checkpoint_collections;
    size_t pacing_starved;
    size_t pacing_backoffs;
    uint64_t collection_us;
} ScriptHeapGrowth;
void script_runtime_heap_growth(const ScriptRuntime *runtime,
                                ScriptHeapGrowth *growth);
/* Full collections spent checking whether the boot window can be returned. */
size_t script_runtime_boot_window_checks(const ScriptRuntime *runtime);
/* Functions this realm compiled lazily (JS_SetLazyFunctionThreshold):
   deferred without bytecode, and compiled since on their first call. */
void script_runtime_lazy_function_counts(const ScriptRuntime *runtime,
                                         size_t *deferred, size_t *compiled);
/* Whether the last script evaluation to return (an inline script, an
   external classic or module script, a lazy webpack registration) failed
   at the script's own exception: a throw, or a SyntaxError, that the window
   error event reported. False for a success and for the browser's own
   failures: out of memory, a watchdog interrupt, a compile admission
   refusal, an engine failure. */
bool script_runtime_last_script_author_error(const ScriptRuntime *runtime);
/* Inline bootstraps can expand DOM-embedded state independently of source
   length. This returns the bounded reserve selected from the configured heap
   ceiling; it never changes that ceiling. */
size_t script_runtime_inline_execution_reserve(
    const ScriptRuntime *runtime, size_t source_length);
void script_runtime_bound_allocator_cache(ScriptRuntime *runtime,
                                          size_t small_class_limit,
                                          size_t large_class_limit);
bool script_runtime_commit_same_document(ScriptRuntime *runtime,
                                         const char *url,
                                         const char *old_url,
                                         ScriptResult *result);
typedef enum {
    SCRIPT_HISTORY_REPLACE, SCRIPT_HISTORY_PUSH, SCRIPT_HISTORY_MOVE
} ScriptHistoryAction;
typedef bool (*ScriptHistoryCallback)(void *opaque, ScriptHistoryAction action,
                                      uint32_t position, const char *url, int *scroll_y);
/* Resolve from the published native cursor. A NULL target only asks
   for the length; URL storage is borrowed until the next mutation. */
typedef struct {
    uint32_t position;
    const char *url;
    /* history.state as an earlier realm of this document left it, in the
       realm's own encoding, or NULL. */
    const char *state;
} ScriptHistoryTarget;
/* The lookup's answer for a step that leaves this document. The page learns
   that the entry exists, never its address. */
#define SCRIPT_HISTORY_OTHER_DOCUMENT 2u
typedef enum {
    SCRIPT_VISIT_NAVIGATE, SCRIPT_VISIT_RELOAD, SCRIPT_VISIT_TRAVERSE
} ScriptVisitKind;
/* Before the document's first script: how the visit began, how many entries
   history will have once it commits, and the state of a revisited entry. */
void script_runtime_seed_history(ScriptRuntime *runtime, ScriptVisitKind visit,
                                 unsigned length, uint32_t position,
                                 const char *state, const char *from, bool replace);
/* The encoded state of the entry at `position`, owned by the runtime's
   Budget; *state is NULL for none. False when the realm has nothing newer
   than what it was given. */
bool script_runtime_history_state(ScriptRuntime *runtime, uint32_t position,
                                  char **state);
/* The step of a pending navigation that history.go() asked for; 0 for one
   with an address. */
int script_runtime_navigation_delta(const ScriptRuntime *runtime);
typedef unsigned (*ScriptHistoryLookup)(void *opaque, int delta, ScriptHistoryTarget *target);
void script_runtime_relocate_history_opaque(ScriptRuntime *runtime, void *opaque);
void script_runtime_bind_history(ScriptRuntime *runtime,
                                 ScriptHistoryCallback callback,
                                 ScriptHistoryLookup lookup, void *opaque);
bool script_runtime_restore_same_document(ScriptRuntime *runtime,
                                          uint32_t position,
                                          const char *url,
                                          const char *old_url,
                                          bool *restore_view,
                                          ScriptResult *result);
ScriptRuntime *script_runtime_create_with_session(
    PocDocument *document, Budget *budget, size_t js_memory_limit,
    unsigned timeout_ms, const char *document_url,
    BrowserSession *session, ScriptResult *result);
ScriptRuntime *script_runtime_create_configured(
    PocDocument *document, Budget *budget, size_t js_memory_limit,
    unsigned timeout_ms, const char *document_url,
    const ScriptRuntimeOptions *options, ScriptResult *result);
ScriptRuntime *script_runtime_create_deferred(
    PocDocument *document, Budget *budget, size_t js_memory_limit,
    unsigned timeout_ms, const char *document_url,
    BrowserSession *session, ScriptResult *result);
bool script_runtime_evaluate_inline(ScriptRuntime *runtime,
                                    lxb_dom_node_t *script_node,
                                    bool module, ScriptResult *result);
bool script_runtime_block_inline_tracker(ScriptRuntime *runtime, lxb_dom_node_t *node);
typedef enum {
    SCRIPT_INLINE_DATA_FALLBACK = 0,
    SCRIPT_INLINE_DATA_APPLIED,
    SCRIPT_INLINE_DATA_FAILED
} ScriptInlineDataEvaluation;
/* Allocation-free shape check for the inline-data evaluator below. It is
   intentionally only a candidate test: callers must still handle FALLBACK
   because the strict JSON parser remains authoritative. */
bool script_runtime_inline_data_candidate(
    lxb_dom_node_t *script_node, size_t *source_bytes);
/* Applies a deliberately narrow classic-script subset without invoking the
   JavaScript compiler: up to eight window/globalThis, `var`, or bare global
   property assignments whose values are strict JSON objects or arrays.
   Ambiguous syntax returns FALLBACK without author-visible effects; APPLIED
   and FAILED are terminal. */
ScriptInlineDataEvaluation script_runtime_evaluate_inline_data(
    ScriptRuntime *runtime, lxb_dom_node_t *script_node);
/* Refreshes Window named properties from the currently parsed DOM without
   retaining wrappers for unrelated descendants. Parser-driven loaders call
   this immediately before each author script so earlier markup is visible. */
bool script_runtime_refresh_named_properties(ScriptRuntime *runtime);
/* The parser has ended and deferred or module scripts are about to run: the
   document becomes interactive. Without them finish_loading does it. */
bool script_runtime_finish_parsing(ScriptRuntime *runtime);
bool script_runtime_finish_loading(ScriptRuntime *runtime,
                                   ScriptResult *result);
/* The window's load event waits for images, frames, scripts and sheets the
   document asked for before it, but no longer than a short limit. The owner
   calls settle on each turn while waits says so; `pending` is what the owner
   itself still loads. False when the dispatch failed. */
bool script_runtime_waits_for_load(const ScriptRuntime *runtime);
bool script_runtime_settle_load(ScriptRuntime *runtime, bool pending,
                                ScriptResult *result);
/* True while author work that can still change the committed document is
   queued. This includes bounded timers/network/script tasks, a partially
   drained QuickJS job checkpoint, and a continued classic-script slice. */
bool script_runtime_has_pending_author_work(ScriptRuntime *runtime);
/* Queued startup script work that should precede optional resource reflows.
   Timers and ordinary in-flight fetches are deliberately excluded. */
bool script_runtime_has_pending_startup_scripts(ScriptRuntime *runtime);
/* True when a newly queued message task may enter this realm. A message
   handler's bounded microtask checkpoint (or a continued classic script)
   must finish before the next message task for the same realm begins. */
bool script_runtime_message_dispatch_ready(ScriptRuntime *runtime);
/* Parser and native DOM owners call this after mutations which bypass the JS
   bridge so the next baseURI/resource preparation observes the live tree. */
void script_runtime_invalidate_document_base(ScriptRuntime *runtime);
/* The Content-Security-Policy of the realm's current document. Loaders that
   outlive a document commit must read it here, not keep a pointer into the
   document they were created for: a transactional commit moves the
   candidate document and frees its storage. */
const TilefinchContentSecurityPolicy *script_runtime_content_security_policy(
    const ScriptRuntime *runtime);
/* Copies the current same-document URL after history.push/replaceState.
   Loader owners use this instead of the navigation's original URL when a
   later parser/deferred script resolves a relative resource. */
bool script_runtime_copy_document_url(
    const ScriptRuntime *runtime, char *output, size_t output_size);
bool script_runtime_copy_top_level_url(
    const ScriptRuntime *runtime, char *output, size_t output_size);
/* Returns the realm's lazily-created bounded network scheduler view. The
   runtime owns the view and its retained domain; loader contexts may borrow it
   until runtime destruction, including across document replacement. */
struct FetchScheduler *script_runtime_fetch_scheduler(
    ScriptRuntime *runtime);
void script_runtime_set_module_loader(
    ScriptRuntime *runtime, ScriptModuleLoadCallback load,
    ScriptModuleFreeCallback release, void *opaque);
void script_runtime_set_module_loader_owned(
    ScriptRuntime *runtime, ScriptModuleLoadCallback load,
    ScriptModuleFreeCallback release, void *opaque,
    ScriptModuleOpaqueDestroyCallback destroy_opaque);
/* The installed loader's opaque when `load` is the installed callback. */
void *script_runtime_module_loader_opaque(
    const ScriptRuntime *runtime, ScriptModuleLoadCallback load);
/* child_context irreversibly changes the realm to child scope before its
   fallible global setup. parent_same_origin controls whether that child may
   replace the exposed parent.postMessage property; a cross-origin child gets
   the callable cross-origin surface but assignment raises SecurityError.
   top_is_parent is true only for a direct child of the top-level document;
   nested children receive distinct parent/top WindowProxy surfaces and route
   top.postMessage to the actual top realm. The callback/opaque become
   callable only after setup succeeds. A child realm rejects a later child_context=false
   configuration. */
bool script_runtime_configure_messaging(
    ScriptRuntime *runtime, bool child_context, bool parent_same_origin,
    bool child_opaque_origin, bool top_is_parent,
    ScriptPostMessageCallback callback, void *opaque);
/* Notify the frame owner of source assignments, including a same-URL retry.
   Shares the messaging owner's lifetime and relocation. No script dispatch. */
typedef void (*ScriptFrameSourceCallback)(void *, ScriptRuntime *, long);
void script_runtime_watch_frame_sources(ScriptRuntime *runtime,
                                        ScriptFrameSourceCallback callback);
/* What a script put into one of its document's frames other than through
   the src and srcdoc attributes, which the owner reads itself. */
typedef enum {
    /* The blank document the realm made for the frame and reported. */
    SCRIPT_FRAME_BLANK,
    /* The attributes again, for a frame that came back into the document. */
    SCRIPT_FRAME_ATTRIBUTES,
    /* `body` is the document: written, or a blob's text. */
    SCRIPT_FRAME_DOCUMENT,
    /* A request for `url`; a form's, and a form's POST with `body`. */
    SCRIPT_FRAME_GET,
    SCRIPT_FRAME_FORM,
    SCRIPT_FRAME_POST
} ScriptFrameNavigationKind;
/* One Budget allocation that holds its strings too: budget_free frees it. */
typedef struct ScriptFrameNavigation {
    struct ScriptFrameNavigation *next;
    long handle;
    ScriptFrameNavigationKind kind;
    /* The document may not be told of the frame's load: it wrote into the
       frame while handling that event. */
    bool mute;
    /* Fetches the document again, whatever its address. */
    bool reload;
    bool offered;
    /* `body` comes from a data: URL, so its origin is opaque. */
    bool opaque;
    /* The frame's own document asked for it, and its policies are checked. */
    bool own;
    bool own_opaque;
    /* That document's referrer policy (tilefinch_referrer_policy_code). */
    uint8_t own_referrer_policy;
    /* The address of that document. */
    const char *initiator;
    const char *url;
    const char *content_type;
    const char *body;
    size_t body_length;
} ScriptFrameNavigation;
/* The handle of a navigation of the realm's own frame. */
#define SCRIPT_FRAME_SELF (-1L)
/* The largest document or payload a script can hand to a frame. */
#define SCRIPT_FRAME_DOCUMENT_LIMIT (8u * 1024u * 1024u)
ScriptFrameNavigation *script_frame_navigation_create(
    Budget *budget, ScriptFrameNavigationKind kind, const char *url,
    const char *initiator, const char *content_type, const char *body, size_t body_length);
/* The frames' navigations wait in the realm, the latest of each, until its
   owner takes them. A realm no page owns (a unit test's) keeps none. */
bool script_runtime_frame_navigations_wait(const ScriptRuntime *runtime);
ScriptFrameNavigation *script_runtime_take_frame_navigation(
    ScriptRuntime *runtime, long handle);
/* Hands a navigation to the frame of `handle`, in place of one waiting. */
void script_runtime_queue_frame_navigation(ScriptRuntime *runtime,
                                           long handle,
                                           ScriptFrameNavigation *navigation);
/* Marks those waiting now; `offered` then drops the ones still untaken,
   which name no frame of the document. */
void script_runtime_offer_frame_navigations(ScriptRuntime *runtime);
void script_runtime_drop_frame_navigations(ScriptRuntime *runtime,
                                           bool offered);
/* Native loaders use this immutable realm property when deriving credentials
   and CORS origins for parser-inserted and module scripts. */
bool script_runtime_origin_is_opaque(const ScriptRuntime *runtime);
/* Updates only the already-configured native callback opaque after an
   embedding owner move; no JavaScript setup or callback is performed. */
void script_runtime_relocate_messaging_opaque(ScriptRuntime *runtime,
                                              void *opaque);
bool script_runtime_dispatch_message(ScriptRuntime *runtime,
                                     const char *json,
                                     const char *source_origin,
                                     long source_frame_handle,
                                     ScriptResult *result);
bool script_runtime_dispatch_message_with_keys(ScriptRuntime *runtime,
                                               const char *json,
                                               const char *source_origin,
                                               long source_frame_handle,
                                               const uint8_t *key_bytes,
                                               size_t key_length,
                                               ScriptResult *result);
/* True only after a connected author mutation committed but the native
   document-index refresh failed. The incumbent layout may then contain stale
   DOM pointers and must not remain published. */
bool script_runtime_document_refresh_failed(const ScriptRuntime *runtime);
#if !defined(__PSP__)
void script_runtime_test_refuse_next_document_refresh(void);
void script_runtime_test_mark_document_refresh_failed(
    ScriptRuntime *runtime);
#endif
bool script_runtime_set_frame_window_state(ScriptRuntime *runtime,
                                           long frame_handle, bool active,
                                           bool same_origin,
                                           bool opaque_origin,
                                           const char *committed_url,
                                           bool document_committed,
                                           ScriptResult *result);
/* Adopts a committed child document's CSP eval decision for the parent-side
   realm behind that frame's contentWindow. Native only: no script can ask. */
void script_runtime_set_frame_dynamic_code(ScriptRuntime *runtime,
                                           long frame_handle, bool allowed);
void script_runtime_report_memory(ScriptRuntime *runtime, FILE *output);
/* Emits one fixed-size phase/realm census without evaluating author code or
   forcing collection. Suitable for high-water and pre-teardown PSP logging. */
void script_runtime_report_roots(ScriptRuntime *runtime, FILE *output,
                                 const char *phase, const char *realm,
                                 long realm_handle);
void script_runtime_intersection_recheck(ScriptRuntime *runtime);
/* Re-evaluate retained MediaQueryList listeners after viewport/layout state
   becomes authoritative. A realm without listeners makes this a cheap no-op. */
void script_runtime_media_recheck(ScriptRuntime *runtime);
/* Reconcile parser-owned DOM insertions with JavaScript MutationObservers
   before the next parser-blocking script executes, then perform the required
   microtask checkpoint. */
bool script_runtime_parser_mutation_checkpoint(ScriptRuntime *runtime);
/* Run at most one due non-rendering timer task between parser deliveries.
   Network completions and rendering tasks retain their normal owner turns. */
bool script_runtime_parser_timer_runnable(ScriptRuntime *runtime);
bool script_runtime_parser_timer_checkpoint(ScriptRuntime *runtime);
bool script_runtime_evaluate_diagnostic(ScriptRuntime *runtime,
                                        const char *source,
                                        const char *source_url,
                                        ScriptResult *result);
/* Trusted synchronous observation between runtime turns. Uses normal compile
   and watchdog bounds, but does not drain jobs/continuations, refresh the DOM,
   force collection or take a full telemetry snapshot. Only clipboard output
   is refreshed in the copied result; other counters retain their current state.
   Callers own the supplied source's side effects: this is not a sandbox or a
   guarantee that explicitly invoked author callbacks cannot run. */
bool script_runtime_evaluate_probe(ScriptRuntime *runtime,
                                   const char *source,
                                   const char *source_url,
                                   ScriptResult *result);
#if !defined(__PSP__) || defined(TILEFINCH_PSP_VALIDATION_LOG)
/* Trusted validation predicate already compiled in the page realm. Uses the
   normal watchdog but neither compiles source nor drains pending jobs. Names
   are bounded to 96 bytes; explicit predicate side effects remain the caller's
   responsibility, just as with evaluate_probe. */
bool script_runtime_call_boolean_probe(ScriptRuntime *runtime,
                                       const char *function_name,
                                       bool *matched);
/* Validation only: copy an own, non-accessor 32-bit typed-array data packet
   without evaluating page code. Refuses proxies, detached/short views and
   pending exceptions. The fixed packet name is not a browser API. */
#define SCRIPT_VALIDATION_FRAME_WORD_LIMIT 96u
bool script_runtime_copy_validation_frame_words(
    ScriptRuntime *runtime, uint32_t *words, size_t count,
    uint64_t *performance_origin_us);
#endif
#if defined(__PSP__) && defined(TILEFINCH_PSP_VALIDATION_LOG)
/* Post-window only: report bounded native phase records, refusing captures
   with overflow, unbalanced scopes or failed clocks. Never called per frame. */
bool script_runtime_validation_phase_report(ScriptRuntime *runtime, FILE *out);
#endif
typedef struct {
    bool measured;
    bool cache_hit;
    bool cache_validated;
    bool timing_allowed;
    /* 0 unknown, 1 HTTP/1.0, 2 HTTP/1.1, 3 HTTP/2. */
    uint8_t next_hop_protocol;
    uint32_t name_lookup_us;
    uint32_t connect_us;
    uint32_t appconnect_us;
    uint32_t first_byte_us;
    uint32_t total_us;
    uint32_t encoded_body_bytes;
    uint32_t decoded_body_bytes;
    /* Zero means that the filtered response status is unavailable/opaque. */
    uint16_t response_status;
    /* Borrowed for the duration of record_resource_timing_details(). */
    const char *content_type;
} ScriptResourceTiming;
typedef struct {
    bool measured;
    bool response_complete;
    bool encoded_body_bytes_measured;
    uint64_t response_start_us;
    uint64_t response_end_us;
    uint32_t name_lookup_us;
    uint32_t connect_us;
    uint32_t appconnect_us;
    uint32_t first_byte_us;
    uint32_t total_us;
    uint32_t encoded_body_bytes;
    uint32_t decoded_body_bytes;
    uint16_t response_status;
    /* Borrowed for the duration of record_navigation_timing(). */
    const char *next_hop_protocol;
    const char *content_type;
} ScriptNavigationTiming;
bool script_runtime_record_resource_timing(ScriptRuntime *runtime,
                                           const char *url,
                                           const char *initiator_type);
bool script_runtime_record_resource_timing_details(
    ScriptRuntime *runtime, const char *url, const char *initiator_type,
    const ScriptResourceTiming *timing);
/* Updates the one retained PerformanceNavigationTiming entry. Values are
   relative to the creating navigation's monotonic start and unknown fields
   remain zero; this never appends a second navigation entry. */
bool script_runtime_record_navigation_timing(
    ScriptRuntime *runtime, const ScriptNavigationTiming *timing);
long script_runtime_node_handle(ScriptRuntime *runtime,
                                lxb_dom_node_t *node);
/* Weak snapshots are generation-safe but do not retain a detached subtree.
   Use them for controller/layout and script-discovery frontiers. */
long script_runtime_node_weak_handle(ScriptRuntime *runtime,
                                     lxb_dom_node_t *node);
void script_runtime_node_handle_release(ScriptRuntime *runtime, long handle);
/* The native side wrote or removed the pointer-state MARKER on NODE: journals
   it like any attribute change, one that may show images. */
void script_runtime_note_pointer_marker(ScriptRuntime *runtime,
                                        lxb_dom_node_t *node,
                                        const char *marker);
/* O(handle-table capacity), allocation-free admission check used before a
   native DOM transaction that will require one new provenance handle: a free
   or reusable slot, or a growth step the table may take now. No author code
   runs between this check and registration. */
bool script_runtime_node_handle_capacity_available(
    const ScriptRuntime *runtime);
/* Resolves only a still-live generation-tagged native handle.  The check does
   not dereference a caller-retained DOM pointer, so snapshots remain safe
   after destructive author mutations invalidate and free their old nodes. */
lxb_dom_node_t *script_runtime_node_handle_resolve(
    const ScriptRuntime *runtime, long handle);
/* Resolves a weak snapshot only while its generation is live and the node is
   still connected to a document. Discovery frontiers must use this rather
   than retaining a raw DOM pointer across author-script turns. */
lxb_dom_node_t *script_runtime_node_handle_resolve_connected(
    const ScriptRuntime *runtime, long handle);
/* The document's focus moved since the last call, by script or by input:
   the SCRIPT_FOCUS_* bits, 0 when it did not. *HANDLE is the focused
   element's, 0 when focus was withdrawn. */
enum {
    SCRIPT_FOCUS_MOVED = 1u,
    /* focus({preventScroll: true}): do not bring it into view. */
    SCRIPT_FOCUS_KEEPS_SCROLL = 2u
};
unsigned script_runtime_take_focus_news(ScriptRuntime *runtime, long *handle);
/* True after a post-parse script element has been admitted to the native
   dynamic loader. Document rescans use this to avoid executing the
   same node through the parser-oriented loader a second time. */
bool script_runtime_dynamic_script_is_scheduled(
    const ScriptRuntime *runtime, const lxb_dom_node_t *node);
/* The document loader starts `node` (it has a src attribute or source
   text): set "already started" on its native state, when it has one, so a
   later clone copies the flag. Never allocates state. */
void script_runtime_script_mark_started(ScriptRuntime *runtime,
                                        const lxb_dom_node_t *node);
/* Record completed frame scripts so an in-place resume skips them. If the
   bounded record cannot be kept, subsequent large scripts run without a
   prompt rather than risk replaying earlier effects. */
void script_runtime_frame_script_completed(ScriptRuntime *runtime,
                                           long handle);
bool script_runtime_frame_script_was_completed(const ScriptRuntime *runtime,
                                               long handle);
/* The whole-document script loader (a page committed whole, not streamed)
   runs the parser-blocking `script`: until the matching end, the realm's
   document.write() keeps its markup instead of appending it to the body.
   End returns that markup, NUL-terminated and Budget-allocated (the caller
   frees it), or NULL when the script wrote nothing. */
void script_runtime_whole_document_write_begin(ScriptRuntime *runtime,
                                               const lxb_dom_node_t *script);
char *script_runtime_whole_document_write_end(ScriptRuntime *runtime,
                                              size_t *length);
/* HTML's parser-inserted flag for CSP 'strict-dynamic': false only for a
   script element the realm created (createElement, cloned from one). */
bool script_runtime_script_parser_inserted(
    const ScriptRuntime *runtime, const lxb_dom_node_t *node);
/* The CSP grant a module's own imports carry (zero when unknown). */
uint8_t script_runtime_module_csp_grant(const ScriptRuntime *runtime,
                                        const char *module_url);
/* Reserve before acquiring a cache body or starting a fetch. Borrowed cache
   metadata may first be inspected to request its exact body length. A
   DEFERRED result means another in-flight script temporarily owns all
   remaining byte capacity; callers that can wait must retry. REJECTED means
   the committed document limit is exhausted. NEW_EXECUTABLE claims one
   cumulative count on success; aborting releases bytes only, so failed
   attempts cannot bypass count limits. Commit charges the original,
   uninstrumented source length and consumes the reservation. */
ScriptQuotaReserveResult script_runtime_script_quota_reserve(
    ScriptRuntime *runtime, ScriptQuotaCountMode count_mode,
    size_t requested_max_bytes, ScriptQuotaReservation *reservation);
/* Allocation-free count admission probe for loader checkpoints. This is
   advisory until reserve/commit, but on the single-threaded parser boundary
   no author task can consume a slot between the probe and the claim. */
bool script_runtime_script_slot_available(const ScriptRuntime *runtime);
bool script_runtime_script_quota_commit(
    ScriptRuntime *runtime, ScriptQuotaReservation *reservation,
    size_t actual_source_bytes);
void script_runtime_script_quota_abort(
    ScriptRuntime *runtime, ScriptQuotaReservation *reservation);
/* Performs only bounded native fetch progress needed to settle dynamic-script
   byte reservations.  It never starts queued tasks, executes READY scripts,
   dispatches events, resolves author fetches, or runs JavaScript jobs. */
ScriptQuotaProgressResult script_runtime_script_quota_progress(
    ScriptRuntime *runtime, unsigned maximum_wait_ms);
bool script_runtime_advance(ScriptRuntime *runtime, unsigned elapsed_ms,
                            size_t callback_budget, ScriptResult *result);
/* Updates one fixed standards-facing Gamepad snapshot. Identical samples are
   ignored, so a held controller creates no per-frame JavaScript garbage. */
bool script_runtime_set_gamepad_state(
    ScriptRuntime *runtime, const TilefinchGamepadState *state);
/* Queues an edge for the next ordinary author-task checkpoint. The fixed
   two-entry queue preserves suspend/resume ordering without running author
   callbacks inside a platform power deadline. */
bool script_runtime_set_page_visibility(ScriptRuntime *runtime, bool visible);
/* Page Fullscreen API presentation state. Querying also reconciles a
   fullscreen element detached by author mutation. */
bool script_runtime_page_fullscreen_active(ScriptRuntime *runtime);
bool script_runtime_exit_page_fullscreen(ScriptRuntime *runtime);
/* Drop native ownership now; leave notification for a budgeted task.
   No author callbacks in a platform suspend deadline or a state query. */
void script_runtime_defer_page_fullscreen_exit(ScriptRuntime *runtime);
/* Called once per Page controls entry. True when the native entry notice
   must be shown: always the first time in a document, and on later entries
   unless the claim asked for {notice: "once"}. Consumes that request. */
bool script_runtime_take_page_controls_notice(ScriptRuntime *runtime);
bool script_runtime_page_controls_requested(const ScriptRuntime *runtime);
void script_runtime_suspend_game_audio(ScriptRuntime *runtime);
bool script_runtime_dispatch(ScriptRuntime *runtime, const char *selector,
                             const char *event_type, ScriptResult *result);
bool script_runtime_selected_file(ScriptRuntime *runtime, long handle, const char *name,
                                  const char *mime, const void *data, size_t length,
                                  ScriptResult *result);
bool script_runtime_dispatch_node(ScriptRuntime *runtime,
                                  lxb_dom_node_t *node,
                                  const char *event_type,
                                  ScriptResult *result);
bool script_runtime_dispatch_activation_node(ScriptRuntime *runtime,
                                             lxb_dom_node_t *node,
                                             ScriptResult *result);
/* Phases: 1 move, 2 down, 3 up, 4 cancel, 5 the pointer's click (cursor
   input); 0 a click alone (implicit submission's default button); 6 an
   Enter press around a keyboard-style click (X on a highlighted element);
   7 an Enter keydown and keypress, 8 its keyup, around a default the
   caller performs; 9 a directional key tap, with the direction (up, down,
   left, right) in client_x. Cancellation is recorded in ScriptResult. */
bool script_runtime_dispatch_pointer_node(
    ScriptRuntime *runtime, lxb_dom_node_t *node, unsigned phase,
    int client_x, int client_y, int offset_x, int offset_y,
    unsigned buttons, ScriptResult *result);
/* HTML transient activation is a timed document state, not merely a flag on
   the synchronous event callback. Embedders notify ancestor runtimes for a
   trusted child-frame input before dispatching the event. */
void script_runtime_notify_user_activation(ScriptRuntime *runtime);
/* window.alert/confirm/prompt (tilefinch/page_dialog.h). A child-frame realm
   refuses every dialog until navigation names the PARENT realm whose page
   load it belongs to, which it does only for a frame that
   page_dialog_frame_allowed() admits; NULL withdraws it. */
void script_runtime_set_dialog_parent(ScriptRuntime *child,
                                      ScriptRuntime *parent);
void script_runtime_inherit_storage_scope(ScriptRuntime *child,
                                         const ScriptRuntime *parent);
void script_runtime_set_ancestors_untrustworthy(ScriptRuntime *runtime,
                                                bool untrustworthy);
void script_runtime_set_network_document(ScriptRuntime *runtime,
                                         bool network_document);
/* True for a top-level document realm, or a frame realm whose parent chain
   reaches one. */
bool script_runtime_dialogs_allowed(ScriptRuntime *runtime);
/* Microphone capture (tilefinch/media_capture.h). A child-frame realm may
   capture only once navigation names the PARENT realm and ALLOWED (what
   media_capture_frame_allowed() decided for its container); until then, or
   with ALLOWED false, getUserMedia() is NotAllowedError. */
void script_runtime_set_media_capture_parent(ScriptRuntime *child,
                                             ScriptRuntime *parent,
                                             bool allowed);
/* True for a secure top-level realm, or a frame realm whose delegation
   chain reaches one. */
bool script_runtime_media_capture_allowed(ScriptRuntime *runtime);
#if !defined(__PSP__) || defined(TILEFINCH_PSP_VALIDATION_LOG)
/* Test seam: the policy state that decides RUNTIME's dialogs (its
   top-level realm's); false, with the realm's own refusal counts, for a
   refused frame. Not in the shipping PSP build. */
bool script_runtime_page_dialog_policy(ScriptRuntime *runtime,
                                       PageDialogPolicy *policy);
#endif
/* EVENT_TYPE is "beforeinput" or "input" around one edit, "inputabort" for
   an edit that did not happen, or, without events, "selection" to ask for
   the selection and "select" to set it. SELECTION is packed as in
   ScriptResult, or negative. */
#define SCRIPT_INPUT_SELECTION_SCALE 2097152.0
bool script_runtime_dispatch_input_node(ScriptRuntime *runtime,
                                        lxb_dom_node_t *node,
                                        const char *event_type,
                                        const char *data,
                                        const char *input_type,
                                        const char *current_value,
                                        double selection,
                                        ScriptResult *result);
bool script_runtime_dispatch_submit_node(ScriptRuntime *runtime,
                                         lxb_dom_node_t *form,
                                         lxb_dom_node_t *submitter,
                                         ScriptResult *result);
bool script_runtime_evaluate_external(ScriptRuntime *runtime,
                                      lxb_dom_node_t *script_node,
                                      const char *source,
                                      size_t source_length,
                                      const char *source_url,
                                      ScriptResult *result);
bool script_runtime_evaluate_external_typed(
    ScriptRuntime *runtime, lxb_dom_node_t *script_node,
    const char *source, size_t source_length, const char *source_url,
    bool module, ScriptResult *result);
/* A classic external script from the network or the HTTP cache. Its
   compiled bytecode is kept in the session's classic table for a later
   visit unless `response_no_store` (the response's Cache-Control carried
   no-store, or it is not a network response at all). */
bool script_runtime_evaluate_external_classic_cached(
    ScriptRuntime *runtime, lxb_dom_node_t *script_node,
    const char *source, size_t source_length, const char *request_url,
    const char *response_url, bool response_no_store, ScriptResult *result);
typedef enum {
    SCRIPT_MODULE_MAP_MISSING = 0,
    SCRIPT_MODULE_MAP_LOADING,
    SCRIPT_MODULE_MAP_EVALUATED,
    /* Not fetched, or refused by the browser: elements get `error`. */
    SCRIPT_MODULE_MAP_FAILED,
    /* Its graph failed to parse, or it threw while it ran, and the window
       error event reported it: elements get `load`. */
    SCRIPT_MODULE_MAP_ERRORED
} ScriptModuleMapStatus;
/* A module-map entry is keyed by its resolved request URL. Settled entries
   are reusable by later <script type=module> elements without another
   fetch, compile, evaluation, or executable-quota charge. */
/* True once the realm has fetched the module at `request_url`. */
bool script_runtime_module_loaded(const ScriptRuntime *runtime,
                                  const char *request_url);
ScriptModuleMapStatus script_runtime_module_map_status(
    const ScriptRuntime *runtime, const char *request_url);
/* External module identity and response base differ after redirects. Keep the
   request URL as the module-map key while resolving its imports and exposing
   import.meta.url from response_url. Classic callers may use the typed API. */
/* The response policy is the root module's already-computed effective policy:
   its final response override, when present, otherwise the document policy. */
bool script_runtime_evaluate_external_module_context(
    ScriptRuntime *runtime, lxb_dom_node_t *script_node,
    const char *source, size_t source_length, const char *request_url,
    const char *response_url, const char *effective_referrer_policy,
    TilefinchCredentialsMode credentials, ScriptResult *result);
/* The same for a fetched root module: a no-store response (its
   Cache-Control) runs but keeps no compiled bytecode, like a classic
   script's. Imports report their own responses through
   ScriptModuleLoadResult.response_no_store. */
bool script_runtime_evaluate_external_module_response(
    ScriptRuntime *runtime, lxb_dom_node_t *script_node,
    const char *source, size_t source_length, const char *request_url,
    const char *response_url, const char *effective_referrer_policy,
    TilefinchCredentialsMode credentials, bool response_no_store,
    ScriptResult *result);
/* The module loader reads this while compiling an active root module so the
   root script's credentials mode also applies to every transitive import. */
TilefinchCredentialsMode script_runtime_module_credentials(
    const ScriptRuntime *runtime);
/* Evaluates a preplanned canonical Webpack chunk with its module factories
   deferred. The runtime consumes source_lease only after the transformed
   registration has compiled and the native source registry is installed;
   FALLBACK guarantees that no author code ran and ownership was not taken. */
ScriptLazyEvaluation script_runtime_evaluate_external_lazy_webpack(
    ScriptRuntime *runtime, lxb_dom_node_t *script_node,
    const char *source, size_t source_length, const char *source_url,
    const struct ScriptLazyWebpackPlan *plan,
    void *source_lease, ScriptSourceLeaseReleaseCallback release_source,
    ScriptResult *result);
/* Plans a classic script for the lazy webpack path. When the session holds
   a bundle record for exactly these bytes (top-level site, request URL and
   length first; the SHA-256 only for such a candidate) the plan is restored
   from it with from_record set and the planner does not run. Otherwise the
   planner runs. Neither checks the factories' syntax: each factory is
   compiled, and checked, when it first runs. Returns whether a plan was
   made; destroy it with script_lazy_webpack_plan_destroy. */
bool script_runtime_lazy_webpack_plan(
    ScriptRuntime *runtime, Budget *budget, const char *request_url,
    const char *source, size_t source_length,
    struct ScriptLazyWebpackPlan *plan);
/* The planning decision both script loaders make (parser-inserted and
   dynamic scripts): plans, as script_runtime_lazy_webpack_plan, only a
   classic script of at least SCRIPT_LAZY_WEBPACK_MINIMUM_BYTES, and keeps
   the plan only when its factories are at least half the source (below
   that the planning and registry overhead does not pay). The lab switch
   TILEFINCH_DISABLE_LAZY_WEBPACK turns the path off. */
#define SCRIPT_LAZY_WEBPACK_MINIMUM_BYTES (16u * 1024u)
bool script_runtime_lazy_webpack_plan_eligible(
    ScriptRuntime *runtime, Budget *budget, const char *request_url,
    const char *source, size_t source_length, bool module,
    struct ScriptLazyWebpackPlan *plan);
/* Where an evaluated bundle's record may be stored: the HTTP cache key, the
   response body holding exactly the evaluated bytes (retained while the
   record waits for its digest) and whether the response was no-store
   (never recorded). */
typedef struct {
    const char *request_url;
    BrowserSharedBody *body;
    bool no_store;
} ScriptLazyBundleRecordTarget;
/* script_runtime_evaluate_external_lazy_webpack, which also queues a bundle
   record of a planner-made plan once its registration has compiled
   (`record` NULL: never). */
ScriptLazyEvaluation script_runtime_evaluate_external_lazy_webpack_recorded(
    ScriptRuntime *runtime, lxb_dom_node_t *script_node,
    const char *source, size_t source_length, const char *source_url,
    const struct ScriptLazyWebpackPlan *plan,
    const ScriptLazyBundleRecordTarget *record,
    void *source_lease, ScriptSourceLeaseReleaseCallback release_source,
    ScriptResult *result);
bool script_runtime_consume_relayout(ScriptRuntime *runtime);
/* True once after author script connected a <meta http-equiv=refresh>
   (or changed one's http-equiv/content), or inserted a subtree too large
   to inspect: the document's declarative refresh must be looked for again. */
bool script_runtime_take_refresh_meta_mutation(ScriptRuntime *runtime);
/* Read-only admission check for rollback-safe optional layout work. */
bool script_runtime_has_pending_mutations(const ScriptRuntime *runtime);
/* What the next relayout will consume, for its owner to look at; NULL when
   nothing was journaled or the journal could not be allocated (the next
   consume then reports an overflowed journal). Its records stay pending;
   only their marks of what the layout cache has taken may be written
   (navigation_prepare_layout_reuse). */
ScriptMutationJournal *script_runtime_pending_journal(
    const ScriptRuntime *runtime);
/* Resource-completion callbacks can enqueue another resource pass after
   the current layout was built; attachment must not consume that work. */
bool script_runtime_has_pending_resource_mutations(const ScriptRuntime *runtime);
void script_runtime_telemetry(const ScriptRuntime *runtime,
                              ScriptRuntimeTelemetry *telemetry);
#if !defined(TILEFINCH_NO_TRACE) || defined(TILEFINCH_PSP_VALIDATION_LOG)
/* The live DOM handle table counters, without refreshing ScriptResult
   (validation marks and hosts only). */
typedef struct {
    size_t live;
    size_t peak;
    size_t capacity;
    size_t growths;
    size_t growth_refusals;
    size_t exhaustions;
    size_t connected_releases;
    size_t connected_preserves;
} ScriptDomHandleCounters;
void script_runtime_dom_handle_counters(const ScriptRuntime *runtime,
                                        ScriptDomHandleCounters *counters);
#endif
/* Preserve the first author/runtime failure before a bounded parser stage
   retires its realm. This does not run author accessors or rewrite an earlier
   diagnostic already stored by the candidate navigation. */
void script_runtime_preserve_first_error(const ScriptRuntime *runtime,
                                         ScriptResult *result);
/* Moves the bounded mutation journal into result and clears the runtime copy.
   Returns false when no mutations were recorded. */
bool script_runtime_consume_mutations(ScriptRuntime *runtime,
                                      ScriptMutationJournal *result);
bool script_runtime_consume_navigation(ScriptRuntime *runtime, char *url,
                                       size_t url_size, bool *replace,
                                       bool *reload, bool *user_activated);
bool script_runtime_has_pending_navigation(const ScriptRuntime *runtime);
/* The browser follows the hyperlink the current activation pressed, as the
   uncancelled click's default action. The popunder guard then refuses a
   popunder without following the link itself, and withdraws a follow it
   already requested, so the link loads once (docs/SECURITY_MODEL.md). */
void script_runtime_note_link_default(ScriptRuntime *runtime);
bool script_runtime_consume_media_request(ScriptRuntime *runtime,
                                          ScriptMediaRequest *request);
bool script_runtime_has_pending_media_request(const ScriptRuntime *runtime);
bool script_runtime_update_media_state(
    ScriptRuntime *runtime, int64_t node_handle, ScriptMediaState state,
    double current_time, double duration);
/* The encoded entry list page script's last form submission sends,
   after `formdata` listeners ran, in a budget allocation the caller frees.
   NONE when no script body is pending. REFUSED when serialization failed
   or the body cannot be held: the caller must not fall back to native state, which
   holds the stale markup values script replaced. Clears the selected slot;
   the in-progress native dispatch is independent of any queued script submit. */
typedef enum {
    SCRIPT_FORM_BODY_NONE = 0,
    SCRIPT_FORM_BODY_TAKEN,
    SCRIPT_FORM_BODY_REFUSED,
    SCRIPT_FORM_BODY_BINARY
} ScriptFormBodyTake;
ScriptFormBodyTake script_runtime_take_form_submission_body(
    ScriptRuntime *runtime, bool native_dispatch, Budget *budget, size_t maximum_length,
    char **output, size_t *length);
void script_runtime_clear_form_submission_body(
    ScriptRuntime *runtime, bool native_dispatch);
/* Consumes the successful default action of form.submit()/requestSubmit().
   The returned nodes belong to the current document and remain valid only
   until the caller starts another navigation. */
bool script_runtime_take_form_submission(
    ScriptRuntime *runtime, lxb_dom_node_t **form,
    lxb_dom_node_t **submitter);
bool script_runtime_consume_scroll(ScriptRuntime *runtime, int *scroll_y);
/* Whether the page set a scroll position that is still to be consumed. */
bool script_runtime_scroll_requested(const ScriptRuntime *runtime);
/* Whether the page set history.scrollRestoration to "manual". */
bool script_runtime_scroll_manual(const ScriptRuntime *runtime);
void script_runtime_set_layout(ScriptRuntime *runtime, LayoutDocument *layout,
                               int viewport_height);
/* The same for the parser's own layout, which the page's replaces: scroll
   positions script sets on it are kept for that one. */
void script_runtime_set_parser_layout(ScriptRuntime *runtime,
                                      LayoutDocument *layout,
                                      int viewport_height);
/* The proven region of the truncated layout just set (a bounded focus
   relayout's, NavigationPage bounded_focus_region_end): script may read
   the boxes laid out before its cut and wholly above `region_end`, which
   are the complete layout's own. script_runtime_set_layout clears it. */
void script_runtime_set_layout_region(ScriptRuntime *runtime, int region_end);
/* Republishes the layout viewport to a realm created before the document's
   viewport metadata was scanned: the viewport globals, innerWidth and
   innerHeight follow the resolved CSS size. */
/* A child navigable's initial name: its container's name attribute. */
bool script_runtime_set_window_name(ScriptRuntime *runtime, const char *name,
                                    size_t length);
void script_runtime_set_viewport(ScriptRuntime *runtime, int css_width,
                                 int css_height, int device_width,
                                 int device_height);
/* Queue one coalesced resize task after a viewport transaction commits.
   Geometry reads update synchronously in set_viewport, including rollback. */
void script_runtime_notify_viewport_changed(ScriptRuntime *runtime);
void script_runtime_set_images(ScriptRuntime *runtime,
                               ImageResources *images);
/* Pause detached image work before replacing its borrowed stylesheet or
   competing for the shared decoder. Pending sources retry in a later turn;
   this does not dispatch author callbacks or discard completed preloads. */
void script_runtime_pause_image_preloads(ScriptRuntime *runtime);
/* Whether a shadow root this realm attached is in the document (so shadow
   composition can change what renders; see
   document_shadow_light_child_rendered). A root whose host is detached does
   not count until the host connects. */
bool script_runtime_has_shadow_roots(const ScriptRuntime *runtime);
void script_runtime_set_stylesheet(ScriptRuntime *runtime,
                                   const Stylesheet *stylesheet);
/* Temporary style answers for synchronous reads in one parser script.
   Borrow before detaching the last layout. End before changing the
   cascade or resuming the parser. Never consumes publication mutations. */
LayoutReuseCache *script_runtime_parser_layout_reuse(
    ScriptRuntime *runtime, const ViewportContext *viewport);
void script_runtime_end_parser_layouts(ScriptRuntime *runtime);
void script_runtime_set_synchronous_layout_callback(
    ScriptRuntime *runtime, ScriptSynchronousLayoutCallback callback,
    void *opaque);
/* A geometry-only owner callback flows the already installed cascade; it
   cannot install pending stylesheet resources (the sheet-settle callback
   below installs what it can first). Non-container-dependent
   style-only reads need no such flow. Other callbacks retain the conservative
   contract above, including hosts that install new sheets while flushing. */
void script_runtime_set_geometry_layout_callback(
    ScriptRuntime *runtime, ScriptSynchronousLayoutCallback callback,
    void *opaque);
/* Installs the journal's pending stylesheet change (a constructed sheet
   adopted, dropped or replaced in place, a <style> inserted) into the
   cascade before a read that resolves style or geometry, so a read in the
   turn that made the change sees its rules (CSSOM View: reads flush style
   first). The callback returns whether the cascade now holds every change
   the journal recorded; the runtime then clears the journal's
   stylesheet_rebuild_required and its own style answers. Refused, the read
   answers from the installed cascade and the next relayout applies the
   change; the runtime asks again once the DOM changes. It may not run
   author code. Installed after the geometry callback; clearing the
   synchronous layout callback clears it too. The callback reports where
   the change it installed reaches with
   script_runtime_drop_computed_styles_within; unreported, the runtime
   drops every style answer it keeps. */
void script_runtime_set_sheet_settle_callback(
    ScriptRuntime *runtime, ScriptSynchronousLayoutCallback callback,
    void *opaque);
/* The cascade of the runtime's stylesheet changed in place, without a new
   sheet generation, and only within the subtrees of `roots` (what they
   inherit included); NULL `roots`: anywhere. getComputedStyle's retained
   answers there go before the next read. */
void script_runtime_drop_computed_styles_within(
    ScriptRuntime *runtime, lxb_dom_node_t *const *roots, size_t count);
/* Candidate-only image sizing, before a complete page layout is published.
   Other measurement probes retain their existing fallback; installing the
   ordinary callback at commit restores full geometry support. */
void script_runtime_set_image_sizing_layout_callback(
    ScriptRuntime *runtime, ScriptSynchronousLayoutCallback callback,
    void *opaque);
/* Bounded, runtime-owned geometry view using already admitted styles and
   resources. Does not retire the page, fetch resources, replace presentation,
   or consume the pending mutation journal. Normal layout adoption releases it. */
bool script_runtime_flush_geometry_layout(ScriptRuntime *runtime,
                                          const ViewportContext *viewport);
/* Called only when a fresh geometry snapshot is needed. The owner prepares
   its existing cache against this unconsumed journal before lending it to
   the build. It may instead prove that the pending journal leaves all
   committed geometry unchanged when geometry_unchanged is non-NULL; this
   does not adopt stale paint or consume
   the journal. Neither the callback nor the build may run author code. The
   owner may mark the records it applied (ScriptMutationRecord.reuse_seen);
   nothing else in the journal changes. */
typedef LayoutReuseCache *(*ScriptGeometryReuseCallback)(
    void *opaque, ScriptMutationJournal *mutations,
    bool *geometry_unchanged);
/* The layout script's geometry reads answer from (the published layout or
   a snapshot), or NULL: what a ScriptGeometryReuseCallback's proof that
   geometry is unchanged must hold for. */
const LayoutDocument *script_runtime_geometry_reading(
    const ScriptRuntime *runtime);
/* The budget refused a build using the lent cache. The owner gives the cache
   up so the build can run once more without it. May be NULL. */
typedef void (*ScriptGeometryReuseRelease)(void *opaque);
bool script_runtime_flush_geometry_layout_reuse(
    ScriptRuntime *runtime, const ViewportContext *viewport,
    ScriptGeometryReuseCallback prepare, ScriptGeometryReuseRelease release,
    void *opaque);
/* The owner kept its published layout for the turn's mutations: they
   changed nothing it renders. A geometry snapshot script built part way
   through the turn, before later writes (a measurement probe removed
   again), describes a tree that no longer exists; it is dropped, and reads
   answer from the published layout again. A snapshot still current for the
   DOM stays for adoption. */
void script_runtime_keep_published_layout(ScriptRuntime *runtime);
/* Owner-only move of a current complete geometry snapshot. The caller must
   exclude resource-changing journals; failure leaves the snapshot owned by
   the runtime. No author work runs during the move. */
bool script_runtime_take_geometry_layout(ScriptRuntime *runtime,
                                         const ViewportContext *viewport,
                                         LayoutDocument *layout);
void script_runtime_set_node_retirement_callback(
    ScriptRuntime *runtime, ScriptNodeRetirementCallback callback,
    void *opaque);
/* Updates only an already-set retirement callback's opaque after an
   embedding owner move (as script_runtime_relocate_messaging_opaque()). */
void script_runtime_relocate_node_retirement_opaque(ScriptRuntime *runtime,
                                                    void *opaque);
/* Updates the host-backed page viewport without compiling source or walking
   element scroll containers.  A changed position queues one coalesced window
   and visualViewport scroll notification for the next runtime tick. */
bool script_runtime_set_page_scroll(ScriptRuntime *runtime, int scroll_y);
/* Cancel transport-owned author work before a platform network stack is
   destroyed. Promise/event delivery remains on the next ordinary tick. */
size_t script_runtime_cancel_network(
    ScriptRuntime *runtime, const char *reason);
/* Returns every in-flight dynamic <script> request to its queue: the
   transport is cancelled (its worker slot freed) but the element neither
   loads nor fires error; it starts again, in order, when its scheduler
   admits requests again. Run before script_runtime_cancel_network, which
   would otherwise settle those requests as failures. */
size_t script_runtime_requeue_dynamic_scripts(ScriptRuntime *runtime);
#ifndef TILEFINCH_LIBRARY
/* A top-level installed offline app launched from the local library may open
   the bounded direct multiplayer channel during a trusted user activation. */
void script_runtime_allow_multiplayer(ScriptRuntime *runtime);
#endif
#ifdef TILEFINCH_LOCAL_PAYLOADS
/* Host-supplied HTML may play its own in-memory sounds, including repeats
   from an ended handler. This does not grant network media activation. */
void script_runtime_allow_blob_audio(ScriptRuntime *runtime);
/* One outstanding local offer per kind. Ownership passes to the view;
   free with the originating page's Budget, including on stale answers. */
typedef struct {
    int64_t handle;
    size_t length;
    char filename[128];
    unsigned char bytes[];
} ScriptLocalPayload;
ScriptLocalPayload *script_runtime_take_local(ScriptRuntime *runtime, bool audio);
#endif
#ifdef TILEFINCH_WINDOW_ACTIONS
bool script_runtime_confirm_leave(ScriptRuntime *runtime);
bool script_runtime_take_window(ScriptRuntime *runtime, char *url, size_t capacity);
#endif
void script_runtime_destroy(ScriptRuntime *runtime);

bool scripts_run_document(PocDocument *document, Budget *budget,
                          size_t js_memory_limit, unsigned timeout_ms,
                          ScriptResult *result);
bool scripts_run_document_at(PocDocument *document, Budget *budget,
                             size_t js_memory_limit, unsigned timeout_ms,
                             const char *document_url,
                             ScriptResult *result);
bool scripts_run_document_at_context_with_policy(
    PocDocument *document, Budget *budget, size_t js_memory_limit,
    unsigned timeout_ms, const char *document_url,
    const ViewportContext *viewport,
    const ScriptExecutionPolicy *execution_policy, ScriptResult *result);

#endif

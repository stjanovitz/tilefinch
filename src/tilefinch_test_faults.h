#ifndef TILEFINCH_TEST_FAULTS_H
#define TILEFINCH_TEST_FAULTS_H

/*
 * Host-only deterministic fault injection.
 *
 * Every switch a test can flip lives in this one struct so the engine
 * carries no per-feature test statics and the seams are discoverable in one
 * place. Production code reads a field at the exact point where the real
 * failure would surface; a test sets the field and runs the ordinary path.
 * The struct does not exist in device builds.
 */
#if !defined(__PSP__) && !defined(TILEFINCH_LIBRARY)
#define TILEFINCH_TEST_FAULTS 1
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
    TILEFINCH_REPLACE_NO_PROCESS_CUT,
    TILEFINCH_REPLACE_BEFORE_ROTATION,
    TILEFINCH_REPLACE_AFTER_RETIRING_BACKUP,
    TILEFINCH_REPLACE_AFTER_ROTATION,
    TILEFINCH_REPLACE_AFTER_INSTALL,
} TilefinchReplaceProcessCut;

typedef struct {
    /* Host-only native audio allocation/publication refusal gates. */
    unsigned audio_slot_allocation_fail_at;
    unsigned audio_slot_install_fail_at;
    unsigned audio_slot_publish_fail_at;
    bool refuse_next_audio_mixer_scratch;
    /* Run the host watchdog on a virtual clock: when nonzero, each poll of
       an entry (the VM's interrupt and each callback checkpoint) moves the
       entry's time on by this many milliseconds, from the moment it was
       armed, instead of reading the monotonic clock. A script then reaches
       its deadline after the same amount of work however loaded the
       machine is, so a test of what a timeout counts as is deterministic. */
    unsigned watchdog_poll_ms;
    /* Expire the host watchdog at the Nth WebAssembly task checkpoint. */
    unsigned wasm_task_checkpoints;
    /* Refuse the next WebAssembly memory alias buffer allocation once. */
    bool refuse_next_wasm_alias;
    /* The most Budget bytes the WebAssembly interpreter has held at once.
       Reset by the test. */
    size_t wasm_runtime_bytes_peak;
    /* Refuse this many upcoming takes of a completed inserted script's
       response, as the page Budget refusing its FetchResult would. */
    unsigned refuse_dynamic_script_takes;
    /* Refuse the next dedicated-worker realm creation once. */
    bool refuse_next_worker_realm;
    /* Backdate both halves of the Window performance origin by this many
       milliseconds. Tests use it to expose epoch/monotonic skew without a
       real sleep inside runtime startup. Consumed once. */
    unsigned runtime_performance_origin_backdate_ms;
    /* Fail the next document refresh after a DOM mutation once. */
    bool refuse_next_document_refresh;
    /* Refuse the next streaming resource scheduler creation once. */
    bool refuse_next_stream_scheduler;
    /* Refuse the next static-fallback layout once. */
    bool refuse_next_static_fallback_layout;
    /* Refuse the next same-document relayout once. */
    bool refuse_next_same_document_relayout;
    /* Refuse the next provisional layout completion's build once, as a
       budget refusal would (NAVIGATION_LAYOUT_COMPLETION_FAILED). */
    bool refuse_next_layout_completion;
    /* Refuse every script geometry build over a bounded focus layout while
       set (a complete build the budget cannot hold); counts the attempts. */
    bool refuse_bounded_geometry_builds;
    unsigned bounded_geometry_build_attempts;
    /* Refuse the next adopted-sheet root metadata allocation once. */
    bool refuse_next_adopted_scope_table;
    /* Simulate one pack I/O read failure, separately from Budget refusal. */
    bool fail_next_script_cache_read;
    unsigned script_cache_read_attempts;
    /* Fail this many upcoming script-cache publications (index, then
       pack) at the point where FAT has removed the old file. */
    unsigned fail_script_cache_index_renames;
    unsigned fail_script_cache_pack_renames;
    /* Refuse the next child-frame presentation refresh once. */
    bool refuse_next_frame_presentation;
    /* Refuse the next background web-font relayout once. */
    bool refuse_next_background_font_relayout;
    /* Observe cache churn across identical versus distinct script plans. */
    unsigned web_font_kerning_cache_resets;
    unsigned web_font_charmap_lookups;
    /* Host observation: jar reads that derive the provider login identity
       (cache misses). Reset by the test. */
    unsigned provider_login_identity_builds;
    /* Host observation: full scans of the chrome glyph cache for the media
       raster's ink check. Reset by the test. */
    unsigned chrome_media_ink_scans;
    /* Host observation: retained Unicode chrome glyph lookups, the full
       table scans among them, and the scans that found the entry (its
       hint had been overwritten). Reset by the test. */
    unsigned long chrome_unicode_lookups;
    unsigned long chrome_unicode_scans;
    unsigned long chrome_unicode_scan_hits;
    /* Outline loads made only to measure an advance. */
    unsigned web_font_advance_loads;
    /* Clip and mask coverage rebuilds during SVG rasterization. */
    unsigned svg_clip_mask_builds;
    /* Sprite bytes scanned linearly to find external <use> symbols. */
    unsigned long external_svg_symbol_scan_bytes;
    /* Refuse one validated optional image-loader setup. */
    bool refuse_next_image_load_setup;
    /* Report the image decoder busy (a worker decode in flight) while set. */
    bool image_decode_busy;
    /* Keep an element's right padding as its left one too in each
       computed-style geometry record stored while set: a kept value no
       fresh walk agrees with, for the record checker's planted case. */
    bool geometry_record_mirrors_padding;
    /* Withhold each finished worker decode from this many collects, as a
       decode spanning several owner pumps on the PSP is; counts them. */
    unsigned image_decode_collect_delay;
    unsigned image_decode_collect_delayed;
    /* Refuse the worker decode's arena while set, as a Budget without room
       for a large raster's working memory does. */
    bool refuse_image_decode_arena;
    /* Hold the detached-image pump's sweep of dead slots while set, as
       when a node is released and its address reused before that pump. */
    bool defer_image_preload_sweep;
    /* Refuse every growth of the bootstrap's event-target maps while set
       (js_dom_grow_event_targets). */
    bool refuse_event_target_growth;
    /* Refuse the Nth (1-based) JavaScript heap allocation made inside the
       next call of the bootstrap's event-state hold hook
       (__tilefinchHoldEventState) or release hook
       (__tilefinchReleaseEventHolders), once each, as a full page heap
       would (JS_TestRefuseAllocation); event_hook_refused reports whether
       that call reached the refusal. */
    unsigned event_hold_refuse_allocation;
    unsigned event_release_refuse_allocation;
    bool event_hook_refused;
    /* Refuse the Nth (1-based) JavaScript heap allocation made while the
       next inline event handler compiles
       (__tilefinchCompileInlineEventHandler), once, as a full page heap
       would. */
    unsigned inline_handler_refuse_allocation;
    /* Refuse the next render-shell initialization once. */
    bool refuse_next_render_shell_init;
    /* Make the next layout cooperate checkpoint decline to continue once,
       the way a supervisor cancel (Circle press) does on the device. */
    bool cancel_next_layout_cooperate;
    /* Inject an allocator refusal at the job context, after optional caches. */
    bool refuse_next_layout_context;
    /* Refuse the next minimal-stylesheet pressure fallback once. */
    bool refuse_next_minimal_stylesheet;
    /* A NavigationParserCheckpointTestFault to inject at the next matching
       parser checkpoint (0 = none). Consumed once. */
    unsigned parser_checkpoint_fault;
    /* Fail this many upcoming Memory Stick site-storage record appends. */
    unsigned fail_site_storage_appends;
    /* Report this many upcoming site-storage record flushes as failed (the
       bytes reach the file; the stick is "full" for the caller). */
    unsigned fail_site_storage_flushes;
    /* Fail the Nth record-header read (1-based) of the next site-storage
       log load as a read error, not a torn tail. Consumed once. */
    unsigned fail_site_storage_load_read_at;
    unsigned fail_site_storage_open_at;
    unsigned fail_site_compactions;
    /* Fail the Nth site-data retirement unlink, once, before touching disk. */
    unsigned fail_site_storage_remove_at;
    /* Fail this many glyph-pack block reads as card read errors. */
    unsigned fail_glyph_block_reads;
    /* tilefinch_platform_replace_file: while set, rename refuses to
       replace an existing file, as FAT does. */
    bool replace_file_no_replace;
    bool replace_file_rename_io_error;
    /* tilefinch_platform_replace_file, consumed once: fail the rename that
       installs the temporary file after the previous file moved aside (it
       is moved back; with or without a backup), or, with a backup, stop
       right after the previous file moved aside, as a power loss there
       would. */
    bool replace_file_fail_install;
    bool replace_file_crash_after_backup;
    TilefinchReplaceProcessCut replace_file_process_cut;
    bool refuse_next_provider_feed_build;
    bool expire_provider_history;
    bool refuse_provider_signin_recovery;
    /* Rasterize box shadows pixel by pixel, without the fully covered
       core run, as the reference the core run must reproduce. */
    bool shadow_reference_raster;
    /* Compose a canvas page with the canvas path only over a valid
       previous frame (the tile path otherwise): the reference a
       full-viewport canvas frame must reproduce. */
    bool canvas_frame_reference;
    /* Rasterize fills and box-shadow cores pixel by pixel, without
       interior spans, core runs or the translucent blend memo: the
       reference those must reproduce. */
    bool raster_span_reference;
    /* Host work observation: translucent blend plans the retained canvas
       overlay builds (one per overlay change). Reset by the test. */
    unsigned canvas_overlay_blend_plans;
    unsigned canvas_linear_rows;
    /* While nonzero, fill every new budget_malloc payload with this byte,
       as reused heap memory would hold, so a field read before it is
       written gives the same wrong value on every run. budget_calloc still
       zeroes. */
    unsigned char budget_fresh_fill;
    /* Host observation for index-refusal tests: linear node-box lookups.
       Reset by the test; never present on the PSP. */
    unsigned long long layout_node_box_scans;
    /* Host work observation: kept layout boxes an image walk's background
       lookups (layout_image_box_size) compare. Reset by the test. */
    unsigned long long layout_image_box_probes;
    /* Host work observation: display-list commands the colour-only focus
       recolour visits. Reset by the test. */
    unsigned long long focus_color_command_visits;
    /* Host work observations: CSS source handed to the statement scanner
       and body text inspected by the visible-content census. */
    unsigned long long css_statement_max_source_bytes;
    unsigned long long document_body_text_bytes_inspected;
    /* While set, refuse every hand-over of a large <script> or <style>
       body from the tokenizer buffer to its text node (Lexbor then copies
       it, the reference the hand-over must reproduce); count those made. */
    bool refuse_raw_text_adoption;
    unsigned raw_text_adoptions;
    /* Host work observation: ancestor cascades run by the simplified-view
       image filter. Reset by the test. */
    unsigned long long reader_image_style_resolutions;
    /* Host work observations for deterministic perf work-budget tests.
       Reset by the test; never compiled into PSP or SDK library builds. */
    unsigned long long document_refresh_calls;
    unsigned long long style_for_node_calls;
    unsigned long long frame_tree_scans;
    /* Host observation for per-site identity tests: the request key and
       effective User-Agent of each request trace replay answered, as a
       ring of the latest 16. Reset by the test. */
    struct {
        char url[256];
        char user_agent[192];
        bool cookie_present;
        /* The request's Cookie header, cut to fit. */
        char cookie[192];
        /* Replay-only fingerprint of a channel header, never its value. */
        uint64_t provider_page_id_hash;
        unsigned fetch_site; /* 0 unknown, 1 none, 2 origin, 3 site, 4 cross-site. */
    } replayed_requests[16];
    unsigned replayed_request_count;
    /* A test may request a fingerprint of its mock provider's header. */
    const char *provider_header_prefix;
    /* Fail a scheduler hop the worker transport refuses (a named
       ScheduledHopRefusal: the worker off, not started or without the
       scheduler's chunk, or the hop's cookie, deadline or shape) as the
       PSP build does, instead of the host's browser-thread curl path. The
       host has a worker only under a response-keyed replay. */
    bool fail_worker_refused_hops;
    /* Give the response-keyed replay lane, which stands in for the worker
       on the host, the PSP worker's FETCH_BACKGROUND_REQUEST_LIMIT
       descriptors and their per-lane admission ranges
       (fetch_background_admission_slot_limit) instead of its 8 slots. */
    bool replay_lane_worker_descriptors;
    /* Under a response-keyed replay, run every scheduler request's hops on
       the replay lane (the worker's API), not only the updater's release
       chain, so a page's requests hold worker descriptors as they do on the
       PSP: until their own scheduler is pumped. */
    bool replay_lane_runs_page_hops;
    /* The next this many scheduler pumps of a replayed response body
       deliver nothing, as a server that has gone quiet between packets
       does; one is consumed per body pump. */
    unsigned replay_quiet_pumps;
    /* The replay lane answers a request for this URL as the worker answers
       one it can never carry (FETCH_BACKGROUND_ENQUEUE_UNSUPPORTED). */
    const char *replay_lane_unsupported_url;
    /* The replay lane gives each redirect it hands a hop (a recording that
       followed one) this many Set-Cookie fields, as a worker hop's 3xx
       carries its own, keeping the worker's chain capacity. */
    unsigned replay_lane_redirect_cookies;
    /* The replay lane gives its answer for this URL (any status)
       replay_lane_url_cookies Set-Cookie fields "page<n>=1; Path=/", handed
       over as the worker hands a response's own. */
    const char *replay_lane_cookie_url;
    unsigned replay_lane_url_cookies;
    /* The replay lane answers a scheduler hop for replay_lane_detour_from
       with a redirect (302) to replay_lane_detour_through, an address no
       record holds and of any length (a recording keeps only addresses a
       document may have), handed over beside the header snapshot as the
       worker hands a Location. A hop for that address is answered with a
       redirect to replay_lane_detour_to, or, when that is NULL, as an empty
       document: a chain that ends on it. All three are request keys. */
    const char *replay_lane_detour_from;
    const char *replay_lane_detour_through;
    const char *replay_lane_detour_to;
} TilefinchTestFaults;

TilefinchTestFaults *tilefinch_test_faults(void);
#endif

#endif

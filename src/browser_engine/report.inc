#include "tilefinch/browser_report.h"

bool browser_engine_load_report(const BrowserEngine *engine, BrowserLoadReport *out)
{
    if (!out) return false;
    const NavigationSession *nav = browser_engine_navigation_view(engine);
    if (!nav) {
        *out = (BrowserLoadReport){.tls_version="", .tls_peer_issuer="", .server="",
                                   .cf_mitigated="", .error=""};
        return false;
    }
    *out = (BrowserLoadReport){
        .http_status = nav->last_http_status,
        .transport_code = nav->last_transport_code,
        .tls_verify_result = nav->last_tls_verify_result,
        .tls_verify_result_available = nav->last_tls_verify_result_available,
        .tls_verification_failed = nav->last_tls_verification_failed,
        .transport_timed_out = nav->last_transport_timed_out,
        .tls12_compatibility_retry = nav->last_tls12_compatibility_retry,
        .tls_version = nav->last_tls_version,
        .tls_peer_issuer = nav->last_tls_peer_issuer,
        .server = nav->last_server,
        .cf_mitigated = nav->last_cf_mitigated,
        .error = nav->last_error,
        .stream = nav->last_stream,
        .images_loaded = nav->page.images.stats.loaded,
        .images_discovered = nav->page.images.stats.discovered,
        .full_relayouts = nav->performance.full_relayouts,
        .fast_relayouts = nav->performance.fast_relayouts
    };
    return true;
}

bool browser_engine_document_report(BrowserEngine *engine, BrowserDocumentReport *out)
{
    if (!out) return false;
    NavigationSession *nav = browser_engine_navigation(engine);
    if (!nav) {
        *out = (BrowserDocumentReport){.error="", .last_promise_rejection=""};
        return false;
    }
    script_runtime_refresh_result(nav->page.runtime, &nav->page.script_result);
    *out = (BrowserDocumentReport){
        .height = nav->page.layout.height, .links = nav->page.layout.link_count,
        .rules = nav->page.stylesheet.count,
        .important = nav->page.stylesheet.important_rule_count,
        .layers = nav->page.stylesheet.layer_count,
        .variables = nav->page.stylesheet.variable_count,
        .images_loaded = nav->page.images.stats.loaded,
        .images_discovered = nav->page.images.stats.discovered,
        .stylesheets = nav->page.external_stylesheets,
        .preloads_discovered = nav->preloads_discovered,
        .preloads_launched = nav->preloads_launched,
        .preloads_completed = nav->preloads_completed,
        .preloads_cache_hits = nav->preloads_cache_hits,
        .preloads_failed = nav->preloads_failed,
        .preloads_deferred = nav->preloads_deferred,
        .preloads_headroom_skipped = nav->preloads_headroom_skipped,
        .script_discovered = nav->script_discovered,
        .script_attempted = nav->script_attempted,
        .script_loaded = nav->script_loaded,
        .script_failed = nav->script_failed,
        .script_modules = nav->script_modules,
        .script_module_map_hits = nav->script_module_map_hits,
        .script_bytes = nav->script_bytes,
        .error = nav->page.script_result.error,
        .promise_rejections = nav->page.script_result.promise_rejections,
        .last_promise_rejection = nav->page.script_result.last_promise_rejection,
        .dom_handle_slots_live = nav->page.script_result.dom_handle_slots_live,
        .dom_handle_slots_peak = nav->page.script_result.dom_handle_slots_peak,
        .root_mutation_observers = nav->page.script_result.root_mutation_observers,
        .root_timers = nav->page.script_result.root_timers,
        .root_pending_network = nav->page.script_result.root_pending_network,
        .retention_observer_drops = nav->page.script_result.retention_observer_drops,
        .dom_handle_slots_high_water = nav->page.script_result.dom_handle_slots_high_water,
        .dom_handle_slot_capacity = nav->page.script_result.dom_handle_slot_capacity,
        .dom_handle_growths = nav->page.script_result.dom_handle_growths,
        .dom_handle_growth_refusals = nav->page.script_result.dom_handle_growth_refusals,
        .dom_handle_exhaustions = nav->page.script_result.dom_handle_exhaustions,
    };
    return true;
}

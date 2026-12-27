void script_runtime_destroy(ScriptRuntime *runtime)
{
    if (runtime == NULL) return;
    Budget *budget = runtime->budget;
    script_runtime_end_parser_layouts(runtime);
    script_runtime_bind_history(runtime, NULL, NULL, NULL);
    budget_free(budget, runtime->bridge.heavy.frame_completed_scripts);
    runtime->bridge.heavy.frame_completed_scripts = NULL;
    if (runtime->document != NULL
        && runtime->document->content_security_policy_changed_opaque
               == runtime) {
        runtime->document->content_security_policy_changed = NULL;
        runtime->document->content_security_policy_changed_opaque = NULL;
    }
    if (runtime->document != NULL
        && runtime->document->picture_blob_opaque == runtime) {
        runtime->document->picture_blob = NULL;
        runtime->document->picture_blob_opaque = NULL;
    }
    js_rt_image_preloads_destroy(runtime);
#ifndef TILEFINCH_NO_TRACE
    if (tilefinch_trace_gc()) {
        ScriptHeapGrowth growth;
        script_runtime_heap_growth(runtime, &growth);
        fprintf(stderr,
                "tilefinch-gc-summary collections=%zu threshold=%zu "
                "max-advance=%zu max-checkpoint=%zu "
                "starved=%zu backoffs=%zu gc-us=%llu live=%zu limit=%zu "
                "peak-limit=%zu raises=%zu pregrows=%zu refusals=%zu "
                "returns=%zu\n",
                growth.collections, growth.threshold_collections,
                growth.max_advance_collections,
                growth.max_checkpoint_collections,
                growth.pacing_starved, growth.pacing_backoffs,
                (unsigned long long) growth.collection_us,
                script_runtime_heap_used(runtime), growth.limit,
                growth.peak_limit, growth.raises, growth.pregrows,
                growth.refusals, growth.returns);
    }
#endif
    /* Defense in depth only: lookup admission also compares the unforgeable
       realm epoch, so correctness never depends on teardown running. */
    js_webgl_realm_epoch_release(&runtime->bridge);
    browser_session_opfs_unlock(runtime->bridge.session, &runtime->bridge, 0);
    if (runtime->bridge.stylesheet != NULL)
        ((Stylesheet *) runtime->bridge.stylesheet)->fullscreen_node = NULL;
    runtime->bridge.fullscreen_node_handle = 0;
#ifdef TILEFINCH_LIBRARY_BRIDGE
    tf_bridge_destroy(runtime);
#endif
    js_rt_audio_slots_retire(runtime);
    js_rt_media_capture_release(runtime);
    document_body_snapshot_destroy(&runtime->memory_rescue);
    if (runtime->geometry_layout != NULL) {
        if (runtime->bridge.layout == runtime->geometry_layout)
            runtime->bridge.layout = runtime->geometry_incumbent;
        layout_destroy(runtime->geometry_layout);
        budget_free(runtime->budget, runtime->geometry_layout);
        runtime->geometry_layout = NULL;
        runtime->geometry_incumbent = NULL;
    }
    tilefinch_game_audio_destroy(runtime->game_audio);
    runtime->game_audio = NULL;
    if (tilefinch_trace_tasks()) {
        /* Teardown must never invoke author-overridable JavaScript. Apart from
           reentrancy, a detached incumbent runtime may no longer point at its
           own live document. Retain bounded native counters for diagnostics. */
        fprintf(stderr,
                "javascript-timers teardown pending=%zu ticks=%zu callbacks=%zu\n",
                runtime->result.pending_tasks,
                runtime->result.runtime_ticks,
                runtime->result.timer_callbacks_run);
    }
    for (size_t i = 0; i < runtime->bridge.dynamic_capacity; i++) {
        js_rt_dynamic_task_clear(&runtime->bridge,
                                 js_rt_dynamic_slot(&runtime->bridge, i),
                                 true, true);
    }
    for (size_t i = 0; i < runtime->bridge.dynamic_capacity;
         i += SCRIPT_DYNAMIC_TASK_BLOCK)
        budget_free(runtime->bridge.budget, js_rt_dynamic_slot(&runtime->bridge, i));
    runtime->bridge.dynamic_capacity = 0;
    budget_free(runtime->bridge.budget, runtime->bridge.script_elements);
    runtime->bridge.script_elements = NULL;
    runtime->bridge.script_element_count =
        runtime->bridge.script_element_capacity = 0;
    script_runtime_drop_frame_navigations(runtime, false);
    budget_free(runtime->bridge.budget, runtime->bridge.media_source);
#ifdef TILEFINCH_LOCAL_PAYLOADS
    budget_free(runtime->bridge.budget, runtime->bridge.local_file);
    budget_free(runtime->bridge.budget, runtime->bridge.local_sound);
#endif
#ifdef TILEFINCH_WINDOW_ACTIONS
    budget_free(runtime->bridge.budget, runtime->bridge.window_offer);
#endif
    runtime->bridge.media_source = NULL;
    budget_free(runtime->bridge.budget, runtime->bridge.activation_link_url);
    runtime->bridge.activation_link_url = NULL;
    js_rt_bridge_computed_style_cache_free(&runtime->bridge);
    js_rt_bridge_wrapper_refs_free(&runtime->bridge);
    budget_free(runtime->bridge.budget, runtime->bridge.node_owner_tags);
    runtime->bridge.node_owner_tags = NULL;
    js_rt_bridge_canvas_taints_free(&runtime->bridge);
    js_rt_event_sources_destroy(&runtime->bridge);
    js_rt_cors_preflights_destroy(&runtime->bridge);
    js_rt_preloaded_scripts_destroy(&runtime->bridge);
    js_rt_websockets_destroy(&runtime->bridge);
    js_rt_multiplayer_destroy(&runtime->bridge);
    while (runtime->bridge.async_fetch_count)
        js_rt_async_fetch_retire(&runtime->bridge,
                                  runtime->bridge.async_fetch_count - 1u, NULL);
    fetch_scheduler_destroy(runtime->bridge.fetch_scheduler);
    runtime->bridge.fetch_scheduler = NULL;
    fetch_scheduler_domain_release(
        runtime->bridge.fetch_scheduler_domain);
    runtime->bridge.fetch_scheduler_domain = NULL;
    js_rt_runtime_module_metadata_clear(runtime);
    if (runtime->runtime != NULL &&
        tilefinch_dump_js_memory()) {
        /* Validation-only per-realm census.  The ordinary interactive report
           sees the top-level realm after child frames have already retired;
           reporting at the shared destruction boundary makes the transient
           frame/worker representation visible without changing page code. */
        script_runtime_report_memory(runtime, stderr);
    }
    if (runtime->context != NULL) {
#if !defined(__PSP__) || defined(TILEFINCH_PSP_VALIDATION_LOG)
        JS_FreeAtom(runtime->context, runtime->validation_frame_packet_atom);
        runtime->validation_frame_packet_atom = JS_ATOM_NULL;
#endif
        while (runtime->checkpoint_continuation_count != 0u) {
            size_t slot = runtime->checkpoint_continuation_head;
            JS_FreeValue(runtime->context,
                         runtime->checkpoint_continuations[slot]);
            runtime->checkpoint_continuations[slot] = JS_UNDEFINED;
            runtime->checkpoint_continuation_head = (uint8_t) (
                (slot + 1u) % SCRIPT_CHECKPOINT_CONTINUATION_LIMIT);
            runtime->checkpoint_continuation_count--;
        }
        /* Queued bytecode stores hold this realm's compiled scripts: store
           a bounded share now, before they go. */
        script_runtime_flush_pending_bytecode(
            runtime, SCRIPT_BYTECODE_TEARDOWN_FLUSH_BYTES);
        js_lazy_webpack_bundles_destroy(runtime);
        JS_FreeValue(runtime->context, runtime->bridge.current_script);
        JS_FreeValue(runtime->context, runtime->function_to_string);
        for (size_t callback = 0; callback < SCRIPT_HOST_CALLBACK_COUNT;
             callback++) {
            JS_FreeValue(runtime->context,
                         runtime->host_callbacks[callback]);
            runtime->host_callbacks[callback] = JS_UNDEFINED;
        }
        JS_FreeValue(runtime->context, runtime->host_global);
        runtime->host_global = JS_UNDEFINED;
        JS_FreeValue(runtime->context, runtime->host_visual_viewport);
        runtime->host_visual_viewport = JS_UNDEFINED;
        JS_FreeValue(runtime->context, runtime->host_window_dispatch);
        runtime->host_window_dispatch = JS_UNDEFINED;
        JS_FreeValue(runtime->context, runtime->host_viewport_dispatch);
        runtime->host_viewport_dispatch = JS_UNDEFINED;
        JS_FreeValue(runtime->context, runtime->host_event_constructor);
        runtime->host_event_constructor = JS_UNDEFINED;
        JS_FreeValue(runtime->context, runtime->host_trusted_event);
        runtime->host_trusted_event = JS_UNDEFINED;
        JS_FreeValue(runtime->context, runtime->dom_share);
        runtime->dom_share = JS_UNDEFINED;
        JS_FreeValue(runtime->context, runtime->viewport_resize_dispatch);
        runtime->viewport_resize_dispatch = JS_UNDEFINED;
#ifdef JS_RT_XHR_DIAGNOSTICS
        JS_FreeValue(runtime->context, runtime->private_outcome_classifier);
        runtime->private_outcome_classifier = JS_UNDEFINED;
        JS_FreeValue(runtime->context, runtime->xhr_diagnostics_install);
        runtime->xhr_diagnostics_install = JS_UNDEFINED;
#endif
        JS_FreeValue(runtime->context, runtime->media_update);
        JS_FreeValue(runtime->context, runtime->document_all_cache);
        JS_FreeValue(runtime->context, runtime->window_name);
        JS_FreeValue(runtime->context, runtime->window_status);
        runtime->window_name = JS_UNDEFINED;
        runtime->window_status = JS_UNDEFINED;
        for (size_t i = 0; i < sizeof(runtime->reflect_hooks)
                                   / sizeof(runtime->reflect_hooks[0]); i++) {
            JS_FreeValue(runtime->context, runtime->reflect_hooks[i]);
            runtime->reflect_hooks[i] = JS_UNDEFINED;
        }
        if (runtime->frame_page_names != NULL)
            JS_FreePropertyEnum(runtime->context, runtime->frame_page_names,
                                runtime->frame_page_name_count);
        runtime->frame_page_names = NULL;
        runtime->frame_page_name_count = 0;
        JS_FreeValue(runtime->context, runtime->opfs_storage_manager);
        JS_FreeValue(runtime->context, runtime->streams_writable_stream);
        runtime->streams_writable_stream = JS_UNDEFINED;
        JS_FreeValue(runtime->context, runtime->game_audio_host_suspend);
        JS_FreeValue(runtime->context, runtime->game_audio_host_complete);
        JS_FreeValue(runtime->context, runtime->media_capture_host_event);
        runtime->media_capture_host_event = JS_UNDEFINED;
        JS_FreeValue(runtime->context, runtime->media_capture_stream_track);
        runtime->media_capture_stream_track = JS_UNDEFINED;
        JS_FreeValue(runtime->context, runtime->host_network_queue_stats);
        JS_FreeValue(runtime->context, runtime->host_indexed_db_stats);
        JS_FreeValue(runtime->context, runtime->motion_style_flushed);
        runtime->host_network_queue_stats = JS_UNDEFINED;
        runtime->host_indexed_db_stats = JS_UNDEFINED;
        runtime->motion_style_flushed = JS_UNDEFINED;
        runtime->function_to_string = JS_UNDEFINED;
        runtime->media_update = JS_UNDEFINED;
        runtime->document_all_cache = JS_UNDEFINED;
        runtime->opfs_storage_manager = JS_UNDEFINED;
        runtime->game_audio_host_suspend = JS_UNDEFINED;
        runtime->game_audio_host_complete = JS_UNDEFINED;
        js_rt_audio_slots_release_values(runtime);
        runtime->bridge.current_script = JS_NULL;
        for (size_t slot = 0; slot < runtime->worker_realm_capacity; slot++) {
            if (runtime->worker_realms[slot].context == NULL) continue;
            JS_FreeValue(runtime->worker_realms[slot].context,
                         runtime->worker_realms[slot].global);
            JS_FreeContext(runtime->worker_realms[slot].context);
        }
        budget_free(runtime->budget, runtime->worker_realms);
        runtime->worker_realms = NULL;
        runtime->worker_realm_capacity = 0;
        for (size_t slot = 0; slot < SCRIPT_FRAME_REALM_LIMIT; slot++) {
            if (runtime->frame_realms[slot].context == NULL) continue;
            JS_FreeValue(runtime->frame_realms[slot].context,
                         runtime->frame_realms[slot].global);
            JS_FreeContext(runtime->frame_realms[slot].context);
        }
        JS_SetGCHook(runtime->runtime, NULL, NULL);
        JS_SetGCPacingHook(runtime->runtime, NULL, NULL);
        JS_SetLazyCompileHook(runtime->runtime, NULL, NULL);
        if (runtime->profile != NULL) {
            js_rt_script_profile_release(runtime->context, runtime->profile);
            budget_free(budget, runtime->profile);
            runtime->profile = NULL;
        }
        JS_FreeContext(runtime->context);
    }
    if (runtime->runtime != NULL) {
        script_census_detach(runtime->runtime);
        JS_FreeRuntime(runtime->runtime);
    }
    /* After the runtime: freeing its functions released their texts. */
#if !defined(TILEFINCH_NO_TRACE)
    js_rt_source_store_census(runtime);
#endif
    script_source_store_destroy(runtime->source_store);
    runtime->source_store = NULL;
    /* Every opaque finalizer has run while its Budget owner remained live;
       wrapper finalizers were the last users of the handle table. */
    js_rt_bridge_node_table_free(&runtime->bridge);
    if (runtime->game_audio_slots != NULL && runtime->game_audio_slots->fft_scratch != NULL) {
        memset(runtime->game_audio_slots->fft_scratch, 0,
               3u * TILEFINCH_GAME_AUDIO_FFT_SIZE_MAX * sizeof(float));
        budget_free(budget, runtime->game_audio_slots->fft_scratch);
    }
    budget_free(budget, runtime->game_audio_slots);
    runtime->game_audio_slots = NULL;
    /* Instance finalizers ran above; the idle WebAssembly runtime and its
       pool are released at this boundary, not after each operation. */
    js_wasm_release_idle_runtime();
    if (!budget_quickjs_pool_destroy(runtime->quickjs_pool)) {
        budget->failure_count++;
    }
    if (runtime->module_opaque_destroy != NULL) {
        runtime->module_opaque_destroy(runtime->module_opaque);
    }
#if defined(__PSP__) && defined(TILEFINCH_PSP_VALIDATION_LOG)
    budget_free(budget, runtime->validation_phases);
#endif
#ifdef JS_RT_XHR_DIAGNOSTICS
    budget_free(budget, runtime->xhr_diagnostics);
#endif
    budget_free(budget, runtime->image_load_states);
    budget_free(budget, runtime->bridge.link_events);
    budget_free(budget, runtime);
}

bool scripts_run_document_at(PocDocument *document, Budget *budget,
                             size_t js_memory_limit, unsigned timeout_ms,
                             const char *document_url,
                             ScriptResult *result)
{
    ScriptRuntime *runtime = script_runtime_create(
        document, budget, js_memory_limit, timeout_ms, document_url, result);
    bool success = runtime != NULL;
    script_runtime_destroy(runtime);
    return success;
}

bool scripts_run_document_at_context_with_policy(
    PocDocument *document, Budget *budget, size_t js_memory_limit,
    unsigned timeout_ms, const char *document_url,
    const ViewportContext *viewport,
    const ScriptExecutionPolicy *execution_policy, ScriptResult *result)
{
    if (viewport == NULL) return false;
    ScriptRuntimeOptions options = {.viewport = *viewport};
    if (execution_policy != NULL) {
        options.execution_policy = *execution_policy;
    }
    ScriptRuntime *runtime = script_runtime_create_configured(
        document, budget, js_memory_limit, timeout_ms, document_url,
        &options, result);
    bool success = runtime != NULL;
    script_runtime_destroy(runtime);
    return success;
}

bool scripts_run_document(PocDocument *document, Budget *budget,
                          size_t js_memory_limit, unsigned timeout_ms,
                          ScriptResult *result)
{
    return scripts_run_document_at(document, budget, js_memory_limit,
                                   timeout_ms, "", result);
}

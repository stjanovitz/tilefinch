int main(int argc, char **argv)
{
#define RUN_TEST(test) do {                                                  \
    if (!(test)()) {                                                         \
        fprintf(stderr, "navigation load test failed: %s\n", #test);      \
        return 1;                                                            \
    }                                                                        \
} while (0)
    /* The fixtures that change the page sheet in place, for the
       style-append verifier gate (tests/run_style_append_verify.py runs
       this with TILEFINCH_TRACE_STYLE_APPEND_VERIFY=1). Each check forces a
       rebuild, which moves the counters these cases assert, so their own
       verdicts are printed, not required: the ordinary run requires them.
       The gate reads the style-append-verify lines each case prints before
       its marker. */
    if (argc == 2 && strcmp(argv[1], "--style-append-verify") == 0) {
#define STYLE_APPEND_VERIFY_CASE(test) \
        fprintf(stderr, "style-append-verify-case %s verdict=%d\n", #test, \
                (int) (test)())
        STYLE_APPEND_VERIFY_CASE(test_adopted_sources_insert_between_existing);
        STYLE_APPEND_VERIFY_CASE(
            test_adopted_reinsertion_keeps_selector_programs);
        STYLE_APPEND_VERIFY_CASE(test_adopted_reorder_and_retire_in_place);
        STYLE_APPEND_VERIFY_CASE(test_in_place_programs_beside_packed_words);
        STYLE_APPEND_VERIFY_CASE(
            test_adopted_retirement_recomputes_keyframes);
        STYLE_APPEND_VERIFY_CASE(test_large_insertions_append_in_place);
        STYLE_APPEND_VERIFY_CASE(
            test_shadow_only_adoption_keeps_outside_styles);
        STYLE_APPEND_VERIFY_CASE(
            test_confined_style_append_keeps_selector_cache);
        STYLE_APPEND_VERIFY_CASE(test_deferred_media_stylesheet_onload_swap);
        STYLE_APPEND_VERIFY_CASE(test_sheet_changes_reach_synchronous_reads);
        STYLE_APPEND_VERIFY_CASE(test_style_scope_matches_cold_cache);
#undef STYLE_APPEND_VERIFY_CASE
        return 0;
    }
    if (argc == 2 && strcmp(argv[1], "--sheet-reads-only") == 0)
        return test_sheet_changes_reach_synchronous_reads() ? 0 : 1;
    if (argc == 2 && strcmp(argv[1], "--style-scope-only") == 0)
        return test_style_scope_matches_cold_cache()
            && test_style_scope_overflow_and_mixed_turns()
            && test_style_scope_install_refusals()
            && test_style_scope_many_shadow_style_instances() ? 0 : 1;
    if (argc == 2 && strcmp(argv[1], "--frame-oom-cleanup-only") == 0) {
        RUN_TEST(test_frame_completion_oom_cleanup_cannot_erase_failure);
        RUN_TEST(test_frame_completion_author_error_keeps_realm);
        return 0;
    }
    if (argc == 2 && strcmp(argv[1], "--child-realm-oom-only") == 0) {
        RUN_TEST(test_child_realm_oom_stops_only_child);
        RUN_TEST(test_child_realm_caught_refusal_keeps_realm);
        return 0;
    }
    if (argc == 2 && strcmp(argv[1], "--memory-rule-only") == 0) {
        RUN_TEST(test_memory_rule_hoard_stops_on_every_surface);
        RUN_TEST(test_memory_rule_oversized_request_kept_on_every_surface);
        RUN_TEST(test_memory_rule_transient_peak_kept);
        RUN_TEST(test_memory_rule_padding_invariant);
        RUN_TEST(test_memory_rule_budget_refusal_as_heap_refusal);
        RUN_TEST(test_memory_rule_third_low_keep_stops);
        RUN_TEST(test_memory_rule_hard_ceiling_does_not_reclaim);
        RUN_TEST(test_caught_memory_stop_restores_torn_down_server_page);
        return 0;
    }
    if (argc == 2 && strcmp(argv[1], "--preload-reuse-only") == 0) {
        RUN_TEST(test_preload_last_owner);
        RUN_TEST(test_dynamic_script_consumes_preload);
        RUN_TEST(test_preload_map_releases_under_pressure);
        RUN_TEST(test_preload_map_releases_unused_after_load);
        RUN_TEST(test_preload_map_byte_bound);
        return 0;
    }
    if (argc == 2 && strcmp(argv[1], "--frame-local-replacement-only") == 0) {
        RUN_TEST(test_frame_retirement_with_unclaimed_response);
        RUN_TEST(test_frame_source_lifetime);
        RUN_TEST(test_frame_source_waits_for_slot);
        RUN_TEST(test_remote_frame_local_replacement);
        RUN_TEST(test_frames_from_memory);
        RUN_TEST(test_frames_from_memory_policy);
        RUN_TEST(test_frame_targets);
        RUN_TEST(test_load_event_waits);
        RUN_TEST(test_load_event_limit);
        return 0;
    }
    if (argc == 2 && strcmp(argv[1], "--challenge-collect-only") == 0) {
        RUN_TEST(test_challenge_frame_collects_idle_parent);
        return 0;
    }
    if (argc == 2 && strcmp(argv[1], "--cache-safety-only") == 0) {
        bool style = test_cached_stylesheet_preserves_user_context_guard();
        bool svg = test_svg_kept_parse_counts_its_owner_after_reclaim();
        return style && svg ? 0 : 1;
    }
    if (argc == 2 && strcmp(argv[1], "--head-reuse-only") == 0)
        return test_cached_stylesheet_preserves_user_context_guard()
            && test_compiled_stylesheet_head_reuse_matches_fresh_load()
            && test_compiled_stylesheet_reuse_follows_dark_preference()
            && test_streaming_sheet_follows_mid_load_dark_flip()
            && test_compiled_head_key_follows_root_theme()
            && test_head_reuse_follows_user_css_changes()
            && test_head_reuse_follows_reader_and_font_percent()
            && test_head_reuse_drops_sheet_of_changed_head_link()
            && test_head_reuse_skips_body_link_page()
            && test_head_reuse_back_takes_whole_sheet()
            && test_head_reuse_take_survives_budget_refusal()
            && test_late_user_css_reaches_committed_sheet()
            ? 0 : 1;
    if (argc == 2 && strcmp(argv[1], "--many-stylesheets-only") == 0)
        return test_many_body_styles_continue_the_blocking_sheet()
            && test_stylesheet_overflow_keeps_the_ready_sheet()
            && test_long_stylesheet_suffix_keeps_the_cascade()
            && test_parser_progress_moves_after_delivery() ? 0 : 1;
    if (argc == 2 && strcmp(argv[1], "--sliced-stylesheet-only") == 0)
        return test_parser_blocking_stylesheet_prepared_in_slices()
            && test_sliced_stylesheet_keeps_document_order() ? 0 : 1;
    if (argc == 2 && strcmp(argv[1], "--stale-frame-only") == 0) {
        RUN_TEST(test_stale_frame_snapshot_activation);
        RUN_TEST(test_stale_frame_snapshot_pointer);
        RUN_TEST(test_stale_frame_snapshot_refused_rebuild);
        return 0;
    }
    if (argc >= 2 && strcmp(argv[1], "--stream-growth-only") == 0) {
        /* An optional second argument picks cases by name (comma
           separated). */
        const char *only = argc >= 3 ? argv[2] : "";
        if (stream_growth_selected(only, "drawer"))
            RUN_TEST(test_streaming_preview_drawer);
        if (stream_growth_selected(only, "siblings"))
            RUN_TEST(test_streaming_preview_restyles_trailing_siblings);
        if (stream_growth_selected(only, "keyed-siblings"))
            RUN_TEST(test_streaming_preview_restyles_keyed_trailing_siblings);
        if (stream_growth_selected(only, "has"))
            RUN_TEST(test_streaming_preview_restyles_has_answers);
        if (stream_growth_selected(only, "sheet"))
            RUN_TEST(test_streaming_preview_follows_arriving_stylesheet);
        if (stream_growth_selected(only, "foster"))
            RUN_TEST(test_streaming_preview_follows_fostered_content);
        if (stream_growth_selected(only, "foster-text"))
            RUN_TEST(test_streaming_preview_measures_fostered_text);
        if (stream_growth_selected(only, "after-body"))
            RUN_TEST(test_streaming_preview_follows_content_after_body);
        if (stream_growth_selected(only, "empty"))
            RUN_TEST(test_streaming_preview_restyles_empty_parent);
        if (stream_growth_selected(only, "text"))
            RUN_TEST(test_streaming_preview_measures_growing_text);
        if (stream_growth_selected(only, "body-attr"))
            RUN_TEST(test_streaming_preview_follows_merged_body_attributes);
        if (stream_growth_selected(only, "deep"))
            RUN_TEST(test_streaming_preview_restyles_past_depth_bound);
        if (stream_growth_selected(only, "adoption"))
            RUN_TEST(test_streaming_preview_follows_adoption_agency);
        if (stream_growth_selected(only, "children"))
            RUN_TEST(test_streaming_preview_measures_appended_children);
        if (stream_growth_selected(only, "foster-after"))
            RUN_TEST(test_streaming_preview_follows_content_fostered_after);
        if (stream_growth_selected(only, "foster-rows"))
            RUN_TEST(test_streaming_preview_restyles_rows_after_fostered);
        return 0;
    }
    if (argc == 2 && strcmp(argv[1], "--parser-frees-only") == 0) {
        RUN_TEST(test_streaming_preview_cache_follows_parser_frees);
        return 0;
    }
    if (argc == 2 && strcmp(argv[1], "--preview-slots-only") == 0) {
        RUN_TEST(test_streaming_preview_slot_first_screen);
        return 0;
    }
    if (argc == 2 && strcmp(argv[1], "--parser-timers-only") == 0) {
        RUN_TEST(test_parser_timers_progress_before_eof);
        return 0;
    }
    if (argc == 2 && strcmp(argv[1], "--declarations-head-wipe-only") == 0) {
        RUN_TEST(test_streamed_declarations_survive_head_wipe);
        RUN_TEST(test_streamed_body_declaration_survives_removal);
        return 0;
    }
    if (argc == 2 && strcmp(argv[1], "--deferred-media-only") == 0) {
        RUN_TEST(test_deferred_media_stylesheet_onload_swap);
        return 0;
    }
    if (argc == 2 && strcmp(argv[1], "--initial-fragment-only") == 0) {
        RUN_TEST(test_parser_scripts_see_requested_fragment);
        return 0;
    }
    RUN_TEST(test_parser_scripts_see_requested_fragment);
    if (argc == 2 && strcmp(argv[1], "--retired-staging-only") == 0) {
        RUN_TEST(test_stream_teardown_after_realm_retirement);
        return 0;
    }
    RUN_TEST(test_stream_teardown_after_realm_retirement);
    if (argc == 2 && strcmp(argv[1], "--resumable-commit-only") == 0) {
        RUN_TEST(test_authoritative_layout_resumes_across_finalize_ticks);
        RUN_TEST(test_resumable_layout_cancel_preserves_incumbent);
        return 0;
    }
    if (argc == 2 && strcmp(argv[1], "--paint-damage-only") == 0) {
        RUN_TEST(test_damage_pending_across_publications);
        RUN_TEST(test_relayout_plan_classifies_journal);
        RUN_TEST(test_canvas_surface_survives_and_updates_without_relayout);
        RUN_TEST(test_relayout_damage_skips_unchanged_middle);
        RUN_TEST(test_relayout_damage_tracks_paint_only_fields);
        puts("retained paint damage tests passed");
        return 0;
    }
    if (argc == 2 && strcmp(argv[1], "--parser-head-cssom-only") == 0) {
        RUN_TEST(test_parser_head_cssom_preserves_initialization);
        RUN_TEST(test_parser_style_reuse);
        puts("parser head CSSOM tests passed");
        return 0;
    }
    if (argc == 2 && strcmp(argv[1], "--replacement-pressure-only") == 0) {
        RUN_TEST(test_runtime_navigation_releases_large_incumbent);
        RUN_TEST(test_mutation_layout_pressure_releases_invalid_incumbent);
        RUN_TEST(test_full_rebuild_style_pressure_stops_scripts);
        RUN_TEST(test_stable_relayout_scroll_defers_author_reflection);
        RUN_TEST(test_optional_image_layout_refusal_retains_page);
        RUN_TEST(test_optional_initial_image_refusal_retains_page);
        RUN_TEST(test_initial_layout_pressure_uses_minimal_style);
        puts("replacement pressure tests passed");
        return 0;
    }
    if (argc == 2 && strcmp(argv[1], "--frame-event-relayout-only") == 0) {
        RUN_TEST(test_frame_event_static_relayout_keeps_page);
        RUN_TEST(test_scroll_reflection_static_relayout_keeps_page);
        puts("frame event relayout tests passed");
        return 0;
    }
    if (argc == 2 && strcmp(argv[1], "--legacy-charset-only") == 0) {
        RUN_TEST(test_legacy_charset_documents_decode);
        puts("legacy charset tests passed");
        return 0;
    }
    if (argc == 2 && strcmp(argv[1], "--overflow-styles-only") == 0) {
        RUN_TEST(test_overflow_preserves_admitted_stylesheet);
        return 0;
    }
    if (argc == 2 && strcmp(argv[1], "--deferred-jpeg-only") == 0) {
        RUN_TEST(test_deferred_jpeg_decode_publishes_on_later_pump);
    RUN_TEST(test_deferred_jpeg_decode_failure_is_an_error);
        RUN_TEST(test_deferred_jpeg_decode_failure_is_an_error);
        return 0;
    }
    if (argc == 2 && strcmp(argv[1], "--static-stylesheet-only") == 0) {
        RUN_TEST(test_static_document_reuses_compiled_stylesheet);
        RUN_TEST(test_static_stylesheet_cache_follows_dark_preference);
        puts("static stylesheet tests passed");
        return 0;
    }
    if (argc == 2 && strcmp(argv[1], "--static-image-layout-only") == 0) {
        RUN_TEST(test_static_images_retry_after_transient_idle_failure);
        RUN_TEST(test_visible_lazy_static_image_waits_until_idle);
        RUN_TEST(test_static_svg_publication_refusal_is_clean);
        RUN_TEST(test_visible_lazy_pair_overlaps_transport_and_decode);
        RUN_TEST(test_visible_lazy_queue_continues_after_first_pair);
        RUN_TEST(test_noscript_image_fallback_fills_empty_placeholders);
        puts("static image layout tests passed");
        return 0;
    }
    if (argc == 2 && strcmp(argv[1], "--image-retarget-only") == 0) {
        RUN_TEST(test_svg_one_dimension_uses_viewbox_ratio);
        RUN_TEST(test_inline_svg_css_viewport_preserves_circle);
        RUN_TEST(test_inline_svg_font_relative_attributes_use_computed_size);
        RUN_TEST(test_nested_svg_viewports_preserve_atlas_geometry);
        RUN_TEST(test_svg_local_clips_preserve_artwork);
        RUN_TEST(test_svg_solid_luminance_mask);
        RUN_TEST(test_svg_style_mask_type_keyword);
        RUN_TEST(test_svg_decode_keeps_cooperation_allocations);
        RUN_TEST(test_svg_image_failure_keeps_cooperation_allocations);
        RUN_TEST(test_svg_clip_limits_degrade_unclipped);
        RUN_TEST(test_svg_clip_masks_rebuild_only_on_change);
        RUN_TEST(test_retarget_releases_each_cached_pixel_lease);
        RUN_TEST(test_display_retarget_follows_painted_size);
        RUN_TEST(test_retarget_generation_keeps_tiles_and_fixed_layer);
        RUN_TEST(test_wide_picture_covers_its_box_sharply);
        RUN_TEST(test_late_pictures_load_past_the_limit);
        RUN_TEST(test_svg_retarget_rasterizes_at_painted_size);
        RUN_TEST(test_svg_oversize_initial_raster_preserves_intrinsic_size);
        RUN_TEST(test_svg_display_p3_colors);
        RUN_TEST(test_svg_current_color);
        RUN_TEST(test_svg_css_paints_and_use);
        RUN_TEST(test_svg_shadow_filters);
        RUN_TEST(test_svg_nesting_limits_are_limits);
        RUN_TEST(test_far_svg_background_allocates_no_surface_until_approached);
        RUN_TEST(test_far_svg_background_renders_once_scrolled_to);
        RUN_TEST(test_far_svg_background_memory_returns_to_zero);
        RUN_TEST(test_near_svg_background_parses_once);
        RUN_TEST(test_svg_kept_parse_rasterizes_like_a_fresh_decode);
        RUN_TEST(test_svg_kept_parse_counts_its_owner_after_reclaim);
        RUN_TEST(test_svg_background_distance_follows_scroll_containers);
        puts("image retarget tests passed");
        return 0;
    }
    if (argc == 2 && strcmp(argv[1], "--hidden-images-only") == 0) {
        RUN_TEST(test_markup_priority_skips_hidden_images);
        RUN_TEST(test_svg_sprite_sheet_is_not_an_image);
        puts("hidden image tests passed");
        return 0;
    }
    if (argc == 2 && strcmp(argv[1], "--style-preload-only") == 0) {
        RUN_TEST(test_retired_style_source_keeps_adopted_confinement);
        RUN_TEST(test_revisited_history_owner);
        RUN_TEST(test_image_load_tasks_follow_publication);
        RUN_TEST(test_style_preload_event_promotion);
        RUN_TEST(test_style_preloads_never_crowd_out_stylesheets);
        RUN_TEST(test_stylesheet_sources_insert_in_document_order);
        RUN_TEST(test_adopted_sources_insert_between_existing);
        RUN_TEST(test_adopted_reinsertion_keeps_selector_programs);
    RUN_TEST(test_style_text_child_changes_reach_sheet);
    RUN_TEST(test_adopted_reorder_and_retire_in_place);
    RUN_TEST(test_adopted_retirement_recomputes_keyframes);
    RUN_TEST(test_adopted_sheet_wide_state_still_rebuilds);
    RUN_TEST(test_large_insertions_append_in_place);
    RUN_TEST(test_shadow_only_adoption_keeps_outside_styles);
        RUN_TEST(test_style_text_child_changes_reach_sheet);
        RUN_TEST(test_adopted_reorder_and_retire_in_place);
        RUN_TEST(test_adopted_retirement_recomputes_keyframes);
        RUN_TEST(test_adopted_sheet_wide_state_still_rebuilds);
        RUN_TEST(test_large_insertions_append_in_place);
        RUN_TEST(test_shadow_only_adoption_keeps_outside_styles);
        RUN_TEST(test_full_relayout_reclaims_owner_caches);
        RUN_TEST(test_confined_style_append_keeps_selector_cache);
        RUN_TEST(test_style_append_past_source_bound_keeps_confinement);
        RUN_TEST(test_required_style_rebuild_outranks_semantic_skip);
        RUN_TEST(test_stylesheet_completion_waits_for_checkpoint);
        RUN_TEST(test_svg_use_swap_refreshes_without_rebuild);
        RUN_TEST(test_svg_use_draws_when_its_target_arrives);
        RUN_TEST(test_inline_svg_meets_its_box);
        RUN_TEST(test_image_only_changes_rebuild_images_alone);
        RUN_TEST(test_identical_attribute_writes_need_no_relayout);
        puts("style preload tests passed");
        return 0;
    }
    RUN_TEST(test_pump_and_cancel);
    RUN_TEST(test_overflow_preserves_admitted_stylesheet);
    RUN_TEST(test_inline_script_configured_source_allowance);
    RUN_TEST(test_parser_refusal_stops_speculative_preview_retries);
    RUN_TEST(test_display_retarget_follows_painted_size);
    RUN_TEST(test_retarget_generation_keeps_tiles_and_fixed_layer);
    RUN_TEST(test_wide_picture_covers_its_box_sharply);
    RUN_TEST(test_late_pictures_load_past_the_limit);
    RUN_TEST(test_inline_svg_css_viewport_preserves_circle);
    RUN_TEST(test_inline_svg_font_relative_attributes_use_computed_size);
    RUN_TEST(test_svg_one_dimension_uses_viewbox_ratio);
    RUN_TEST(test_nested_svg_viewports_preserve_atlas_geometry);
    RUN_TEST(test_svg_local_clips_preserve_artwork);
    RUN_TEST(test_svg_solid_luminance_mask);
    RUN_TEST(test_svg_style_mask_type_keyword);
    RUN_TEST(test_svg_decode_keeps_cooperation_allocations);
    RUN_TEST(test_svg_image_failure_keeps_cooperation_allocations);
    RUN_TEST(test_svg_clip_limits_degrade_unclipped);
    RUN_TEST(test_svg_clip_masks_rebuild_only_on_change);
    RUN_TEST(test_retarget_releases_each_cached_pixel_lease);
    RUN_TEST(test_svg_retarget_rasterizes_at_painted_size);
    RUN_TEST(test_svg_oversize_initial_raster_preserves_intrinsic_size);
    RUN_TEST(test_svg_display_p3_colors);
    RUN_TEST(test_svg_current_color);
    RUN_TEST(test_svg_css_paints_and_use);
    RUN_TEST(test_svg_shadow_filters);
    RUN_TEST(test_svg_nesting_limits_are_limits);
    RUN_TEST(test_far_svg_background_allocates_no_surface_until_approached);
    RUN_TEST(test_far_svg_background_renders_once_scrolled_to);
    RUN_TEST(test_far_svg_background_memory_returns_to_zero);
    RUN_TEST(test_near_svg_background_parses_once);
    RUN_TEST(test_svg_kept_parse_rasterizes_like_a_fresh_decode);
    RUN_TEST(test_svg_kept_parse_counts_its_owner_after_reclaim);
    RUN_TEST(test_svg_background_distance_follows_scroll_containers);
    RUN_TEST(test_progressive_preview_is_bounded_and_transient);
    RUN_TEST(test_failed_candidate_rolls_back_presented_preview);
    RUN_TEST(test_progressive_preview_waits_for_external_visuals);
    RUN_TEST(test_markup_priority_survives_preview_pressure);
    RUN_TEST(test_markup_priority_skips_hidden_images);
    RUN_TEST(test_inline_svg_gradient_is_painted);
    RUN_TEST(test_inline_svg_shape_reads_own_color);
    RUN_TEST(test_inline_svg_uses_page_definitions);
    RUN_TEST(test_svg_sprite_sheet_is_not_an_image);
    RUN_TEST(test_background_images_continue_after_useful_paint);
    RUN_TEST(test_background_image_failure_retains_visible_prefix);
    RUN_TEST(test_optional_image_layout_refusal_retains_page);
    RUN_TEST(test_optional_initial_image_refusal_retains_page);
    RUN_TEST(test_initial_layout_pressure_uses_minimal_style);
    RUN_TEST(test_commit_stop_rule_needs_refusal_and_little_room);
    RUN_TEST(test_commit_startup_memory_is_bounded);
    RUN_TEST(test_node_retirement_observer_relocates);
    RUN_TEST(test_runtime_navigation_releases_large_incumbent);
    RUN_TEST(test_mutation_layout_pressure_releases_invalid_incumbent);
    RUN_TEST(test_full_rebuild_style_pressure_stops_scripts);
    RUN_TEST(test_stable_relayout_scroll_defers_author_reflection);
    RUN_TEST(test_static_images_retry_after_transient_idle_failure);
    RUN_TEST(test_visible_lazy_static_image_waits_until_idle);
    RUN_TEST(test_static_svg_publication_refusal_is_clean);
    RUN_TEST(test_visible_lazy_pair_overlaps_transport_and_decode);
    RUN_TEST(test_deferred_jpeg_decode_publishes_on_later_pump);
    RUN_TEST(test_visible_lazy_queue_continues_after_first_pair);
    RUN_TEST(test_noscript_image_fallback_fills_empty_placeholders);
    RUN_TEST(test_focused_deferred_image_follows_active_pair);
    RUN_TEST(test_deferred_image_focus_rotation_preserves_order);
    RUN_TEST(test_visible_lazy_pair_retries_only_failed_suffix);
    RUN_TEST(test_failed_visible_image_retries_after_first_paint);
    RUN_TEST(test_retired_image_job_preserves_replacement);
    RUN_TEST(test_page_resource_turns);
    RUN_TEST(test_web_fonts_begin_after_fallback_layout);
    RUN_TEST(test_streaming_preview_precedes_eof);
    RUN_TEST(test_streaming_preview_cache_follows_parser_frees);
    RUN_TEST(test_streaming_preview_restyles_trailing_siblings);
    RUN_TEST(test_streaming_preview_restyles_keyed_trailing_siblings);
    RUN_TEST(test_streaming_preview_restyles_has_answers);
    RUN_TEST(test_streaming_preview_follows_arriving_stylesheet);
    RUN_TEST(test_streaming_preview_follows_fostered_content);
    RUN_TEST(test_streaming_preview_measures_fostered_text);
    RUN_TEST(test_streaming_preview_follows_content_after_body);
    RUN_TEST(test_streaming_preview_restyles_empty_parent);
    RUN_TEST(test_streaming_preview_measures_growing_text);
    RUN_TEST(test_streaming_preview_follows_merged_body_attributes);
    RUN_TEST(test_streaming_preview_restyles_past_depth_bound);
    RUN_TEST(test_streaming_preview_follows_adoption_agency);
    RUN_TEST(test_streaming_preview_measures_appended_children);
    RUN_TEST(test_streaming_preview_follows_content_fostered_after);
    RUN_TEST(test_streaming_preview_restyles_rows_after_fostered);
    RUN_TEST(test_stale_frame_snapshot_activation);
    RUN_TEST(test_stale_frame_snapshot_pointer);
    RUN_TEST(test_stale_frame_snapshot_refused_rebuild);
    RUN_TEST(test_commit_appends_late_body_style);
    RUN_TEST(test_parser_checkpoint_refusals_preserve_server_dom);
    RUN_TEST(test_parser_head_cssom_preserves_initialization);
    RUN_TEST(test_parser_style_reuse);
    RUN_TEST(test_streamed_declarations_survive_head_wipe);
    RUN_TEST(test_streamed_body_declaration_survives_removal);
    RUN_TEST(test_parser_script_stage_circuit_preserves_actions);
    RUN_TEST(test_parser_transport_failures_do_not_retire_realm);
    RUN_TEST(test_parser_script_stage_watchdog_and_failure_reset);
    RUN_TEST(test_parser_script_mutation_rebinds_live_node);
    RUN_TEST(test_failed_external_parser_source_counts_as_work);
    RUN_TEST(test_parser_mutation_checkpoint_uses_stage_deadline_counted);
    RUN_TEST(test_parser_timers_progress_before_eof);
    RUN_TEST(test_parser_script_stage_clock);
    RUN_TEST(test_parser_script_stage_extended_for_player_page);
    RUN_TEST(test_parser_classic_script_import);
    RUN_TEST(test_parser_insertions_reach_mutation_observers);
    RUN_TEST(test_late_server_actions_refresh_hydration_snapshot);
    RUN_TEST(test_resource_scheduler_refusal_is_not_script_degradation);
    RUN_TEST(test_streaming_preview_drawer);
    RUN_TEST(test_streaming_preview_skips_inert_prefix_layout);
    RUN_TEST(test_streaming_preview_slot_first_screen);
    RUN_TEST(test_streaming_preview_pressure_preserves_final_commit);
    RUN_TEST(test_streaming_stylesheet_continuation_converges);
    RUN_TEST(test_streaming_preview_rejects_incomplete_external_css);
    RUN_TEST(test_streaming_stylesheet_follows_late_viewport);
    RUN_TEST(test_streaming_sheet_survives_script_refusal);
    RUN_TEST(test_parser_blocking_stylesheet_prepared_in_slices);
    RUN_TEST(test_sliced_stylesheet_keeps_document_order);
    RUN_TEST(test_many_body_styles_continue_the_blocking_sheet);
    RUN_TEST(test_stylesheet_overflow_keeps_the_ready_sheet);
    RUN_TEST(test_long_stylesheet_suffix_keeps_the_cascade);
    RUN_TEST(test_parser_progress_moves_after_delivery);
    RUN_TEST(test_streaming_preview_cancel_is_transient);
    RUN_TEST(test_parser_blocking_script_classification);
    RUN_TEST(test_valid_meta_referrer_overrides_response_policy);
    RUN_TEST(test_invalid_meta_referrer_preserves_response_policy);
    RUN_TEST(test_rebuild_without_history_keeps_external_css);
    RUN_TEST(test_finalize_cancellation_is_transactional);
    RUN_TEST(test_candidate_cancel_preserves_late_incumbent_dom);
    RUN_TEST(test_bounded_finalize_preserves_history_pruning);
    RUN_TEST(test_damage_pending_across_publications);
    RUN_TEST(test_relayout_plan_classifies_journal);
    RUN_TEST(test_relayout_damage_tracks_paint_only_fields);
    RUN_TEST(test_relayout_damage_skips_unchanged_middle);
    RUN_TEST(test_provisional_relayout_completes_in_idle_work);
    RUN_TEST(test_extension_reaching_the_end_queues_discovered_visuals);
    RUN_TEST(test_candidate_hook_set_is_transactional);
    RUN_TEST(test_unloaded_candidate_cannot_publish);
    RUN_TEST(test_commit_phase_refusals_keep_incumbent);
    RUN_TEST(test_script_oom_retains_usable_target);
    RUN_TEST(test_late_script_oom_reveals_staged_page_shell);
    RUN_TEST(test_caught_large_allocation_keeps_staged_page_realm);
    RUN_TEST(test_caught_large_allocation_keeps_visible_runtime);
    RUN_TEST(test_caught_allocation_keeps_gradient_presentation);
    RUN_TEST(test_caught_allocation_keeps_bounded_reader_runtime);
    RUN_TEST(test_caught_large_allocation_does_not_reveal_raw_app_shell);
    RUN_TEST(test_memory_exhaustion_restores_torn_down_server_page);
    RUN_TEST(test_caught_memory_stop_restores_torn_down_server_page);
    RUN_TEST(test_memory_rule_hard_ceiling_does_not_reclaim);
    RUN_TEST(test_memory_refusal_keeps_intact_page_and_realm);
    RUN_TEST(test_late_script_oom_frees_queued_frame_messages);
    RUN_TEST(test_frame_window_setup_oom_commits_top_document);
    RUN_TEST(test_frame_error_event_oom_commits_top_document);
    RUN_TEST(test_frame_messaging_refusal_keeps_page_and_realm);
    RUN_TEST(test_frame_retirement_with_unclaimed_response);
    RUN_TEST(test_frame_source_lifetime);
    RUN_TEST(test_frame_source_waits_for_slot);
    RUN_TEST(test_frames_from_memory);
    RUN_TEST(test_frames_from_memory_policy);
    RUN_TEST(test_frame_targets);
    RUN_TEST(test_load_event_waits);
    RUN_TEST(test_load_event_limit);
    RUN_TEST(test_frame_completion_window_state_oom_keeps_page);
    RUN_TEST(test_remote_frame_local_replacement);
    RUN_TEST(test_challenge_frame_collects_idle_parent);
    RUN_TEST(test_frame_completion_oom_cleanup_cannot_erase_failure);
    RUN_TEST(test_frame_completion_author_error_keeps_realm);
    RUN_TEST(test_frame_load_event_oom_retires_realm);
    RUN_TEST(test_child_realm_oom_stops_only_child);
    RUN_TEST(test_child_realm_caught_refusal_keeps_realm);
    RUN_TEST(test_memory_rule_hoard_stops_on_every_surface);
    RUN_TEST(test_memory_rule_oversized_request_kept_on_every_surface);
    RUN_TEST(test_memory_rule_transient_peak_kept);
    RUN_TEST(test_memory_rule_padding_invariant);
    RUN_TEST(test_memory_rule_budget_refusal_as_heap_refusal);
    RUN_TEST(test_memory_rule_third_low_keep_stops);
    RUN_TEST(test_preload_last_owner);
    RUN_TEST(test_dynamic_script_consumes_preload);
    RUN_TEST(test_preload_map_releases_under_pressure);
    RUN_TEST(test_preload_map_releases_unused_after_load);
    RUN_TEST(test_preload_map_byte_bound);
    RUN_TEST(test_hidden_frame_snapshot_drawn_when_shown);
#if defined(TILEFINCH_FRAME_LITE)
    RUN_TEST(test_frame_lite_lazy_realm);
#endif
    RUN_TEST(test_frame_completion_error_event_oom_retires_realm);
    RUN_TEST(test_frame_event_static_relayout_keeps_page);
    RUN_TEST(test_scroll_reflection_static_relayout_keeps_page);
    RUN_TEST(test_cross_origin_image_taints_canvas);
    RUN_TEST(test_legacy_charset_documents_decode);
    RUN_TEST(test_authored_oom_text_does_not_trigger_static_recovery);
    RUN_TEST(test_late_oom_static_relayout_refusal_is_transactional);
    RUN_TEST(test_staged_body_growth_is_bounded);
    RUN_TEST(test_low_memory_replacement_success);
    RUN_TEST(test_streaming_dynamic_stylesheets_are_not_adopted);
    RUN_TEST(test_style_preload_event_promotion);
    RUN_TEST(test_deferred_media_stylesheet_onload_swap);
    RUN_TEST(test_style_preloads_never_crowd_out_stylesheets);
    RUN_TEST(test_stylesheet_sources_insert_in_document_order);
    RUN_TEST(test_adopted_sources_insert_between_existing);
    RUN_TEST(test_adopted_reinsertion_keeps_selector_programs);
    RUN_TEST(test_in_place_programs_beside_packed_words);
    RUN_TEST(test_sheet_changes_reach_synchronous_reads);
    RUN_TEST(test_style_scope_matches_cold_cache);
    RUN_TEST(test_style_scope_overflow_and_mixed_turns);
    RUN_TEST(test_style_scope_install_refusals);
    RUN_TEST(test_style_scope_many_shadow_style_instances);
    RUN_TEST(test_full_relayout_reclaims_owner_caches);
    RUN_TEST(test_confined_style_append_keeps_selector_cache);
    RUN_TEST(test_style_append_past_source_bound_keeps_confinement);
    RUN_TEST(test_retired_style_source_keeps_adopted_confinement);
    RUN_TEST(test_revisited_history_owner);
    RUN_TEST(test_required_style_rebuild_outranks_semantic_skip);
    RUN_TEST(test_stylesheet_completion_waits_for_checkpoint);
    RUN_TEST(test_svg_use_swap_refreshes_without_rebuild);
    RUN_TEST(test_svg_use_draws_when_its_target_arrives);
    RUN_TEST(test_inline_svg_meets_its_box);
    RUN_TEST(test_image_only_changes_rebuild_images_alone);
    RUN_TEST(test_identical_attribute_writes_need_no_relayout);
    RUN_TEST(test_dynamic_stylesheet_event_rescan_is_reentrant_safe);
    RUN_TEST(test_stylesheet_event_microtask_exception_is_nonfatal);
    RUN_TEST(test_many_and_lost_stylesheet_links_report);
    RUN_TEST(test_dynamic_stylesheet_href_base_and_reinsert_lifecycle);
    RUN_TEST(test_low_memory_external_script_incumbent_falls_back);
    RUN_TEST(test_low_memory_replacement_failure_boundaries);
    RUN_TEST(test_authoritative_layout_resumes_across_finalize_ticks);
    RUN_TEST(test_resumable_layout_cancel_preserves_incumbent);
    RUN_TEST(test_response_headers_precede_parser_script_and_viewport);
    RUN_TEST(test_response_csp_gates_parser_and_resource_paths);
    RUN_TEST(test_frame_response_policy_precedes_child_execution);
    RUN_TEST(test_frame_eval_obeys_child_response_policy);
    RUN_TEST(test_preload_settlement_releases_scheduler_slots);
    RUN_TEST(test_raw_scanner_preloads_parser_blocking_script);
    RUN_TEST(test_compiled_stylesheet_reuse_stays_in_navigation_ram);
    RUN_TEST(test_static_document_reuses_compiled_stylesheet);
    RUN_TEST(test_static_stylesheet_cache_follows_dark_preference);
    RUN_TEST(test_compiled_stylesheet_cache_rechecks_inline_nonce);
    RUN_TEST(test_compiled_stylesheet_cache_rechecks_link_authority);
    RUN_TEST(test_cached_stylesheet_preserves_user_context_guard);
    RUN_TEST(test_compiled_stylesheet_head_reuse_matches_fresh_load);
    RUN_TEST(test_compiled_stylesheet_reuse_follows_dark_preference);
    RUN_TEST(test_streaming_sheet_follows_mid_load_dark_flip);
    RUN_TEST(test_compiled_head_key_follows_root_theme);
    RUN_TEST(test_head_reuse_follows_user_css_changes);
    RUN_TEST(test_head_reuse_follows_reader_and_font_percent);
    RUN_TEST(test_head_reuse_drops_sheet_of_changed_head_link);
    RUN_TEST(test_head_reuse_skips_body_link_page);
    RUN_TEST(test_head_reuse_back_takes_whole_sheet);
    RUN_TEST(test_head_reuse_take_survives_budget_refusal);
    RUN_TEST(test_late_user_css_reaches_committed_sheet);
    RUN_TEST(test_critical_ch_body_is_not_page_visible);
    RUN_TEST(test_redirected_critical_ch_retries_final_origin);
    RUN_TEST(test_window_name_follows_top_level_navigation);
    RUN_TEST(test_canvas_surface_survives_and_updates_without_relayout);
    RUN_TEST(test_canvas_fallback_text_mutation_remains_replaced);
    RUN_TEST(test_canvas_oversized_dimensions_are_bounded);
    RUN_TEST(test_many_canvases_are_all_shown);
    RUN_TEST(test_canvas_draw_image_accepts_loaded_html_image);
    RUN_TEST(test_image_load_tasks_follow_publication);
    RUN_TEST(test_load_layout_allowance_skips_unchanged_reads);
    RUN_TEST(test_load_layout_browser_reads_do_not_build);
    RUN_TEST(test_load_layout_first_build_is_estimated);
    RUN_TEST(test_load_layout_estimate_indexes_the_rules);
    RUN_TEST(test_detached_canvas_publishes_when_inserted);
    RUN_TEST(test_navigation_keeps_server_dom_after_author_script_error);
    RUN_TEST(test_document_script_refresh_failure_stops_following_scripts);
    RUN_TEST(test_iframe_discovery_weak_handle_survives_reclaim);
    RUN_TEST(test_delayed_import_after_module_pipeline_failure);
#undef RUN_TEST
    puts("navigation load tests passed");
    return 0;
}

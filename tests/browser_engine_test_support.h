#ifndef TILEFINCH_BROWSER_ENGINE_TEST_SUPPORT_H
#define TILEFINCH_BROWSER_ENGINE_TEST_SUPPORT_H

#include "tilefinch/script_loader.h"
#include "tilefinch/browser_engine.h"
#include "tilefinch/platform.h"
#include "tilefinch_test_clocks.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef TILEFINCH_TEST_SOURCE_DIR
#define TILEFINCH_TEST_SOURCE_DIR "."
#endif

#define MIB (1024u * 1024u)
#define CHECK(condition) do {                                                \
    if (!(condition)) {                                                      \
        fprintf(stderr, "ENGINE CHECK failed at %s:%d: %s\n",                 \
                __FILE__, __LINE__, #condition);                             \
        return 1;                                                            \
    }                                                                        \
} while (0)

uint64_t frame_checksum(const uint16_t *pixels, size_t pixel_count);
lxb_dom_node_t *test_reader_find_id(lxb_dom_node_t *root, const char *wanted);
int test_loading_interaction_journey(void);
int test_text_content_does_not_retain_scratch(void);
int test_script_focus_adoption(void);
int test_late_script_text_focus_adoption(void);
int test_boot_window_check_backs_off(void);
int test_idle_page_drains_wrapper_cleanups(void);
int test_large_incumbent_realm_retired_for_navigation(void);
int test_deferred_script_navigation(void);
int test_textarea_rows_geometry(void);
int test_scroll_into_view_resolves_margin_math(void);
int test_computed_style_geometry_records(void);
int test_computed_style_consulted_bits(void);
int test_cache_verify_cases(void);
int test_grid_fr_rows_share_after_content(void);
int test_grid_auto_row_stretch_and_focus_clip(void);
int test_inset_pseudo_disc(void);
int test_night_mode_prefers_dark(void);
int test_scroll_after_document_growth(void);
int test_declared_var_and_script_form_submission(void);
int test_native_form_submission_sends_script_entries(void);
int test_native_form_submission_large_bodies(void);
int test_form_submitter_overrides(void);
int test_no_content_navigation_stays(void);
int test_keyboard_commit_fires_change(void);
int test_module_dependency_prefetch(void);
int test_script_free_browsing_journey(void);
int test_background_interruption_journey(void);
int test_deferred_startup_journey(void);
int test_retired_realm_keeps_image_queue(void);
int test_deferred_image_admission_yields_to_input(void);
int test_deferred_image_publication_survives_rebuild(void);
int test_deferred_images_paint_on_oversized_pages(void);
int test_positioned_card_images_publish_by_paint(void);
int test_deferred_unsized_visible_images_load_first(void);
int test_deferred_image_pair_shares_one_flow(void);
int test_relayout_image_load_while_deferred_decode_held(void);
int test_given_up_deferred_batch_keeps_script_images(void);
int test_filtered_page_fixed_images_publish_by_paint(void);
int test_full_image_table_gives_far_aliases_up_to_a_scan(void);
int test_page_images_on_demand(void);
int test_spent_image_count_yields_to_the_reader(void);
int test_memory_refused_raster_is_fetched_once(void);
int test_given_up_image_fetch_is_adopted(void);
int test_removed_image_fetch_is_not_requested_again(void);
int test_finished_parked_response_is_released(void);
int test_svg_limit_recovers_when_its_constraint_changes(void);
int test_painted_size_svg_masks_fit_the_decoded_quota(void);
int test_svg_decode_limit_waits_for_decoded_bytes(void);
int test_cooperate_boundary_dispatch(void);
int test_cooperate_boundary_phase_names(void);
int test_cooperate_boundaries_reach_frontend(void);
int test_raster_decode_checkpoints_borrow_render_shell(void);

#endif

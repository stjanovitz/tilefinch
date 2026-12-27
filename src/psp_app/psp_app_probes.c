/* Bodies of the PSP application's validation probes (psp_app_probes.h). */
#define TF_PROBE_BODIES 1
#include "psp_app_probes.h"
#include "psp_app_validation.h"
#include "tilefinch/update.h"

void tf_probe_psp_app_media_room(TilefinchMediaRoom step,
                                 size_t needed_bytes)
{
    if (step != TILEFINCH_MEDIA_ROOM_NONE)
        printf("tilefinch-media-room: step=%s needed=%u\n",
               step == TILEFINCH_MEDIA_ROOM_SCRIPTS_STOPPED
                   ? "scripts-stopped" : "optional",
               (unsigned) needed_bytes);
}

void tf_probe_psp_app_basic_recovery_reload(
    bool shown, const ReaderDocumentAnalysis *analysis)
{
    printf("tilefinch-basic-recovery: reload=%s nodes=%u "
           "truncated=%d\n", shown ? "yes" : "no",
           (unsigned) analysis->extracted_nodes,
           (int) analysis->extraction_truncated);
}

void tf_probe_psp_app_basic_recovery_available(
    const ReaderDocumentAnalysis *analysis)
{
    printf("tilefinch-basic-recovery: available=yes forms=%u "
           "anchors=%u truncated=%d\n",
           (unsigned) analysis->retained_forms,
           (unsigned) analysis->mapped_anchors,
           (int) analysis->extraction_truncated);
}

void tf_probe_psp_app_basic_recovery_prompt(void)
{
    printf("tilefinch-basic-recovery: available=yes prompt=ask\n");
}

void tf_probe_psp_app_basic_recovery_unavailable(
    const ReaderDocumentAnalysis *analysis)
{
    printf("tilefinch-basic-recovery: available=no prepared=%d "
           "visited=%u nodes=%u bytes=%u forms=%u anchors=%u "
           "truncated=%d bounded=%d\n",
           (int) analysis->prepared, (unsigned) analysis->visited_nodes,
           (unsigned) analysis->extracted_nodes,
           (unsigned) analysis->extracted_bytes,
           (unsigned) analysis->retained_forms,
           (unsigned) analysis->mapped_anchors,
           (int) analysis->extraction_truncated,
           (int) analysis->bounded_out);
}

void tf_probe_psp_app_basic_default(bool shown,
                                    const ReaderDocumentAnalysis *analysis)
{
    printf("tilefinch-basic-default: shown=%s nodes=%u dropped=%u "
           "text=%u truncated=%d\n", shown ? "yes" : "no",
           (unsigned) analysis->extracted_nodes,
           (unsigned) analysis->dropped_controls,
           (unsigned) analysis->visible_text_bytes,
           (int) analysis->extraction_truncated);
}

void tf_probe_psp_app_pointer_dispatch(uint64_t started_us, unsigned phase,
                                       bool changed)
{
    uint64_t elapsed = sceKernelGetSystemTimeWide() - started_us;
    if (elapsed > UINT64_C(33000))
        printf("tilefinch-pointer-dispatch: phase=%u elapsed=%lluus changed=%d\n",
               phase, (unsigned long long) elapsed,
               changed ? 1 : 0);
}

void tf_probe_psp_app_script_form_submission(const TilefinchAction *action)
{
    printf("tilefinch-script-form-submission: method=%.8s url=\"%.200s\" "
           "body=%zu\n", action->method, action->url, action->body_length);
}

void tf_probe_psp_app_script_navigation(bool record_history, const char *url)
{
    printf("tilefinch-script-navigation: history=%d url=\"%.200s\"\n",
           record_history ? 1 : 0, url);
}

void tf_probe_psp_app_page_memory_retirement(const char *url)
{
    printf("tilefinch-page-memory-retirement: url=\"%.120s\"\n", url);
}

#ifdef TILEFINCH_PSP_LIVE_NETWORK
void tf_probe_psp_app_network_keyboard(const PspNetwork *network,
                                       PspNetworkStatus before)
{
    if (network->status != before)
        printf("tilefinch-network-keyboard: status=%s elapsed=%lluus pump=%lluus\n",
            psp_network_status_name(network->status),
            (unsigned long long) network->elapsed_us,
            (unsigned long long) network->last_pump_us);
}
#endif

void tf_probe_psp_app_details_preview_play(void)
{
    printf("tilefinch-details-preview: play-before-commit\n");
}

void tf_probe_psp_app_placeholder_present(size_t placeholders, bool scrolled)
{
    printf("tilefinch-placeholder-present: placeholders=%zu "
           "scrolled=%d\n", placeholders, scrolled ? 1 : 0);
}

void tf_probe_psp_app_display_tick(int rc)
{
    if (rc < 0) psp_log_printf("tilefinch-display-tick: rc=%d\n", rc);
}

void tf_probe_psp_app_media_stage_copied(uint64_t *stage_total_us,
                                         uint64_t copy_started_us)
{
    *stage_total_us +=
        (uint64_t) sceKernelGetSystemTimeWide() - copy_started_us;
}

void tf_probe_psp_app_media_stage_finished(PspMediaSession *media,
                                           uint64_t stage_total_us)
{
    /* Read only by the validation media-job report. */
    media->present_stage_frames++;
    media->present_stage_total_us += stage_total_us;
    if (stage_total_us > media->present_stage_max_us)
        media->present_stage_max_us = stage_total_us;
}

void tf_probe_psp_app_preview_published(
    PspNavigationCooperate *cooperate, bool shown, const uint16_t *pixels,
    uint64_t presented_us)
{
    /* Only owner-thread preview publications come through here. Log after
       releasing the presentation fence, and only when the visible position
       or raster completeness changes. A scroll mutation alone is not proof
       that the PSP actually showed the moved frame. */
    TilefinchPreview viewport;
    if (shown && cooperate->preview_receipts < 8u
        && (psp_input_script_running() || psp_validation_preview_scroll == 1)
        && cooperate->view != NULL
        && tilefinch_view_preview(cooperate->view, &viewport)
        && viewport.pixels == pixels
        && (cooperate->preview_receipts == 0u
            || viewport.scroll_y != cooperate->preview_receipt_y
            || viewport.complete != cooperate->preview_receipt_complete)) {
        cooperate->preview_receipts++;
        cooperate->preview_receipt_y = viewport.scroll_y;
        cooperate->preview_receipt_complete = viewport.complete;
        printf("tilefinch-preview-published: at-us=%llu y=%d complete=%u\n",
               (unsigned long long) presented_us,
               viewport.scroll_y, viewport.complete ? 1u : 0u);
    }
}

void tf_probe_psp_app_cooperation_unserviced(uint64_t started_us)
{
    uint64_t elapsed = sceKernelGetSystemTimeWide()
        - started_us;
    if (elapsed >= UINT64_C(100000))
        printf("tilefinch-runtime-cooperation: unserviced=%lluus\n",
               (unsigned long long) elapsed);
}

void tf_probe_psp_app_supervisor_input_queued(
    const char *scope, unsigned queued, unsigned dropped)
{
    if (queued != 0
        || dropped != 0) {
        printf("tilefinch-ui-supervisor-input: scope=%s queued=%u "
               "dropped=%u\n",
               scope == NULL ? "unknown" : scope,
               queued,
               dropped);
    }
}

void tf_probe_psp_app_supervisor_input_replay(uint32_t pressed,
                                              unsigned remaining)
{
    printf("tilefinch-ui-supervisor-input: replay=0x%04x remaining=%u\n",
           (unsigned) pressed,
           remaining);
}

void tf_probe_psp_app_focus_preview(int action)
{
    printf("tilefinch-focus-preview: at-us=%llu action=%d\n",
           (unsigned long long) sceKernelGetSystemTimeWide(),
           action);
}

void tf_probe_psp_app_offline_preview(
    const PspOfflineStore *store, bool prepared, bool cancelled,
    uint64_t started_us)
{
    const PspUiOfflineAppPreview *shown =
        psp_offline_store_app_preview(store);
    printf("tilefinch-offline-app-op: op=preview ok=%u "
           "cancelled=%u elapsed=%lluus captured=%u unavailable=%u "
           "bytes=%llu status=\"%s\"\n",
           prepared ? 1u : 0u, cancelled ? 1u : 0u,
           (unsigned long long) (sceKernelGetSystemTimeWide()
                                 - started_us),
           shown == NULL ? 0u : (unsigned) shown->captured_resources,
           shown == NULL ? 0u
                         : (unsigned) shown->unavailable_resources,
           shown == NULL ? 0ull
               : (unsigned long long) shown->estimated_bytes,
           psp_offline_store_status(store));
}

void tf_probe_psp_app_offline_install(
    const PspOfflineStore *store, bool saved, bool cancelled,
    uint64_t started_us)
{
    printf("tilefinch-offline-app-op: op=install ok=%u "
           "cancelled=%u elapsed=%lluus status=\"%s\"\n",
           saved ? 1u : 0u, cancelled ? 1u : 0u,
           (unsigned long long) (sceKernelGetSystemTimeWide()
                                 - started_us),
           psp_offline_store_status(store));
}

void tf_probe_psp_app_offline_recompile(
    const PspOfflineStore *store, bool recompiled, bool cancelled,
    unsigned id, uint64_t started_us)
{
    printf("tilefinch-offline-app-op: op=recompile ok=%u "
           "cancelled=%u id=%u elapsed=%lluus status=\"%s\"\n",
           recompiled ? 1u : 0u, cancelled ? 1u : 0u,
           id,
           (unsigned long long) (sceKernelGetSystemTimeWide()
                                 - started_us),
           psp_offline_store_status(store));
}

void tf_probe_psp_app_glyph_offered(unsigned pack, unsigned offer_mask)
{
    printf("tilefinch-glyph-offer: offered pack=%u scripts=0x%04x\n",
           pack, offer_mask);
}

void tf_probe_psp_app_glyph_offer_answer(unsigned answer, unsigned pack)
{
    printf("tilefinch-glyph-offer: answer=%u pack=%u\n",
           answer, pack);
}

void tf_probe_psp_app_glyph_reattach_relayout(
    uint64_t started_us, bool relaid, unsigned attached_mask)
{
    printf("tilefinch-glyph-stage: reattach-relayout ms=%u relaid=%u "
           "attached=0x%04x\n",
           (unsigned) ((tilefinch_platform_monotonic_time_us()
                        - started_us) / 1000u),
           relaid ? 1u : 0u, attached_mask);
}

void tf_probe_psp_app_glyph_installed(unsigned pack, bool from_offer,
                                      unsigned attached_mask)
{
    printf("tilefinch-glyph-component: installed pack=%u offer=%u "
           "attached=0x%04x\n", pack, from_offer ? 1u : 0u,
           attached_mask);
}

void tf_probe_psp_app_glyph_install_ended(unsigned pack, const char *message)
{
    printf("tilefinch-glyph-offer: install-ended pack=%u message=\"%s\"\n",
           pack, message == NULL ? "" : message);
}

void tf_probe_psp_app_glyph_failed(unsigned pack, const char *failure)
{
    printf("tilefinch-glyph-component: failed pack=%u message=\"%s\"\n",
           pack, failure);
}

void tf_probe_psp_app_glyph_lazy_attached(uint16_t attached_before,
                                          uint16_t attached_mask)
{
    if (attached_mask != attached_before) {
        printf("tilefinch-glyph-component: lazy-attached=0x%04x "
               "total=0x%04x\n",
               (unsigned) (attached_mask &
                           (uint16_t) ~attached_before),
               (unsigned) attached_mask);
    }
}

void tf_probe_psp_app_glyph_removed(unsigned pack, bool removed,
                                    unsigned selection)
{
    printf("tilefinch-glyph-component: remove pack=%u result=%s "
           "selection=%u\n",
           pack, removed ? "ok" : "failed",
           selection);
}

void tf_probe_psp_app_microphone_started(bool synthetic)
{
    printf("tilefinch-microphone: started synthetic=%u\n",
           synthetic ? 1u : 0u);
}

void tf_probe_psp_app_microphone_stopped(uint64_t ran_us, unsigned blocks,
                                         unsigned peak)
{
    printf("tilefinch-microphone: stopped ms=%llu blocks=%u peak=%u\n",
           (unsigned long long) (ran_us / 1000u),
           blocks, peak);
}

void tf_probe_psp_app_microphone_prompt_answer(int step, uint64_t open_us)
{
    printf("tilefinch-microphone: prompt answer=%d open-ms=%llu\n", step,
           (unsigned long long) (open_us / 1000u));
}

void tf_probe_psp_app_activation(
    TilefinchView *view, uint64_t started_us, size_t relayouts_before,
    bool activated, const TilefinchAction *action)
{
    psp_vprobe_activation(view, started_us,
                          relayouts_before, activated, action);
}

void tf_probe_psp_app_provider_handoff_armed(
    TilefinchView *view, const Budget *budget, size_t target)
{
    printf("tilefinch-provider-handoff: phase=armed "
           "pressure=%d free=%zu target=%zu\n",
           tilefinch_view_reclaim_pending(view) ? 1 : 0,
           budget_remaining(budget),
           target);
}

void tf_probe_psp_app_details_preview_presented(bool shown, uint64_t press_us)
{
    uint64_t press = press_us;
    if (shown && press)
        printf("tilefinch-details-preview: press-to-present-us=%llu input-us=%llu\n",
               (unsigned long long)(sceKernelGetSystemTimeWide() - press),
               (unsigned long long)press);
}

void tf_probe_psp_app_script_text_focus_adopted(void)
{
    printf("tilefinch-script-text-focus: adopted=1\n");
}

void tf_probe_psp_app_chrome_glyph_preload(void)
{
    PspUiChromeGlyphPreload preload = psp_ui_chrome_glyph_preload();
    printf("tilefinch-chrome-glyphs: preloaded=%u scale=%u elapsed=%lluus\n",
           preload.glyphs, preload.scale,
           (unsigned long long) preload.elapsed_us);
}

void tf_probe_psp_app_heavy_memory_rescue(int screen)
{
    printf("tilefinch-heavy: memory-rescue=1 screen=%d\n",
           screen);
}

void tf_probe_psp_app_heavy_state(
    PspInteractiveState *interactive, const ScriptHeavyState *state,
    const NavigationHeavyFrames *frames, int screen)
{
    if ((unsigned) state->page_class != interactive->heavy_logged_class
        || state->waiting_scripts != interactive->heavy_logged_waiting) {
        interactive->heavy_logged_class = (unsigned) state->page_class;
        interactive->heavy_logged_waiting = state->waiting_scripts;
        printf("tilefinch-heavy: class=%u script=%zu estimate-ms=%u "
               "waiting=%zu/%zu needed=%zu free=%zu text=%zu "
               "oversized=%zu answered=%d frames-waiting=%zu screen=%d\n",
               (unsigned) state->page_class, state->script_bytes,
               (unsigned) state->estimate_ms, state->waiting_scripts,
               state->waiting_bytes, state->memory_needed, state->memory_free,
               state->visible_text_bytes, state->oversized_scripts,
               state->answered ? (state->allowed ? 1 : 0) : -1,
               frames->waiting_scripts,
               screen);
    }
}

void tf_probe_psp_app_boot_exit_to(const char *exit_to)
{
    printf("tilefinch-psp-script: exit-to=%s\n",
           exit_to[0] == '\0' ? "none" : exit_to);
}

void tf_probe_psp_app_activation_feedback(bool busy, uint64_t input_started_us)
{
    if (busy) {
        printf("tilefinch-activation-feedback: shown=1 elapsed=%lluus\n",
               (unsigned long long) (sceKernelGetSystemTimeWide()
                   - input_started_us));
    }
}

void tf_probe_psp_app_page_dialog_closed(unsigned kind, unsigned outcome,
                                         uint64_t open_us)
{
    printf("tilefinch-page-dialog: close kind=%u outcome=%u open-ms=%llu\n",
           kind, outcome,
           (unsigned long long) (open_us / 1000u));
}

void tf_probe_psp_app_script_cache_boot(bool overridden, bool site_data,
                                        bool option, bool enabled)
{
    printf("tilefinch-script-cache: boot overridden=%d site-data=%d "
           "option=%d enabled=%d\n",
           overridden ? 1 : 0,
           site_data ? 1 : 0,
           option
               ? 1 : 0,
           enabled
               ? 1 : 0);
}

void tf_probe_psp_app_boot_storage(const char *program_dir)
{
    psp_power_log_battery("boot", PSP_POWER_TEST_OFF, 0);
    uint64_t validation_free_space = 0;
    bool validation_free_space_ok =
        tilefinch_update_query_free_space(
            program_dir, &validation_free_space);
    printf(
        "tilefinch-update-storage: boot-probe=%s available=%llu "
        "directory=%s\n",
        validation_free_space_ok ? "ok" : "failed",
        (unsigned long long) validation_free_space,
        program_dir);
}

void tf_probe_psp_app_first_frame(const uint16_t *frame, size_t pixels)
{
    printf("tilefinch-psp-script: frame-hash=%016llx ui-state=%zuB\n",
           (unsigned long long)
               psp_frame_hash(frame, pixels),
           psp_ui_state_bytes());
}

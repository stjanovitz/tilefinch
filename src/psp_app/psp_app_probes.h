/* The PSP application's validation probes (src/tf_probe.h): the reports
   its steps make in a validation log. The bodies are in psp_app_probes.c,
   which only PSP validation builds compile. The measurement hooks with
   state of their own are in psp_app_validation.h. */
#ifndef TILEFINCH_PSP_APP_PROBES_H
#define TILEFINCH_PSP_APP_PROBES_H

#include "psp_app_internal.h"
#include "tf_probe.h"
#include "tilefinch/media_access.h"

/* The media platform asked the page for room. */
void tf_probe_psp_app_media_room(TilefinchMediaRoom step,
                                 size_t needed_bytes);

/* Basic view recovery and default: what the analysis found and what the
   application did with it. */
void tf_probe_psp_app_basic_recovery_reload(
    bool shown, const ReaderDocumentAnalysis *analysis);
void tf_probe_psp_app_basic_recovery_available(
    const ReaderDocumentAnalysis *analysis);
void tf_probe_psp_app_basic_recovery_prompt(void);
void tf_probe_psp_app_basic_recovery_unavailable(
    const ReaderDocumentAnalysis *analysis);
void tf_probe_psp_app_basic_default(bool shown,
                                    const ReaderDocumentAnalysis *analysis);

/* A page pointer dispatch that began at `started_us`. */
void tf_probe_psp_app_pointer_dispatch(uint64_t started_us, unsigned phase,
                                       bool changed);

/* Navigations a script asked for, and a page retired for memory. */
void tf_probe_psp_app_script_form_submission(const TilefinchAction *action);
void tf_probe_psp_app_script_navigation(bool record_history, const char *url);
void tf_probe_psp_app_page_memory_retirement(const char *url);

#ifdef TILEFINCH_PSP_LIVE_NETWORK
/* A keyboard-time network pump that changed the connection's status. */
void tf_probe_psp_app_network_keyboard(const PspNetwork *network,
                                       PspNetworkStatus before);
#endif

void tf_probe_psp_app_details_preview_play(void);
void tf_probe_psp_app_placeholder_present(size_t placeholders, bool scrolled);

/* scePowerTick's result for the display-only tick. */
void tf_probe_psp_app_display_tick(int rc);

/* Staging one video picture for the graphics engine: each copy adds its
   time to `stage_total_us`, and the finished picture is charged to the
   session's report. */
void tf_probe_psp_app_media_stage_copied(uint64_t *stage_total_us,
                                         uint64_t copy_started_us);
void tf_probe_psp_app_media_stage_finished(PspMediaSession *media,
                                           uint64_t stage_total_us);

/* An owner-thread preview publication, reported when the visible position
   or raster completeness changed. */
void tf_probe_psp_app_preview_published(
    PspNavigationCooperate *cooperate, bool shown, const uint16_t *pixels,
    uint64_t presented_us);

/* A runtime cooperation scope that ended without being serviced, and the
   page input the supervisor queued or replayed. */
void tf_probe_psp_app_cooperation_unserviced(uint64_t started_us);
void tf_probe_psp_app_supervisor_input_queued(
    const char *scope, unsigned queued, unsigned dropped);
void tf_probe_psp_app_supervisor_input_replay(uint32_t pressed,
                                              unsigned remaining);

/* The native focus preview shown before a deferred activation. */
void tf_probe_psp_app_focus_preview(int action);

/* Offline app operations, each begun at `started_us`. */
void tf_probe_psp_app_offline_preview(
    const PspOfflineStore *store, bool prepared, bool cancelled,
    uint64_t started_us);
void tf_probe_psp_app_offline_install(
    const PspOfflineStore *store, bool saved, bool cancelled,
    uint64_t started_us);
void tf_probe_psp_app_offline_recompile(
    const PspOfflineStore *store, bool recompiled, bool cancelled,
    unsigned id, uint64_t started_us);

/* Script glyph packs: the offer, its answer, and what installing,
   attaching and removing a pack did. */
void tf_probe_psp_app_glyph_offered(unsigned pack, unsigned offer_mask);
void tf_probe_psp_app_glyph_offer_answer(unsigned answer, unsigned pack);
void tf_probe_psp_app_glyph_reattach_relayout(
    uint64_t started_us, bool relaid, unsigned attached_mask);
void tf_probe_psp_app_glyph_installed(unsigned pack, bool from_offer,
                                      unsigned attached_mask);
void tf_probe_psp_app_glyph_install_ended(unsigned pack, const char *message);
void tf_probe_psp_app_glyph_failed(unsigned pack, const char *failure);
void tf_probe_psp_app_glyph_lazy_attached(uint16_t attached_before,
                                          uint16_t attached_mask);
void tf_probe_psp_app_glyph_removed(unsigned pack, bool removed,
                                    unsigned selection);

/* Microphone capture. Levels only: how long it ran, how many blocks it
   captured and the loudest sample. */
void tf_probe_psp_app_microphone_started(bool synthetic);
void tf_probe_psp_app_microphone_stopped(uint64_t ran_us, unsigned blocks,
                                         unsigned peak);
void tf_probe_psp_app_microphone_prompt_answer(int step, uint64_t open_us);

/* A page activation that began at `started_us` (the cadence report's
   psp_vprobe_activation), the provider handoff it armed, and the video
   details preview it presented. */
void tf_probe_psp_app_activation(
    TilefinchView *view, uint64_t started_us, size_t relayouts_before,
    bool activated, const TilefinchAction *action);
void tf_probe_psp_app_provider_handoff_armed(
    TilefinchView *view, const Budget *budget, size_t target);
void tf_probe_psp_app_details_preview_presented(bool shown, uint64_t press_us);

void tf_probe_psp_app_script_text_focus_adopted(void);
void tf_probe_psp_app_chrome_glyph_preload(void);

/* Heavy pages: a memory rescue, and the page's script cost whenever its
   class or waiting scripts change. */
void tf_probe_psp_app_heavy_memory_rescue(int screen);
void tf_probe_psp_app_heavy_state(
    PspInteractiveState *interactive, const ScriptHeavyState *state,
    const NavigationHeavyFrames *frames, int screen);

void tf_probe_psp_app_boot_exit_to(const char *exit_to);

/* The busy indicator an activation showed, measured from its input. */
void tf_probe_psp_app_activation_feedback(bool busy, uint64_t input_started_us);

void tf_probe_psp_app_page_dialog_closed(unsigned kind, unsigned outcome,
                                         uint64_t open_us);

/* Why the compiled-script cache stayed off at boot. */
void tf_probe_psp_app_script_cache_boot(bool overridden, bool site_data,
                                        bool option, bool enabled);

/* Boot: battery state and the free space where updates are staged. */
void tf_probe_psp_app_boot_storage(const char *program_dir);

/* The first frame's hash and the size of the interface state. */
void tf_probe_psp_app_first_frame(const uint16_t *frame, size_t pixels);

#endif

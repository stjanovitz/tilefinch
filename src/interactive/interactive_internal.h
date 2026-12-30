/* The interactive lab (psp-browser-interactive-lab): a host test and
   measurement tool that loads a page and drives the engine from command
   line options and a command script.

   src/interactive_main.c        options, engine setup, the page load,
                                 its reports, the host platform callbacks
                                 and main()
   src/interactive/
     interactive_commands.c      the command table and loop: rendering,
                                 drains, history, inspection and the
                                 private console (private_snapshot.inc)
     interactive_media.c         the host media session and the page-media
                                 commands (embed hop, check, record)
     interactive_diagnostics.c   usage, the HTTP replay ledger, visual
                                 evidence, DOM lookups and dumps, and the
                                 text metrics dump

   Names one unit defines and another uses carry the interactive_ prefix
   and are declared below. Private to these files: nothing outside the
   lab includes this header. */
#ifndef TILEFINCH_INTERACTIVE_INTERNAL_H
#define TILEFINCH_INTERACTIVE_INTERNAL_H

#include <ctype.h>
#include "tilefinch/app_provider.h"
#include "tilefinch_test_faults.h"
#include "image_svg_decode_internal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <errno.h>
#include <limits.h>
#include <unistd.h>
#include <fcntl.h>

#include <lexbor/dom/interface.h>
#include <lexbor/dom/interfaces/attr.h>
#include <lexbor/dom/interfaces/comment.h>
#include <lexbor/dom/interfaces/element.h>
#include <lexbor/html/interfaces/element.h>
#include <lexbor/html/interfaces/template_element.h>
#include <lexbor/html/serialize.h>

#include "tilefinch/browser_engine.h"
#include "tilefinch/budget.h"
#include "tilefinch/content_blocker.h"
#include "tilefinch/controller.h"
#include "tilefinch/work_vector.h"
#include "tilefinch/fetch.h"
#include "tilefinch/font.h"
#include "tilefinch/glyph_component.h"
#include "tilefinch/host_media.h"
#include "tilefinch/media_candidates.h"
#include "tilefinch/media_failure_message.h"
#ifdef TILEFINCH_HAVE_MEDIA_REPLAY_CHECK
#include "tilefinch/media_replay_check.h"
#endif
#include "tilefinch/navigation.h"
#include "tilefinch/platform.h"
#include "tilefinch/psp_ui.h"
#include "tilefinch/psp_media_present.h"
#include "tilefinch/render.h"
#include "tilefinch/request_context.h"
#include "tilefinch/script_loader.h"
#include "tilefinch/session.h"
#include "tilefinch/url.h"
#include "tilefinch/site_adapter.h"
#include "tilefinch/youtube_resolver.h"
#include "tilefinch/youtube_lite.h"
#include "tilefinch/youtube_login.h"
#include "diagnostic_trace.h"

#define MIB (1024u * 1024u)
#define KIB (1024u)
#define VISUAL_EVIDENCE_MAX_FRAMES 64
#define VISUAL_EVIDENCE_LINE_LIMIT 32768
#define VISUAL_EVIDENCE_TEXT_LIMIT 4096
#define TEXT_METRICS_RUN_LIMIT 4096
#define TEXT_METRICS_TEXT_LIMIT 1024

typedef struct {
    int scroll_y[VISUAL_EVIDENCE_MAX_FRAMES];
    size_t frame_count;
    bool overflow;
} VisualEvidenceFrames;

typedef struct {
    TilefinchPlatformInput pending_input;
    bool input_pending;
    size_t input_polls;
    size_t asset_reads;
    size_t frames_presented;
    uint64_t last_frame_hash;
    const char *first_frame_output;
    bool first_frame_written;
    uint64_t last_checkpoint_us, max_gap_us;
    char gap_phase[48];
} HostPlatformSimulator;

typedef struct {
    HostMediaPlayer *player;
    Budget *budget;
    PspUiMediaState ui;
    PspUiMediaPresentation ui_presentation;
    uint64_t generation;
    bool route_enabled;
    bool native_player;
    bool pace_real_time;
    bool pending_open;
    bool open_failed;
    bool suspended_for_internal_view;
    bool seek_preview_started;
    bool seek_preview_was_playing;
    int64_t dom_node_handle;
    uint16_t *seek_preview_pixels;
    size_t last_decoded_frames;
    unsigned no_frame_ms;
    char source[NAVIGATION_URL_LIMIT];
} InteractiveMediaSession;

typedef struct {
    uint64_t raster_us;
    uint64_t frame_us;
    uint64_t focus_us;
    uint64_t present_us;
    uint64_t total_us;
    uint64_t setup_us, tiles_us, overflow_us, sticky_us, fixed_us;
} InteractionPaintTiming;

typedef struct {
    char path[2048];
    char input[4096];
    char text[1024];
    char reference[2048];
    char script[4096];
    char url[NAVIGATION_URL_LIMIT];
    ControllerAction action;
    ScriptResult script_result;
    size_t latency_samples;
    uint64_t latency_total_us;
    uint64_t latency_max_us;
    uint64_t latency_dispatch_us;
    uint64_t latency_cache_us;
    uint64_t latency_paint_us;
} InteractiveCommandScratch;

/* The loop state a command handler reads (interactive_run_command_loop's arguments). */
typedef struct {
    BrowserEngine *engine;
    Budget *budget;
    NavigationSession *navigation;
    BrowserController *controller;
    TileCache *cache;
    InteractiveMediaSession *media;
    InteractiveCommandScratch *scratch;
    const char *output_dir;
    bool capture_frames;
    bool pace_real_time;
    VisualEvidenceFrames *visual_frames;
} LabCommandContext;

/* src/interactive_main.c: the host platform simulator */
extern HostPlatformSimulator *interactive_host_platform_simulator;

/* src/interactive/interactive_commands.c: the command loop */
char *interactive_read_file(Budget *budget, const char *path, size_t *length);
bool interactive_apply_user_css(NavigationSession *navigation, const char *path);
bool interactive_loop_render(BrowserEngine *engine, TileCache *cache,
                             NavigationSession *navigation,
                             const BrowserController *controller,
                             const InteractiveMediaSession *media,
                             const char *path, InteractionPaintTiming *timing);
bool interactive_loop_history(BrowserEngine *engine,
                              NavigationSession *navigation,
                              BrowserController *controller, bool forward,
                              const char *user_css);
bool interactive_run_command_loop(FILE *commands, bool interactive,
                                  const char *output_dir, BrowserEngine *engine,
                                  Budget *budget,
                                  NavigationSession *navigation,
                                  BrowserController *controller, TileCache *cache,
                                  uint16_t *frame, size_t frame_pixels,
                                  InteractiveMediaSession *media,
                                  const char *user_css, bool capture_frames,
                                  bool pace_real_time,
                                  VisualEvidenceFrames *visual_frames,
                                  int private_console_fd);

/* src/interactive/interactive_media.c: media */
void interactive_media_init(InteractiveMediaSession *media,
                            bool route_enabled,
                            bool pace_real_time,
                            const FontFace *title_font);
void interactive_media_print_status(const InteractiveMediaSession *media);
bool interactive_media_open(InteractiveMediaSession *media,
                            Budget *budget,
                            NavigationSession *navigation,
                            const char *source,
                            bool native_player,
                            char *error, size_t error_size);
void interactive_media_destroy(InteractiveMediaSession *media);
bool interactive_media_sync_route(InteractiveMediaSession *media,
                                  Budget *budget,
                                  NavigationSession *navigation);
bool interactive_media_button(InteractiveMediaSession *media,
                              NavigationSession *navigation,
                              TileCache *cache,
                              uint32_t button);
bool interactive_media_activate_at(InteractiveMediaSession *media,
                                   NavigationSession *navigation,
                                   TileCache *cache,
                                   int x, int y);
bool interactive_media_advance(InteractiveMediaSession *media,
                               NavigationSession *navigation,
                               TileCache *cache,
                               unsigned elapsed_ms,
                               bool *frame_changed);
void interactive_media_composite(const InteractiveMediaSession *media,
                                 const NavigationSession *navigation,
                                 uint16_t *frame,
                                 int width, int height, int stride);
bool interactive_embed_hop_begin(const LabCommandContext *context,
                                 ControllerAction *action);
bool interactive_embed_hop_step(const LabCommandContext *context,
                                const char *user_css);
void interactive_report_media_protected(void);
bool interactive_cmd_media(const LabCommandContext *context,
                           const char *line, char *argument,
                           bool *changed, bool *reset_cache, bool *ok,
                           size_t *frame_number);

/* src/interactive/interactive_diagnostics.c: diagnostics */
void interactive_usage(const char *program);
void interactive_print_http_replay_ledger(void);
bool interactive_visual_evidence_record_frame(VisualEvidenceFrames *frames,
                                              const NavigationSession *navigation);
bool interactive_print_visual_evidence_record(
    const NavigationSession *navigation, const char *marker,
    bool marker_found, const char *body_preview, size_t body_preview_length,
    const ExternalScriptMetrics *script_metrics,
    const ScriptDeterministicReplayDiagnostics *replay,
    const VisualEvidenceFrames *frames);
lxb_dom_node_t *interactive_find_element_id(lxb_dom_node_t *node,
                                            const char *wanted);
void interactive_collect_node_text(lxb_dom_node_t *node, char *output,
                                   size_t capacity, size_t *used);
bool interactive_diagnostic_text_checksum(lxb_dom_node_t *root, size_t *bytes,
                                          uint32_t *hash);
lxb_dom_node_t *interactive_find_external_script(lxb_dom_node_t *node);
void interactive_trace_interaction_state(NavigationSession *navigation,
                                         const char *phase);
void interactive_dump_probe_dom(lxb_dom_node_t *node, unsigned depth,
                                size_t *remaining);
bool interactive_dump_text_metrics(const char *path, const LayoutDocument *layout);

#endif

#ifndef TILEFINCH_PSP_MEDIA_SESSION_H
#define TILEFINCH_PSP_MEDIA_SESSION_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "tilefinch/psp_media_presentation_gate.h"
#include "tilefinch/psp_media_scrub.h"
#include "tilefinch/browser_profile.h"
#include "tilefinch/budget.h"
#include "tilefinch/cancellation.h"
#include "tilefinch/content_security_policy.h"
#include "tilefinch/font.h"
#include "tilefinch/install_paths.h"
#include "tilefinch/media_backend.h"
#include "tilefinch/media_candidates.h"
#include "tilefinch/media_file.h"
#include "tilefinch/media_http.h"
#include "tilefinch/media_mp4.h"
#include "tilefinch/navigation.h"
#include "tilefinch/offline_library.h"
#include "tilefinch/psp_media_present.h"
#include "tilefinch/psp_media_hls.h"
#include "tilefinch/psp_media_state.h"
#include "tilefinch/psp_swdec_component.h"
#include "tilefinch/psp_ui.h"
#include "tilefinch/session.h"
#include "tilefinch/youtube_resolver.h"
#include "tilefinch/youtube_subtitles.h"
#include "tilefinch/youtube_playlist.h"

typedef enum {
    PSP_MEDIA_JOB_NONE = 0,
    PSP_MEDIA_JOB_OPEN_RESOLVE,
    PSP_MEDIA_JOB_OPEN_VIDEO_RANGE,
    PSP_MEDIA_JOB_OPEN_VIDEO_DEMUX,
    PSP_MEDIA_JOB_OPEN_VIDEO_PRIME,
    PSP_MEDIA_JOB_OPEN_AUDIO_RANGE,
    PSP_MEDIA_JOB_OPEN_AUDIO_DEMUX,
    PSP_MEDIA_JOB_OPEN_DECODER_PREPARE,
    PSP_MEDIA_JOB_OPEN_PLAYBACK,
    PSP_MEDIA_JOB_SEEK_PREPARE,
    PSP_MEDIA_JOB_SEEK_PRIME,
    PSP_MEDIA_JOB_SEEK_DECODE,
    PSP_MEDIA_JOB_PREVIEW_RESTORE_PREPARE,
    PSP_MEDIA_JOB_PREVIEW_RESTORE_DECODE
} PspMediaJobPhase;

typedef struct {
    YoutubeStream stream;
    char video_path[OFFLINE_LIBRARY_DIRECTORY_LIMIT + 40u];
    char audio_path[OFFLINE_LIBRARY_DIRECTORY_LIMIT + 40u];
} PspMediaOfflineSource;

typedef enum {
    PSP_MEDIA_NETWORK_READY = 0,
    PSP_MEDIA_NETWORK_WAIT,
    PSP_MEDIA_NETWORK_FAILED
} PspMediaNetworkStatus;

typedef struct {
    void *context;
    void *profile_context;
    uint64_t (*now_us)(void *context);
    bool (*cancel_requested)(void *context);
    size_t (*free_memory)(void *context);
    size_t (*maximum_free_block)(void *context);
    bool (*resolve_offline)(
        void *context, const char *url, PspMediaOfflineSource *source);
    void (*profile_changed)(void *context, uint64_t now_us);
    bool (*write_failure_report)(
        void *context, const char *stage, const char *detail,
        const char *url, long http_status, int native_result);
    const TilefinchInstallPaths *install_paths;
    /* Optional: when allocation refuses a software-decoder or HLS source
       open, take the page's next memory step (browser_engine_make_media_room)
       and say
       whether one was taken, so the open is tried again. `*stage` starts
       at 0 for each open. */
    void *memory_context;
    bool (*make_room)(void *context, size_t needed_bytes, unsigned *stage);
    /* Pumped association admission after the old pipeline has retired.
       begin publishes one demand; later calls only sample its outcome. */
    void *network_context;
    PspMediaNetworkStatus (*prepare_network)(void *context, bool begin);
    /* Optional: the loading supervisor's presentation fence (AU-05), the
       signatures of psp_presentation_fence_acquire/release. A supervised
       media scope draws a copy of `ui` that points at ui_presentation;
       psp_media_init installs these as that presentation's fence, which
       its writers take for the store alone (PspUiMediaPresentation). */
    bool (*fence_acquire)(void);
    void (*fence_release)(bool held);
} PspMediaSessionPlatform;

typedef struct {
    Budget *budget;
    BrowserSession *session;
    BrowserProfile *profile;
    const char *profile_path;
    MediaHttpRange *range;
    MediaHttpRange *audio_range;
    MediaFileRange *file_range;
    MediaFileRange *audio_file_range;
    MediaMp4Demux *demux;
    MediaMp4Demux *audio_demux;
    PspMediaHlsContext *hls;
    MediaSampleSource hls_source;
    MediaSampleSource hls_audio_source;
    MediaPlayback *playback;
    MediaVideoFrame frame;
    PspUiMediaState ui;
    PspUiMediaPresentation ui_presentation;
    YoutubeStream stream;
    YoutubeTrackPreferences track_preferences;
    YoutubeCaptionCatalog *caption_catalog;
    YoutubeSubtitleDocument *subtitles;
    YoutubeSubtitleBuilder *subtitle_builder;
    uint64_t subtitle_request_id;
    size_t subtitle_received_bytes;
    size_t subtitle_cue_cursor;
    const char *subtitle_shown_source;
    /* Scripts in the captions shown so far, which the page may not use. */
    uint16_t caption_glyph_scripts;
    bool subtitle_request_attempted;
    YoutubeSubtitleRetry subtitle_extension_retry;
    /* The initial resolver retains URLs only for the six presented tracks.
       A side resolver is a fail-soft fallback for a missing/expired catalog;
       it never owns or replaces the live A/V pipeline. */
    YoutubeResolveJob *caption_resolver_job;
    bool caption_resolution_pending;
    YoutubeResolveJob *resolver_job;
    YoutubePlaylistQueue *playlist;
    bool playlist_end_handled;
    /* A focused result's resolver may already be complete or in flight when
       Play is pressed. It waits here until the open service has destroyed the
       previous pipeline, then becomes resolver_job without restarting. */
    YoutubeResolveJob *prepared_resolver_job;
    PspMediaSessionPlatform platform;
    PspSwdecComponent swdec;
    /* Physical decoder selection for this pipeline. Lifecycle authority
       remains in the media machine; once swdec has taken the ME this fact is
       sticky until process shutdown. */
    bool use_swdec;
    uint8_t decoder_profile_idc;
    /*
     * The cooperate scope's token for the open transaction currently being
     * pumped, or NULL outside one. The platform cancel_requested callback
     * reads the process-global scope, which is correct only for as long as
     * the invariant "the active scope is this open job's scope" holds. Keeping
     * the caller's own token here makes open-side cancellation depend on what
     * the caller passed rather than on that invariant.
     */
    const TilefinchCancellation *open_cancellation;
    uint64_t generation;
    uint64_t clock_us;
    /* The presentation gate (psp_media_presentation_gate.h). After a
       non-preview seek, frames before the floor are prerequisites and stay
       internal. Audio stays at the requested AU while video privately walks
       from the preceding random-access point to the floor. Initial playback
       instead waits in the startup preroll for the decoded-picture queue to
       fill before audio establishes the clock. */
    PspMediaSeekFloor seek_floor;
    PspMediaAudioHold audio_hold;
    /* The next elapsed interval can straddle a held/playing boundary. An
       accepted DAC cursor remains authoritative; wall-clock fallback must
       not bill the preceding paused or preroll work as playback. */
    bool clock_resume_pending;
    /* A prepared picture awaiting its audio deadline still owns its source
       claim. Retry publication before retiring/replacing that picture. */
    bool presentation_deferred;
    /* One routine HLS delivery visit owed after this frame's presentation. */
    bool hls_delivery_deferred;
    PspMediaStartupPreroll startup;
    bool have_frame;
    /* Physical open service has been requested but has not entered its first
       pump phase. Lifecycle authority lives in machine.state. */
    bool open_service_pending;
    bool open_network_pending;
    bool system_suspended;
    bool system_resume_playing;
    bool suspended_for_internal_view;
    /* The tentative seek the user is making (psp_media_scrub.h). */
    PspMediaScrub scrub;
    uint16_t *seek_preview_pixels;
    unsigned no_frame_ms;
    unsigned decode_no_progress_ms;
    /*
     * The first-frame watchdog. `first_frame_started_us` is the last observed
     * progress, not the start of the attempt: `first_frame_opened_us` holds
     * the absolute cap's origin. `first_frame_pump_us` accumulates time spent
     * inside the bounded decode pump since that progress, which separates a
     * starved network from a stalled decoder.
     */
    uint64_t first_frame_started_us;
    uint64_t first_frame_opened_us;
    uint64_t first_frame_pump_us;
    size_t first_frame_bytes;
    /* Validation-log bookkeeping only; shipping builds never read it. */
    bool first_frame_codec_logged;
    size_t decode_last_packets;
    /* Range bytes at the previous advance. A refill that is still on the wire
       is progress, and the stall watchdog must not mistake it for a hung
       decoder now that units return instead of waiting. */
    size_t decode_last_range_bytes;
    /* Wedge detector: the packet count and the moment it last moved, so a
       pipeline that stops submitting while it still has queued samples or
       bytes in flight names the resource it is stuck on exactly once. */
    size_t stall_last_packets;
    uint64_t stall_since_us;
    bool stall_reported;
    bool decode_job_pending;
    /*
     * Refused-access-unit recovery, armed by psp_media_set_refusal_reset.
     *
     * The refusal itself is detected on the codec worker, which publishes it
     * exactly as it always has -- a counter and a log line -- and then carries
     * on. These are the browser thread's side: the refusal total it has
     * already accounted for, so an advance that collected a job can tell a
     * fresh refusal from an old one, and a count of the resets it performed.
     * The worker never reads or waits on either.
     */
    size_t refusal_reset_seen_refusals;
    unsigned refusal_resets;
    /* Physical recovery service and one-shot presentation-boundary facts.
       Lifecycle authority remains exclusively in machine.state. */
    bool recovery_service_active;
    bool pause_boundary_pending;
    /* The source-hold actuator can remain set briefly while a Buffering exit
       event is committed. It is not a second lifecycle state. Presentation
       pauses while the fixed HTTP windows continue filling; no Memory Stick
       cache participates. */
    bool buffering_service_active;
    bool buffering_started_during_startup;
    bool network_buffer_slow_logged;
    bool startup_buffer_applied;
    uint64_t network_starved_since_us;
    uint64_t network_buffer_ready_since_us;
    uint64_t network_buffer_started_us;
    uint64_t network_buffer_total_us;
    size_t network_buffer_source_blocks_seen;
    unsigned network_buffer_events;
    /* One prolonged-buffer snapshot and one terminal snapshot may be useful
       for a route, but neither belongs on the hot path. The lifetime count
       bounds Memory Stick writes even across many failing routes. */
    unsigned failure_report_level;
    unsigned failure_report_writes;
    /* Physical admission reservation for active online media delivery. It
       survives bounded pipeline rebuilds; a terminal panel, route exit, or
       shutdown releases it. Lifecycle authority remains in the machine. */
    bool transport_priority_held;
    bool range_pump_audio_first;
    unsigned video_lookahead_limit;
    uint64_t video_lookahead_next_sample_us;
    BrowserYoutubeQuality requested_quality;
    /* Snapshot of the global YouTube transport preference for this route.
       It is sampled once at open so a settings write cannot mutate a live
       pipeline underneath its range/demux ownership. */
    bool audio_only;
    bool quality_fallback_attempted;
    /* A playback that outlives its pipeline: where a rebuilt pipeline
       resumes, then the seek that takes it there (psp_media_scrub.h). */
    PspMediaContinuation continuation;
    /* What becomes of a highlighted time at the next safe point: a scrub
       target a retry interrupted is highlighted again after the committed
       position is restored, and Cross pressed during a job is committed
       (psp_media_scrub.h). Continuation data for the invoked service, not a
       parallel lifecycle state. */
    PspMediaPendingTarget pending_target;
    /* Validation accounting only; this never selects a lifecycle edge or
       service. A backend-recreating backward seek earns one completion only
       after the replacement pipeline has opened at its target. Keeping this
       outside PspMediaMachine prevents telemetry from becoming authority. */
    bool reopen_seek_completion_pending;
    bool resume_profile_dirty;
    unsigned transport_reresolve_attempts;
    uint64_t transport_refresh_rearm_us;
    uint64_t transport_next_expiry_check_us;
    bool offline_source;
    /* A provider result may open the native player without replacing the
       document underneath it. While this is set, the route is bound to the
       navigation generation which launched it rather than to the current
       document URL. */
    bool provider_direct_route;
    /* A document-owned <video> route uses the same decoder/presenter as the
       provider, but its source is an ordinary authorized HTTP subresource. */
    bool page_source;
    /* A document-owned <audio> uses the page-source request authority but
       selects the existing audio-only demux/backend path. */
    bool page_audio;
    bool page_hls;
    /* The page audio probe answered MPEG audio: open it through the MP3
       source (psp_media_hls_create_mp3). Length 0 is a live stream. */
    bool page_mp3;
    bool page_mp3_seekable;
    uint64_t page_mp3_length;
    /* The open stopped to ask whether this page's plain-HTTP audio stream
       may play (the failure panel shows the question). */
    bool insecure_audio_offer;
    /* The open was refused by a remembered decline for this site. */
    bool insecure_audio_blocked;
    /* Narrowed after a selected HLS variant proved unusable on the firmware
       decoder -- an undeclared profile that is High, or a coding firmware
       refuses -- so the master is selected again at the software bound. */
    PspMediaHlsSelectionBound hls_selection_bound;
    /* The page's further renditions, packed by media_candidates, tried in
       order when the current one is refused for its geometry or profile or
       its request returns 4xx. Budget-owned; NULL when there are none. */
    char *page_candidates;
    size_t page_candidates_length;
    size_t page_candidates_cursor;
    bool page_candidate_advancing;
    TilefinchRequestMode page_media_mode;
    TilefinchCredentialsMode page_media_credentials;
    int64_t page_media_node_handle;
    /* Prepared page-media requests keep their cookie, redirect, CORS and PNA
       authority on the browser thread. The scheduler delegates only each
       already-authorized hop to the PSP transport worker. */
    FetchScheduler *page_media_probe_scheduler;
    uint64_t page_media_probe_request;
    uint64_t page_media_report_us;
    char page_document_url[NAVIGATION_URL_LIMIT];
    /* The opening document's enforced CSP. Playback may outlive the page
       wrapper, and every redirect hop of a page media request is checked
       against media-src, so the session keeps one budget-owned copy. It is
       allocated only for a page that sent a policy, overwritten in place
       by the next page open, and released at shutdown. */
    TilefinchContentSecurityPolicy *page_content_security_policy;
    /* One line per opened stream: the clock re-anchors on every later frame
       once a decoder is behind, and a per-frame line would be the log. */
    bool clock_resync_logged;
    unsigned quality_fallbacks;
    uint64_t present_scale_total_us;
    uint64_t present_scale_max_us;
    size_t present_scale_frames;
    /*
     * The graphics-engine presenter's own cost, separated because it has two
     * halves that behave differently: building the display list is a fixed
     * handful of microseconds, while the sync is the CPU blocked until the GE
     * has finished writing the buffer the chrome compositor is about to
     * touch. Only the second scales with the picture.
     */
    uint64_t present_ge_submit_total_us;
    uint64_t present_ge_sync_total_us;
    uint64_t present_ge_sync_max_us;
    /* Of that sync, the part actually blocked after the pump returned. */
    uint64_t present_ge_wait_total_us;
    uint64_t present_ge_wait_max_us;
    size_t present_ge_frames;
    /* Presents the identity skip retired without redrawing anything. */
    size_t present_skipped_frames;
    /*
     * The picture currently staged in the caller's EDRAM texture buffer. The
     * staging itself is not owned here: it lives in the video layout's own
     * VRAM (see include/tilefinch/psp_display.h), because the device measured
     * the engine's texture read at 10,312us out of main memory against 456us
     * to write the frame -- 96% of a video frame was that read, and EDRAM is
     * the memory the engine is fast against.
     */
    uint64_t present_stage_identity;
    int present_stage_source_column;
    int present_stage_texture_width;
    size_t present_stage_frames;
    uint64_t present_stage_total_us;
    uint64_t present_stage_max_us;
    /* A stage copy for this picture is running on the DMA worker and a join is
       owed before the graphics engine may sample the texture. When set, the
       present feeds the decoder while the copy runs and collects it, and the
       stage total it records is the residual wait after that feeding -- the
       main-thread cost the overlap did not hide, near zero when it worked. */
    bool present_stage_async;
    /* Where that copy is going and how much of it, kept so the pixel signature
       can be re-taken from the staged bytes once the join has landed. The
       async path is the shipping one, and it is the path on which the copy's
       source is read by a controller running in parallel -- which is exactly
       the case a metadata-only check cannot speak for. */
    uint32_t *present_stage_pixels;
    int present_stage_width;
    int present_stage_rows;
    /* Whether the texture the engine is about to sample is that staged copy or
       the decoder's own surface. The pump that fills the engine's draw feeds
       video only in the first case; in the second the engine is reading the
       memory a newly emitted picture would overwrite. */
    bool present_texture_staged;
    /*
     * The picture whose staging DMA could not be joined, or -1.
     *
     * Its slot is quarantined in the backend and its claim is still standing,
     * so the release that would normally have happened at the join is owed
     * until the presenter observes the abandoned transfer end. Holding the
     * generation as well as the slot is what makes that late release name the
     * same picture the copy read rather than whatever the slot holds by then.
     */
    int dma_quarantine_slot;
    uint32_t dma_quarantine_generation;
    /* True from the timed-out join until the playback that posted the
       transfer is destroyed: only that session is failed if it expires. */
    bool dma_quarantine_owned;
    /* The feed taken immediately before the frame blocks for the vertical
       blank, and what it handed the worker to do during it. */
    size_t prevblank_frames;
    size_t prevblank_submitted;
    /*
     * What the playing pump actually got through per browser frame. The
     * decoder needs about 73 access units a second for 240p30 with 44.1 kHz
     * AAC; whether it gets them is a question about units per frame, and
     * whether the frame ran out of slice or ran out of work.
     */
    size_t pump_frames;
    size_t pump_units;
    size_t pump_units_submitted;
    size_t pump_slice_exhausted;
    size_t pump_unit_cap;
    uint64_t pump_total_us;
    uint64_t pump_max_unit_us;
    /* The units run inside a present, while the graphics engine had the
       destination and the CPU had nothing else to do. Counted apart from the
       frame's own pump so the report says where the feed came from. */
    size_t pump_draw_frames;
    size_t pump_draw_units;
    size_t pump_draw_submitted;
    uint64_t pump_draw_us;
    /*
     * The interactive loop's own period, sampled where the loop reaches the
     * media every frame.
     *
     * The present is fully decomposed -- stage, submit, draw-pump, engine
     * wait -- and those four summed to 22.4ms of a 22.5ms measured present,
     * so nothing is hidden inside it. What was hidden is everything outside
     * it: a device cycle delivered 15s of content over a far longer window
     * with a 22.5ms present, and no counter said where the rest of each frame
     * went. This is that number, and the present subtracted from it is the
     * part of the frame the media path does not own.
     */
    unsigned slow_unit_reports;
    bool advance_previous_playing;
    uint64_t advance_previous_us;
    uint64_t advance_period_total_us;
    uint64_t advance_period_max_us;
    size_t advance_periods;
    /* The same period, split by whether the frame it measures was actively
       playing. A slow open or a buffering pause has its own UI and cannot be
       read as a playback hitch; only the playing bucket's max is a hitch a
       viewer would see. */
    uint64_t advance_playing_period_max_us;
    uint64_t advance_playing_period_total_us;
    size_t advance_playing_periods;
    /* The steady-state bucket: the same playing periods with the warmup frames
       (open, first decode, the one-time connection handshake) and any lone
       pathological stall left out, so the sustained cadence a viewer sees is
       not conflated with a one-time startup cost. This total divided by its
       count is the real presented frame-period; its reciprocal is the rate. */
    uint64_t advance_playing_settled_total_us;
    size_t advance_playing_settled_periods;
    /* What the open rendition's earlier codec backends decoded and refused
       (a >=30 s rewind, a suspend or a track change reopens the backend and
       restarts its counters); zero at each new rendition. Keeps "refused
       its opening pictures" a property of the rendition. */
    size_t rendition_prior_pictures;
    size_t rendition_prior_refusals;
    size_t accumulated_decoded_video_frames;
    size_t accumulated_dropped_video_frames;
    size_t accumulated_discarded_seek_video_frames;
    size_t accumulated_video_claims;
    size_t accumulated_video_claims_displayed;
    size_t accumulated_video_claims_dropped;
    size_t accumulated_video_claims_quiesced;
    size_t accumulated_audio_packets;
    unsigned accumulated_native_errors;
    size_t peak_external_bytes;
    /* The backend may refuse a stats copy while its firmware worker owns the
       job slot. Keep the last complete snapshot so lifecycle completion and
       teardown never turn a healthy run into a zero-counter report merely
       because they sampled during that short ownership window. */
    MediaBackendStats backend_stats_snapshot;
    uint64_t backend_stats_snapshot_us;
    bool backend_stats_snapshot_valid;
    unsigned seek_completions;
    uint64_t last_resume_saved_us;
    uint64_t resume_output_us;
    bool resume_output_observed;
    bool resume_output_blocked;
    char source[NAVIGATION_URL_LIMIT];
    char offline_video_path[OFFLINE_LIBRARY_DIRECTORY_LIMIT + 40u];
    char offline_audio_path[OFFLINE_LIBRARY_DIRECTORY_LIMIT + 40u];
    PspMediaJobPhase job_phase;
    /* Opportunistic present/wait feeds must not consume a one-shot codec
       failure. The ordinary advance owns recovery and drains this message. */
    char present_error[192];
    uint64_t job_target_us;
    uint64_t job_actual_us;
    uint64_t job_prime_audio_us;
    uint64_t job_restore_us;
    uint64_t job_started_us;
    uint64_t job_phase_started_us;
    uint64_t job_maximum_unit_us;
    /* Next moment an open transaction says where it is. See
       psp_media_open_report: a stuck open used to be indistinguishable from a
       finished one in a log. */
    uint64_t open_report_next_us;
    size_t job_units;
    bool job_preview;
    bool job_resume_playing;
    uint8_t job_prime_ready_mask;
    /* This seek's prime already fell back to its keyframe
       (psp_media_seek_prime_fallback). */
    bool job_prime_fell_back;
    /*
     * Always-on lifecycle authority. Validation builds retain a read-only
     * projection of displaced flags and owned resources so a device run can
     * detect drift; decoded pictures, range chunks, and audio blocks never
     * enter this reducer.
     */
    PspMediaMachine machine;
    PspMediaServiceToken service;
    bool dispatch_active;
    bool deferred_event_valid;
    PspMediaEvent deferred_event;
    const char *deferred_checkpoint;
    uint32_t stale_service_completions;
    uint32_t deferred_dispatch_overflows;
    /* Page audio's listening view. The label names the audio until the
       stream does: the element's title attribute, else the page's title.
       The station fields come from the stream's icy-name/icy-genre headers
       (adopted once per pipeline); the source is the stream's host, and
       unencrypted means a secure page plays it over plain HTTP. All are
       kept for the route, across retries and reconnects. */
    char page_media_label[96];
    char audio_station[96];
    char audio_detail[PSP_UI_MEDIA_AUDIO_TEXT_CAPACITY];
    char audio_source[PSP_UI_MEDIA_AUDIO_TEXT_CAPACITY];
    bool audio_unencrypted;
    bool audio_station_checked;
    /* The listening view's last presented second and state, so the panel
       repaints when they change and not otherwise. */
    uint32_t audio_view_signature;
#ifdef TILEFINCH_PSP_VALIDATION_LOG
    /* Four bounded startup samples are retained in RAM and printed only at
       teardown. Logging while playback begins can itself stall host0 long
       enough to manufacture the skew this trace is intended to measure. */
    uint64_t startup_trace_opened_us;
    uint64_t startup_trace_first_frame_elapsed_us;
    uint64_t startup_trace_first_audio_elapsed_us;
    uint64_t startup_trace_presented_elapsed_us;
    uint64_t startup_trace_elapsed_us[4];
    uint64_t startup_trace_audio_us[4];
    uint64_t startup_trace_video_us[4];
    uint64_t startup_trace_clock_us[4];
    uint8_t startup_trace_valid[4];
    uint8_t startup_trace_count;
    bool startup_trace_first_frame_seen;
    bool startup_trace_first_audio_seen;
    bool startup_trace_presented_seen;
    /* Why selected captions have not started yet: per-frame admission
       refusals by gate (not playing, buffering/preroll/refill, reserve, frame
       budget) and admissions. Reported when the player closes. */
    uint32_t subtitle_gate_counts[5];
    uint32_t controller_events;
    uint32_t controller_mismatches;
    uint32_t controller_violations;
    uint32_t controller_last_mismatch;
    unsigned controller_trace_head;
    unsigned controller_trace_count;
    PspMediaEventType controller_trace_event[16];
    PspMediaSessionState controller_trace_from[16];
    PspMediaSessionState controller_trace_to[16];
    uint32_t controller_trace_violations[16];
    const char *controller_trace_checkpoint[16];
#endif
} PspMediaSession;

#ifdef TILEFINCH_PSP_VALIDATION_LOG
void psp_media_validation_set_full_audio_window(bool enabled);
#endif

void psp_media_init(
    PspMediaSession *media, Budget *budget, BrowserSession *session,
    BrowserProfile *profile, const char *profile_path,
    const FontFace *title_font, const PspMediaSessionPlatform *platform);
void psp_media_default_track_preferences(
    const BrowserProfile *profile, YoutubeTrackPreferences *preferences);
void psp_media_pipeline_destroy(PspMediaSession *media);
bool psp_media_backend_stats_snapshot(
    PspMediaSession *media, MediaBackendStats *stats);
/* Final process teardown. Unlike the user-facing close path this never
   retains a dormant decoder and never persists navigation state. */
void psp_media_shutdown(PspMediaSession *media);
/*
 * Choose how a refused access unit is recovered. Off, the refusal is skipped
 * and decoding continues, which is what shipping does. On, the session resets
 * and reprimes the decoder and resumes from the next keyframe.
 *
 * Process-wide and published once from boot configuration, beside
 * media_psp_backend_set_au_dump and for the same reason: the choice is made
 * before any session exists to carry it, and every session a boot produces
 * gets the recovery that boot asked for.
 */
void psp_media_set_refusal_reset(bool enabled);
uint64_t psp_media_duration_us(const PspMediaSession *media);
void psp_media_note_resume_output(PspMediaSession *media, uint64_t pts_us);
void psp_media_clear_resume_evidence(PspMediaSession *media);
bool psp_media_record_resume(PspMediaSession *media, bool persist);
/*
 * Release firmware/audio/network-facing media state across PSP suspend while
 * retaining the route, UI, and timestamp needed to reopen after resume.
 */
void psp_media_suspend(PspMediaSession *media);
void psp_media_resume(PspMediaSession *media);
bool psp_media_open_work_pending(const PspMediaSession *media);
/* A playback continuing across a pipeline rebuild whose timeline still takes
 * input: scrub, commit, cancel, play/pause (psp_media_scrub.h). */
bool psp_media_continuation_accepts_input(const PspMediaSession *media);
/* Conservative page-Budget headroom for the selected decoder working set,
   playback packet, and bounded open-time remainder. Used only to decide
   whether optional browser caches need pressure reclamation before open. */
size_t psp_media_startup_headroom_bytes(const PspMediaSession *media);
/*
 * Enforce the open transaction's deadline and cancellation on a frame that
 * does not pump it.
 *
 * The interactive loop suppresses psp_media_advance while a page navigation
 * owns the cooperate scope, and an open that nothing is pumping still has to
 * be bounded and still has to answer CIRCLE. Call this on every frame an open
 * is pending, whether or not the pump also runs; returns true when the
 * transaction was retired.
 */
bool psp_media_open_watchdog(PspMediaSession *media);
bool psp_media_decode_work_pending(const PspMediaSession *media);
void psp_media_prepare_route(
    PspMediaSession *media, const char *url, uint64_t generation);
bool psp_media_open_provider_route(
    PspMediaSession *media, const char *url, uint64_t backing_generation);
bool psp_media_open_playlist_route(PspMediaSession *, const char *play_url,
                                 const char *playlist_url, uint64_t generation);
bool psp_media_open_provider_route_prepared(
    PspMediaSession *media, const char *url, uint64_t backing_generation,
    YoutubeResolveJob **prepared_resolver_job);
bool psp_media_open_page_source(
    PspMediaSession *media, const char *source_url,
    const char *document_url, uint64_t generation,
    int64_t node_handle, TilefinchRequestMode mode,
    TilefinchCredentialsMode credentials,
    const TilefinchContentSecurityPolicy *content_security_policy,
    bool autoplay, bool reload_source);
/* Names page media opened just now: the element's title attribute or, when
   it has none, the page's title. Either may be NULL. */
void psp_media_set_page_media_label(PspMediaSession *media,
                                    const char *element_title,
                                    const char *page_title);
bool psp_media_open_page_audio(
    PspMediaSession *media, const char *source_url,
    const char *document_url, uint64_t generation,
    int64_t node_handle, TilefinchRequestMode mode,
    TilefinchCredentialsMode credentials,
    const TilefinchContentSecurityPolicy *content_security_policy,
    bool autoplay, bool reload_source);
bool psp_media_open_page_hls(
    PspMediaSession *media, const char *source_url,
    const char *document_url, uint64_t generation,
    int64_t node_handle, TilefinchRequestMode mode,
    TilefinchCredentialsMode credentials,
    const TilefinchContentSecurityPolicy *content_security_policy,
    bool autoplay, bool reload_source);
/* The page CSP that page media requests carry, or NULL when the opening
   document sent none. */
const TilefinchContentSecurityPolicy *psp_media_page_content_security_policy(
    const PspMediaSession *media);
/* Opens a page's video candidates: url first, then, when the native route
   refuses it (see media_candidate_refused), each packed alternate in turn.
   A candidate that cannot start at all is skipped at once. Every candidate
   carries the opening document's CSP. */
bool psp_media_open_page_candidates(
    PspMediaSession *media, const char *url, MediaDiscoveryKind kind,
    const char *alternates, size_t alternates_length,
    const char *document_url, uint64_t generation, int64_t node_handle,
    TilefinchRequestMode mode, TilefinchCredentialsMode credentials,
    const TilefinchContentSecurityPolicy *content_security_policy);
/* Opens the page's next remaining candidate; false when none is left. */
bool psp_media_open_next_page_candidate(PspMediaSession *media);
void psp_media_page_candidates_release(PspMediaSession *media);
bool psp_media_request_seek(
    PspMediaSession *media, uint64_t target_us, bool preview);
void psp_media_cancel_decode(PspMediaSession *media);
void psp_media_close(PspMediaSession *media);
/*
 * Release a deliberately retained, hidden playback pipeline before another
 * optional subsystem (notably the voice model) needs its contiguous memory.
 * Visible playback is never disturbed.
 */
bool psp_media_reclaim_hidden_pipeline(PspMediaSession *media);
/*
 * Reclaim a hidden retained decoder before a different page starts allocating.
 * A navigation to the same video keeps the pipeline for instant replay.
 */
bool psp_media_reclaim_hidden_pipeline_for_navigation(
    PspMediaSession *media, const char *target_url);
void psp_media_execute_intent(
    PspMediaSession *media, PspUiMediaIntent intent);
bool psp_media_advance(
    PspMediaSession *media, unsigned elapsed_ms,
    const TilefinchCancellation *cancellation);
/* Owner-thread receipt after a complete video picture is successfully latched.
   Ends startup preroll at that boundary, not one loop later. Never call for
   a loading surface, a refused publication, or a supervisor's old-frame copy. */
void psp_media_presented(PspMediaSession *media);
/* Retire a routine transport visit after visible video/input feedback. */
void psp_media_service_after_present(PspMediaSession *media);

/*
 * Feed the decoder while the caller is blocked on something that touches no
 * media memory -- the graphics engine finishing a frame, today.
 *
 * The presenter submits its draw, calls this, and only then waits. It changes
 * no clock, produces no frame and touches no UI: it is the ordinary bounded
 * pump, run in time that would otherwise be spent idling. Returns the units
 * it ran, which is zero whenever a job is in flight or nothing is playing.
 */
size_t psp_media_pump_while_drawing(PspMediaSession *media);

/*
 * The texture the graphics engine should sample for the current picture.
 *
 * Stages a staged copy when the plan admits one and the picture has changed
 * since the last, and otherwise answers the decoder's surface where it lies.
 * Never fails: an allocation that cannot be made simply leaves the linear
 * layout, which is slower and correct.
 *
 * The identity gate is what makes the copy affordable. It runs at the rate
 * pictures arrive -- thirty a second at most -- not at the rate the panel is
 * presented, and never for the second buffer of a double-buffered pair.
 */
void psp_media_present_texture_for(
    PspMediaSession *media, const PspMediaPresentPlan *plan,
    const MediaVideoFrame *frame, void *staging, size_t staging_bytes,
    PspMediaPresentTexture *texture);

/*
 * Collect the picture staged asynchronously by psp_media_present_texture_for.
 *
 * When that posted the copy to the DMA worker it left a join owed; this feeds
 * the decoder while the controller finishes and then joins, so the texture is
 * whole before the caller starts the list. It must be called after
 * texture_for and before the draw is submitted. A no-op when the stage was
 * synchronous or the picture was unchanged.
 */
void psp_media_present_texture_finish(PspMediaSession *media);

/*
 * Give the decoded surface back to the decoder.
 *
 * Only the unstaged present needs this: there the graphics engine samples the
 * surface itself, so the claim psp_media_present_texture_for took has to
 * outlive the draw. Call it once the engine has finished with the rows. The
 * staged present drops its claim with the join and this is then a no-op, as
 * it is for a present that never took one; the next frame's advance releases
 * anything a failed present left standing.
 */
void psp_media_present_texture_release(PspMediaSession *media);

/*
 * Hand the codec worker something to do while this thread is stopped.
 *
 * Call after drawing, before overlay composition, and immediately before the
 * frame's wait for vertical blank. An idle worker cannot use those windows
 * without a submitted unit. One bounded submission attempt, no codec wait,
 * and nothing unless an ordinary playing session owns the pipeline. Never
 * claims or releases a picture. Returns what it managed to submit.
 */
/* prepared_only is required while a queued scanout is waiting to latch:
   service already-staged bytes, without storage/network reads or growth. */
size_t psp_media_feed_before_blocking(PspMediaSession *media, bool prepared_only);
/* Recheck a prepared wide picture against the actual DAC clock. Zero means
   publication is permitted under the ordinary half-frame due rule. */
uint64_t psp_media_present_delay_us(const PspMediaSession *media);

/* Before the first hardware picture there is no presentation to pace.
   Yield briefly to the decoder, but don't poll a slow or stalled stream
   indefinitely. A seek clears the open timestamp. */
static inline bool psp_media_first_picture_poll(const PspMediaSession *m, uint64_t now)
{
    return m->first_frame_opened_us && !m->have_frame && m->ui.visible && !m->ui.failed
        && !m->audio_only && !m->use_swdec && !m->pause_boundary_pending && m->playback
        && m->job_phase == PSP_MEDIA_JOB_NONE && now - m->first_frame_opened_us < 250000u;
}

#endif

#ifndef TILEFINCH_YOUTUBE_RESOLVER_H
#define TILEFINCH_YOUTUBE_RESOLVER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "tilefinch/budget.h"
#include "tilefinch/session.h"

#define YOUTUBE_VIDEO_ID_CAPACITY 32
#define YOUTUBE_TITLE_CAPACITY 256
#define YOUTUBE_MEDIA_URL_CAPACITY 4096
#define YOUTUBE_MIME_CAPACITY 160
#define YOUTUBE_CLIENT_NAME_CAPACITY 32
#define YOUTUBE_TRACK_LIMIT 6u
#define YOUTUBE_TRACK_LANGUAGE_CAPACITY 16
#define YOUTUBE_TRACK_ID_CAPACITY 32
#define YOUTUBE_TRACK_LABEL_CAPACITY 64
#define YOUTUBE_CAPTION_URL_CAPACITY 1024

typedef struct {
    char language[YOUTUBE_TRACK_LANGUAGE_CAPACITY];
    char id[YOUTUBE_TRACK_ID_CAPACITY];
    char label[YOUTUBE_TRACK_LABEL_CAPACITY];
    bool authored_default;
    bool automatic;
} YoutubeTrack;

/* Only the six caption tracks retained for the native player receive URLs.
   This catalog is deliberately separate from YoutubeStream: ordinary stream
   copies, offline records, and parser stack frames must not each grow by six
   signed URLs. PSP media owns one Budget-charged instance while a route is
   open. */
typedef struct {
    char ids[YOUTUBE_TRACK_LIMIT][YOUTUBE_TRACK_ID_CAPACITY];
    char urls[YOUTUBE_TRACK_LIMIT][YOUTUBE_CAPTION_URL_CAPACITY];
    uint8_t count;
} YoutubeCaptionCatalog;

/* A per-open selection. Empty IDs mean language/default selection; an empty
   caption ID keeps subtitles off. Caption language affects catalog ranking
   only. `prefer_original_audio` ignores audio_language for track selection;
   caption_same_as_audio resolves against the audio track actually selected. */
typedef struct {
    char audio_language[YOUTUBE_TRACK_LANGUAGE_CAPACITY];
    char caption_language[YOUTUBE_TRACK_LANGUAGE_CAPACITY];
    char alternate_language[YOUTUBE_TRACK_LANGUAGE_CAPACITY];
    char audio_track_id[YOUTUBE_TRACK_ID_CAPACITY];
    char caption_track_id[YOUTUBE_TRACK_ID_CAPACITY];
    bool prefer_original_audio;
    bool caption_same_as_audio;
} YoutubeTrackPreferences;

typedef enum {
    YOUTUBE_PLAYABILITY_UNKNOWN = 0,
    YOUTUBE_PLAYABILITY_OK,
    YOUTUBE_PLAYABILITY_LOGIN_REQUIRED,
    YOUTUBE_PLAYABILITY_AGE_RESTRICTED,
    YOUTUBE_PLAYABILITY_REGION_BLOCKED,
    YOUTUBE_PLAYABILITY_LIVE_UNSUPPORTED,
    YOUTUBE_PLAYABILITY_UPCOMING_UNSUPPORTED,
    YOUTUBE_PLAYABILITY_UNAVAILABLE,
    YOUTUBE_PLAYABILITY_CLIENT_REJECTED,
    /* Playable only through Widevine or FairPlay (YouTube's movies and
       shows, free or paid): the response offers no format without DRM. */
    YOUTUBE_PLAYABILITY_DRM_PROTECTED,
    /* A rental, purchase or other paid title: YouTube refuses it with "This
       video requires payment to watch" and offers no formats at all. */
    YOUTUBE_PLAYABILITY_PAYMENT_REQUIRED
} YoutubePlayability;

typedef struct {
    char video_id[YOUTUBE_VIDEO_ID_CAPACITY];
    char title[YOUTUBE_TITLE_CAPACITY];
    char media_url[YOUTUBE_MEDIA_URL_CAPACITY];
    char audio_url[YOUTUBE_MEDIA_URL_CAPACITY];
    char mime_type[YOUTUBE_MIME_CAPACITY];
    char audio_mime_type[YOUTUBE_MIME_CAPACITY];
    int itag;
    int audio_itag;
    int width;
    int height;
    uint64_t duration_ms;
    uint64_t content_length;
    uint64_t audio_content_length;
    uint64_t bitrate;
    uint64_t audio_bitrate;
    bool split_streams;
    long watch_status;
    long player_status;
    size_t watch_bytes;
    size_t player_bytes;
    /* When the media URLs stop serving, in monotonic seconds
       (tilefinch_platform_monotonic_time_ns() / 1e9); 0 when unknown and
       UINT64_MAX when they do not expire. Taken from the response's own
       lifetime (streamingData.expiresInSeconds) counted from when it was
       resolved, so a device clock set wrong does not reject a fresh URL. */
    uint64_t expires_monotonic_s;
    /* streamingData.expiresInSeconds of the response; 0 when absent. */
    uint64_t lifetime_seconds;
    unsigned client_attempts;
    bool live_hls;
    char client_name[YOUTUBE_CLIENT_NAME_CAPACITY];
    YoutubeTrack audio_tracks[YOUTUBE_TRACK_LIMIT];
    YoutubeTrack caption_tracks[YOUTUBE_TRACK_LIMIT];
    uint8_t audio_track_count;
    uint8_t caption_track_count;
    int8_t selected_audio_track;
    int8_t selected_caption_track;
    char caption_url[YOUTUBE_CAPTION_URL_CAPACITY];
} YoutubeStream;

const char *youtube_playability_name(YoutubePlayability playability);
/*
 * A profile can report ordinary UNAVAILABLE for a client-specific reason
 * (embedding disabled, made-for-kids policy, or retired identity). Only
 * restrictions whose meaning is independent of the selected client stop the
 * bounded fallback ladder immediately. Age responses may also be
 * client-specific, so the resolver retains their actionable message while
 * trying the remaining bounded profiles.
 */
bool youtube_playability_is_globally_terminal(
    YoutubePlayability playability);

/*
 * Some unattested mobile identities can expose direct URLs whose first
 * bounded prefix is readable while later ranges are refused. This policy is
 * kept beside the client table so a resolver never hands a known-incomplete
 * source to the MP4 demuxer. Profiles known to impose a per-URL serving cap
 * are excluded from the table entirely.
 */
bool youtube_direct_delivery_admitted(
    const char *client_name, const YoutubeStream *stream);

/* True only for a bounded video-id route this resolver can consume. */
bool youtube_watch_url_supported(const char *url);
bool youtube_watch_url_video_id(
    const char *url, char output[YOUTUBE_VIDEO_ID_CAPACITY]);
/* Explicit, bounded t/start time from a supported video URL: bare seconds or
   the share-link h/m/s form (90s, 1m30s, 1h2m3s), from the query or else a
   #t= fragment, at most one week. Never reads a saved local position or
   estimates a position from a progress percentage. */
uint64_t youtube_watch_url_start_time_us(const char *url);
/* Revalidate both the resolver result and FFmpeg's effective redirect URL.
   Only HTTPS/443 googlevideo.com hosts (or their subdomains) are admitted. */
bool youtube_media_url_supported(const char *url);
bool youtube_caption_url_supported(const char *url);

/*
 * Resolves an ordinary YouTube watch URL through the same bounded fetch and
 * cookie policy used by the browser. A complete AVC/AAC MP4 remains a
 * fallback; an equal-or-higher-resolution AVC video plus AAC audio pair is
 * selected when both bounded adaptive sources are available, identified by
 * split_streams. The demuxer consumes indexed fragments with a fixed window.
 *
 * This never invokes an external downloader, evaluates a player decipher
 * program, or fabricates challenge state. Ciphered formats fail explicitly.
 */
bool youtube_resolve_progressive_mp4(
    Budget *budget, BrowserSession *session, const char *watch_url,
    int maximum_height, long timeout_ms, YoutubeStream *stream,
    char *error, size_t error_size);

typedef bool (*YoutubeResolverCancelCallback)(void *opaque);

typedef struct YoutubeResolveJob YoutubeResolveJob;

typedef enum {
    YOUTUBE_RESOLVE_JOB_PENDING = 0,
    YOUTUBE_RESOLVE_JOB_COMPLETE,
    YOUTUBE_RESOLVE_JOB_FAILED
} YoutubeResolveJobStatus;

typedef struct {
    const char *phase;
    size_t client_index;
    unsigned attempts;
    size_t request_pumps;
    size_t request_chunks;
    size_t admission_deferrals;
    int last_admission_status;
    size_t response_bytes;
    long response_status;
    bool request_active;
    bool cached_identity;
    /* Work counters: player requests built (a start deferred by transport
       admission reuses its request), and watch-page bytes searched, summed
       over the configuration keys searched for. */
    size_t request_builds;
    size_t watch_scanned_bytes;
} YoutubeResolveJobMetrics;

typedef struct {
    size_t watch_response_bytes;
    size_t player_response_bytes;
} YoutubeResolveJobLimits;

/*
 * PSP-native pumpable resolver. Network production occurs on the bounded
 * transport worker; each regular pump consumes at most one response chunk or
 * one parser transition on the browser thread. Host/replay callers retain the
 * synchronous deterministic API below.
 */
YoutubeResolveJob *youtube_resolve_job_begin(
    Budget *budget, BrowserSession *session, const char *watch_url,
    int maximum_height, long timeout_ms,
    YoutubeResolverCancelCallback cancel, void *cancel_opaque);
/* Lower response ceilings for optional/speculative work. Exceeding either
 * ceiling fails this job softly; an explicit caller may retry through the
 * ordinary begin function with the normal limits. */
YoutubeResolveJob *youtube_resolve_job_begin_bounded(
    Budget *budget, BrowserSession *session, const char *watch_url,
    int maximum_height, long timeout_ms,
    const YoutubeResolveJobLimits *limits,
    YoutubeResolverCancelCallback cancel, void *cancel_opaque);
/* Must be called before the first pump. The job copies the bounded values. */
bool youtube_resolve_job_set_track_preferences(
    YoutubeResolveJob *job, const YoutubeTrackPreferences *preferences);
YoutubeResolveJobStatus youtube_resolve_job_pump(YoutubeResolveJob *job);
/* Only for an explicit Play. Consume finished player metadata and parse it
   in one turn; replies of at most 4 KiB may also copy their last chunk.
   Large replies and watch pages always yield after a chunk, and no pump
   starts a second request. */
YoutubeResolveJobStatus youtube_resolve_job_pump_playback(YoutubeResolveJob *job);
bool youtube_resolve_job_take(
    YoutubeResolveJob *job, YoutubeStream *stream);
bool youtube_resolve_job_copy_caption_catalog(
    const YoutubeResolveJob *job, YoutubeCaptionCatalog *catalog);
const char *youtube_caption_catalog_url(
    const YoutubeCaptionCatalog *catalog, const char *track_id);
/* Copies only the bounded caption catalog and selected caption URL. This is
   used by the native player to change captions without replacing its live
   A/V stream or allocating another YoutubeStream on the PSP stack. */
bool youtube_resolve_job_take_captions(
    YoutubeResolveJob *job, YoutubeStream *stream);
const char *youtube_resolve_job_error(const YoutubeResolveJob *job);
bool youtube_resolve_job_metrics(
    const YoutubeResolveJob *job, YoutubeResolveJobMetrics *metrics);
/* Ownership-transfer guard for speculative resolvers. A media session must
 * not trust a caller to attach a job prepared for another video or quality. */
bool youtube_resolve_job_matches(
    const YoutubeResolveJob *job, const char *watch_url,
    int maximum_height);
/* Compare initialized preferences; job matching normalizes defaults first. */
bool youtube_track_preferences_equal(const YoutubeTrackPreferences *left,
                                     const YoutubeTrackPreferences *right);
bool youtube_resolve_job_matches_track_preferences(
    const YoutubeResolveJob *job,
    const YoutubeTrackPreferences *preferences);
void youtube_resolve_job_cancel(YoutubeResolveJob *job, const char *reason);
void youtube_resolve_job_destroy(YoutubeResolveJob *job);

/*
 * Cancellation-aware form used by interactive frontends. The callback is
 * polled by each transport and between bounded resolver attempts. Returning
 * true requests cancellation; partially built results remain caller-owned
 * only inside the resolver and are released before this function returns.
 */
bool youtube_resolve_progressive_mp4_cancelable(
    Budget *budget, BrowserSession *session, const char *watch_url,
    int maximum_height, long timeout_ms,
    YoutubeResolverCancelCallback cancel, void *cancel_opaque,
    YoutubeStream *stream, char *error, size_t error_size);
bool youtube_resolve_progressive_mp4_cancelable_with_preferences(
    Budget *budget, BrowserSession *session, const char *watch_url,
    int maximum_height, long timeout_ms,
    const YoutubeTrackPreferences *preferences,
    YoutubeResolverCancelCallback cancel, void *cancel_opaque,
    YoutubeStream *stream, char *error, size_t error_size);

/* Parser seam used by bounded adapter regressions. Production pumpable
   resolution returns the same catalog through
   youtube_resolve_job_copy_caption_catalog(). */
bool youtube_parse_player_response_with_preferences_and_caption_catalog(
    const char *json, size_t length, const char *video_id,
    int maximum_height, const YoutubeTrackPreferences *preferences,
    YoutubeStream *stream, YoutubeCaptionCatalog *catalog,
    char *error, size_t error_size);

/*
 * Bounded pure parser used by deterministic tests and retained captures.
 * The JSON must be a player API response, not a watch-page document.
 */
bool youtube_parse_player_response(
    const char *json, size_t length, const char *video_id,
    int maximum_height, YoutubeStream *stream,
    char *error, size_t error_size);

/*
 * Parser form used by the resolver and diagnostics. A syntactically valid
 * non-playable response returns false while still classifying the reason.
 */
bool youtube_parse_player_response_diagnostic(
    const char *json, size_t length, const char *video_id,
    int maximum_height, YoutubePlayability *playability,
    YoutubeStream *stream, char *error, size_t error_size);
bool youtube_parse_player_response_with_preferences(
    const char *json, size_t length, const char *video_id,
    int maximum_height, const YoutubeTrackPreferences *preferences,
    YoutubeStream *stream, char *error, size_t error_size);

/* Host-only test entry points into the shipping resolver checks. The first
   reads an unsigned watch-page value (STS) from a received prefix; the
   second admits one direct player response for a named client profile. */
bool youtube_resolver_test_watch_unsigned(const char *html, size_t length,
                                          const char *key, uint64_t *output);
bool youtube_resolver_test_accept_direct_stream(
    const char *client_name, const YoutubeStream *resolved,
    YoutubeStream *stream, char *error, size_t error_size);

#endif

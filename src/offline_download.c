#include "tilefinch/offline_download.h"
#include "tilefinch/file_download.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#include "tilefinch/media_http.h"
#include "tilefinch/platform.h"
#include "tilefinch/sha256.h"
#include "tilefinch/url.h"

#ifdef TILEFINCH_LIBRARY
#define OFFLINE_DL_STORAGE_NAME "Storage"
#define OFFLINE_DL_STORAGE_LOWER "storage"
#else
#define OFFLINE_DL_STORAGE_NAME "Memory Stick"
#define OFFLINE_DL_STORAGE_LOWER "Memory Stick"
#endif

#include "tilefinch/user_agent.h"
#define OFFLINE_DOWNLOAD_USER_AGENT TILEFINCH_BROWSER_USER_AGENT

#ifdef TILEFINCH_APP_PROVIDER
/* An absent stream has no bytes; an unreadable one is not evidence that
   its bytes can be discarded or that a new stream can be opened there. */
static bool offline_file_size(const char *path, uint64_t *size)
{
    struct stat status;
    *size = 0;
    if (stat(path, &status) != 0) return errno == ENOENT;
    if (!S_ISREG(status.st_mode) || status.st_size < 0) return false;
    *size = (uint64_t) status.st_size;
    return true;
}

static size_t download_query_field(const TilefinchUrl *url, const char *name,
                                   const char **value)
{
    size_t key = strlen(name);
    const char *at = url->value + url->query_offset;
    const char *end = at + url->query_length;
    while (at < end) {
        const char *stop = memchr(at, '&', (size_t) (end - at));
        if (stop == NULL) stop = end;
        if ((size_t) (stop - at) > key + 1u && at[key] == '='
            && !memcmp(at, name, key)) {
            *value = at + key + 1u;
            return (size_t) (stop - *value);
        }
        at = stop == end ? end : stop + 1;
    }
    return 0;
}

/* Bind bytes to immutable media identity, not an expiring delivery token.
   The provider's object ID and last-modified revision identify the encoded
   asset; xtags also distinguishes tracks. If absent, require the exact URL. */
static void download_hash_representation(TilefinchSha256 *hash, const char *url)
{
    TilefinchUrl parsed;
    const char *id = "", *revision = "", *tags = "";
    if (tilefinch_url_parse_long(url, &parsed) && parsed.has_query) {
        size_t id_len = download_query_field(&parsed, "id", &id);
        size_t rev_len = download_query_field(&parsed, "lmt", &revision);
        if (id_len && rev_len) {
            size_t tags_len = download_query_field(&parsed, "xtags", &tags);
            (void) tilefinch_sha256_update(hash, (const uint8_t *) "I", 2);
            (void) tilefinch_sha256_update(hash, (const uint8_t *) id, id_len);
            (void) tilefinch_sha256_update(hash, (const uint8_t *) "", 1);
            (void) tilefinch_sha256_update(hash, (const uint8_t *) revision, rev_len);
            (void) tilefinch_sha256_update(hash, (const uint8_t *) "", 1);
            (void) tilefinch_sha256_update(hash, (const uint8_t *) tags, tags_len);
            (void) tilefinch_sha256_update(hash, (const uint8_t *) "", 1);
            return;
        }
    }
    (void) tilefinch_sha256_update(hash, (const uint8_t *) "U", 2);
    (void) tilefinch_sha256_update(hash, (const uint8_t *) url, strlen(url) + 1u);
}

static bool download_identity_write(const char *path,
                                    const uint8_t identity[32])
{
    FILE *file = fopen(path, "wb");
    if (file == NULL) return false;
    bool ok = fwrite(identity, 1, TILEFINCH_SHA256_DIGEST_BYTES, file)
        == TILEFINCH_SHA256_DIGEST_BYTES;
    return fclose(file) == 0 && ok;
}

typedef enum {
    DOWNLOAD_RECEIPT_MATCH,
    DOWNLOAD_RECEIPT_ABSENT,
    DOWNLOAD_RECEIPT_OTHER, /* another identity or damaged */
    DOWNLOAD_RECEIPT_UNAVAILABLE
} DownloadReceipt;

static DownloadReceipt download_identity_read(const char *path,
                                              const uint8_t identity[32])
{
    FILE *file = fopen(path, "rb");
    if (file == NULL)
        return errno == ENOENT ? DOWNLOAD_RECEIPT_ABSENT
                               : DOWNLOAD_RECEIPT_UNAVAILABLE;
    uint8_t recorded[TILEFINCH_SHA256_DIGEST_BYTES];
    bool ok = fread(recorded, 1, sizeof(recorded), file) == sizeof(recorded)
        && fgetc(file) == EOF
        && !memcmp(recorded, identity, sizeof(recorded));
    bool read_error = ferror(file) != 0;
    if (fclose(file) != 0 || read_error) return DOWNLOAD_RECEIPT_UNAVAILABLE;
    return ok ? DOWNLOAD_RECEIPT_MATCH : DOWNLOAD_RECEIPT_OTHER;
}

static bool download_remove_stale(const char *path)
{
    return path[0] != '\0' && (remove(path) == 0 || errno == ENOENT);
}

#endif

bool offline_download_parse_decimal(const char *text, uint64_t *value)
{
    if (text == NULL || text[0] == '\0' || value == NULL) return false;
    uint64_t parsed = 0;
    for (const unsigned char *at = (const unsigned char *) text;
         *at != 0; at++) {
        if (!isdigit(*at)) return false;
        unsigned digit = *at - '0';
        if (parsed > (UINT64_MAX - digit) / 10u) return false;
        parsed = parsed * 10u + digit;
    }
    *value = parsed;
    return true;
}

bool offline_download_parse_content_range(
    const char *text, uint64_t *first, uint64_t *last, uint64_t *complete)
{
    unsigned long long parsed_first = 0, parsed_last = 0, parsed_total = 0;
    char tail = '\0';
    if (text == NULL || sscanf(
            text, "bytes %llu-%llu/%llu%c",
            &parsed_first, &parsed_last, &parsed_total, &tail) != 3)
        return false;
    *first = parsed_first;
    *last = parsed_last;
    *complete = parsed_total;
    return true;
}

bool offline_download_space_admits(uint64_t available, uint64_t bytes)
{
    return available >= OFFLINE_DOWNLOAD_FREE_SPACE_RESERVE
        && bytes <= available - OFFLINE_DOWNLOAD_FREE_SPACE_RESERVE;
}

void offline_download_speed_reset(OfflineDownloadSpeed *speed, uint64_t bytes)
{
    speed->time_us = tilefinch_platform_monotonic_time_us();
    speed->bytes = bytes;
    speed->bytes_per_second = 0;
}

void offline_download_speed_sample(OfflineDownloadSpeed *speed, uint64_t bytes)
{
    uint64_t now = tilefinch_platform_monotonic_time_us();
    if (bytes < speed->bytes) {
        speed->time_us = now;
        speed->bytes = bytes;
        return;
    }
    uint64_t elapsed = now >= speed->time_us ? now - speed->time_us : 0;
    if (elapsed < OFFLINE_DOWNLOAD_SPEED_SAMPLE_US) return;
    uint64_t rate = (bytes - speed->bytes) * UINT64_C(1000000) / elapsed;
    speed->bytes_per_second = rate > UINT32_MAX ? UINT32_MAX : (uint32_t) rate;
    speed->time_us = now;
    speed->bytes = bytes;
}

void offline_download_pump_transfer(FetchScheduler *scheduler)
{
    FetchPumpQuota quota = {
        .maximum_body_callbacks = 2,
        .maximum_body_bytes = 32u * 1024u,
        .maximum_time_us = 2000
    };
    (void) fetch_scheduler_pump_bounded(scheduler, 1, 0, &quota, NULL);
}

#ifdef TILEFINCH_APP_PROVIDER
static bool download_headers(void *opaque, const FetchResult *metadata)
{
    OfflineDownloadManager *manager = opaque;
    if (manager == NULL || metadata == NULL) return false;
    char content_length[64] = {0};
    uint64_t declared = 0;
    bool exact_length = fetch_response_header_value(
            metadata, "content-length", content_length,
            sizeof(content_length))
        && offline_download_parse_decimal(content_length, &declared)
        && declared == manager->request_length;
    bool valid = false;
    if (metadata->status_code == 206) {
        char content_range[128] = {0};
        uint64_t first = 0, last = 0, complete = 0;
        valid = exact_length && fetch_response_header_value(
                metadata, "content-range", content_range,
                sizeof(content_range))
            && offline_download_parse_content_range(
                content_range, &first, &last, &complete)
            && first == manager->request_first
            && last == manager->request_first + manager->request_length - 1u
            && complete == manager->part_total;
    } else if (metadata->status_code == 200) {
        /* The provider's range= query convention returns the exact requested
           slice with 200. Requiring its Content-Length before exposing a
           body prevents an ignored query from corrupting a resumed file. */
        valid = exact_length;
    }
    manager->headers_valid = valid;
    if (!valid)
        snprintf(manager->error, sizeof(manager->error),
                 "download range response was not exact (HTTP %ld)",
                 metadata->status_code);
    return valid;
}

static bool download_body(
    void *opaque, const unsigned char *data, size_t length)
{
    OfflineDownloadManager *manager = opaque;
    if (manager == NULL || !manager->headers_valid
        || manager->output == NULL || data == NULL
        || manager->request_written > manager->request_length
        || length > manager->request_length - manager->request_written
        || fwrite(data, 1, length, manager->output) != length) {
        if (manager != NULL)
            snprintf(manager->error, sizeof(manager->error),
                     OFFLINE_DL_STORAGE_NAME " write failed");
        return false;
    }
    manager->request_written += length;
    return true;
}

void offline_download_manager_init(
    OfflineDownloadManager *manager, Budget *budget,
    BrowserSession *session, OfflineLibrary *library)
{
    if (manager == NULL) return;
    memset(manager, 0, sizeof(*manager));
    manager->budget = budget;
    manager->session = session;
    manager->library = library;
    manager->maximum_height = 360;
}

void offline_download_manager_set_maximum_height(
    OfflineDownloadManager *manager, int maximum_height)
{
    if (manager == NULL) return;
    manager->maximum_height = maximum_height <= 240 ? 240 : 360;
}

void offline_download_manager_set_cancel(
    OfflineDownloadManager *manager, YoutubeResolverCancelCallback cancel,
    void *opaque)
{
    if (manager == NULL) return;
    manager->cancel = cancel;
    manager->cancel_opaque = opaque;
}

static const char download_finalize_error[] =
    "download file could not be finalized";

static void download_invalidate_output(OfflineDownloadManager *manager)
{
    const bool audio = manager->phase == OFFLINE_DOWNLOAD_AUDIO;
    char path[OFFLINE_LIBRARY_DIRECTORY_LIMIT + 40u];
    OfflineLibraryItem *item =
        offline_library_find_mutable(manager->library, manager->active_id);
    if (offline_library_item_path(manager->library, manager->active_id,
                audio ? ".audio.part" : ".video.part", path, sizeof(path))
        && download_remove_stale(path)) {
        if (item != NULL)
            item->downloaded_bytes = audio ? item->content_bytes : 0;
    } else if (item != NULL) {
        /* Do not trust a full-sized part on resume after a write failure,
           even if the filesystem refused to remove it. */
        item->content_bytes = 0;
        item->downloaded_bytes = 0;
    }
}

static bool download_close_output(OfflineDownloadManager *manager)
{
    if (manager->output == NULL) return true;
    bool flushed = fflush(manager->output) == 0
        && !ferror(manager->output);
    bool closed = fclose(manager->output) == 0;
    manager->output = NULL;
    if (flushed && closed) return true;
    download_invalidate_output(manager);
    return false;
}

static void download_cancel_request(OfflineDownloadManager *manager)
{
    if (manager == NULL || manager->scheduler == NULL
        || manager->request_id == 0) return;
    (void) fetch_scheduler_cancel(
        manager->scheduler, manager->request_id, "offline download paused");
    (void) fetch_scheduler_discard(manager->scheduler, manager->request_id);
    manager->request_id = 0;
}

static void download_set_state(
    OfflineDownloadManager *manager, OfflineItemState state,
    const char *error)
{
    OfflineLibraryItem *item = manager == NULL ? NULL
        : offline_library_find_mutable(manager->library, manager->active_id);
    if (item != NULL) {
        item->state = state;
        snprintf(item->failure_reason, sizeof(item->failure_reason), "%s",
                 error == NULL ? "" : error);
        (void) offline_library_save(manager->library);
    }
    if (manager != NULL && error != NULL && error != manager->error)
        snprintf(manager->error, sizeof(manager->error), "%s", error);
}

static void download_release_resolve(OfflineDownloadManager *manager)
{
    if (manager == NULL || manager->resolve_job == NULL) return;
    youtube_resolve_job_destroy(manager->resolve_job);
    manager->resolve_job = NULL;
}

static void download_reset_active(OfflineDownloadManager *manager)
{
    if (manager == NULL) return;
    download_release_resolve(manager);
    download_cancel_request(manager);
    if (!download_close_output(manager))
        download_set_state(manager, OFFLINE_ITEM_PAUSED,
                           download_finalize_error);
    if (manager->completion != NULL) {
        fetch_result_destroy(manager->completion);
        budget_free(manager->budget, manager->completion);
        manager->completion = NULL;
    }
    manager->phase = OFFLINE_DOWNLOAD_IDLE;
    manager->active_id = 0;
    manager->part_offset = 0;
    manager->part_total = 0;
    manager->request_first = 0;
    manager->request_length = 0;
    manager->request_written = 0;
    manager->headers_valid = false;
    manager->available_bytes = 0;
    memset(&manager->speed, 0, sizeof(manager->speed));
    memset(&manager->stream, 0, sizeof(manager->stream));
}

bool offline_download_manager_start(
    OfflineDownloadManager *manager, uint32_t id)
{
    if (manager == NULL || manager->budget == NULL
        || manager->session == NULL || manager->library == NULL
        || !offline_library_load(manager->library)) return false;
    /* Repeated Save resolves to the same library id. It acknowledges the
       incumbent transfer, never resets its phase beneath an active request. */
    if (manager->active_id != 0)
        return id != 0 && manager->active_id == id;
    OfflineLibraryItem *item = offline_library_find_mutable(
        manager->library, id);
    if (item != NULL && item->type == OFFLINE_ITEM_FILE) {
        if (item->state == OFFLINE_ITEM_READY) return false;
        /* The two formats share one transfer lane, not two retained network
           schedulers. Give an idle video lane back before admitting a file. */
        if (manager->scheduler != NULL) {
            fetch_scheduler_destroy(manager->scheduler);
            manager->scheduler = NULL;
        }
        if (manager->completion != NULL) {
            fetch_result_destroy(manager->completion);
            budget_free(manager->budget, manager->completion);
            manager->completion = NULL;
        }
        if (manager->file == NULL)
            manager->file = file_download_create(manager->budget, manager->session, manager->library);
        if (manager->file == NULL || !file_download_start(manager->file, id)) {
            file_download_destroy(manager->file);
            manager->file = NULL;
            return false;
        }
        manager->active_id = id;
        manager->phase = OFFLINE_DOWNLOAD_FILE;
        manager->error[0] = '\0';
        return true;
    }
    if (item == NULL || item->type != OFFLINE_ITEM_YOUTUBE
        || item->state == OFFLINE_ITEM_READY) return false;
    if (manager->scheduler == NULL) {
        manager->scheduler = fetch_scheduler_create(
            manager->budget, 1, OFFLINE_DOWNLOAD_CHUNK_BYTES);
        if (manager->scheduler == NULL) return false;
        /* Network production may block in PSP DNS/TLS even though the
           download state machine is cooperative. Keep validation, progress,
           cancellation, free-space policy and all file/index writes on this
           browser-thread pump; move only the authorized HTTP hop. */
        (void) fetch_scheduler_enable_background_transport(
            manager->scheduler, true);
    }
    if (manager->completion == NULL) {
        manager->completion = budget_calloc_category(
            manager->budget, BUDGET_CATEGORY_RESOURCE,
            1, sizeof(*manager->completion));
        if (manager->completion == NULL) return false;
        manager->completion->budget = manager->budget;
    }
    manager->active_id = id;
    manager->phase = OFFLINE_DOWNLOAD_RESOLVE;
    manager->error[0] = '\0';
    OfflineItemState previous_state = item->state;
    item->state = OFFLINE_ITEM_DOWNLOADING;
    item->failure_reason[0] = '\0';
    if (offline_library_save(manager->library)) return true;
    item->state = previous_state;
    download_reset_active(manager);
    return false;
}

bool offline_download_manager_start_next_queued(
    OfflineDownloadManager *manager, uint32_t *started_id)
{
    if (started_id != NULL) *started_id = 0;
    if (manager == NULL || manager->active_id != 0
        || manager->library == NULL
        || !offline_library_load(manager->library)) return false;
    for (size_t index = 0; index < manager->library->count; index++) {
        OfflineLibraryItem *item = &manager->library->items[index];
        if ((item->type != OFFLINE_ITEM_YOUTUBE && item->type != OFFLINE_ITEM_FILE)
            || item->state != OFFLINE_ITEM_QUEUED) continue;
        if (!offline_download_manager_start(manager, item->id)) return false;
        if (started_id != NULL) *started_id = item->id;
        return true;
    }
    return false;
}

static bool download_begin_part(
    OfflineDownloadManager *manager, const char *remote_url,
    uint64_t total, const char *part_suffix)
{
    if (manager == NULL || remote_url == NULL || total == 0
        || total > OFFLINE_DOWNLOAD_STREAM_LIMIT) return false;
    char path[OFFLINE_LIBRARY_DIRECTORY_LIMIT + 40u];
    if (!offline_library_item_path(
            manager->library, manager->active_id, part_suffix,
            path, sizeof(path))) return false;
    uint64_t offset;
    if (!offline_file_size(path, &offset)) return false;
    /* A confirmed oversized file cannot be a prefix of this stream. */
    if (offset > total) {
        if (!download_remove_stale(path)) return false;
        offset = 0;
    }
    manager->output = fopen(path, "ab");
    if (manager->output == NULL) return false;
    manager->part_offset = offset;
    manager->part_total = total;
    snprintf(manager->request_url, sizeof(manager->request_url), "%s",
             remote_url);
    return true;
}

/* Applies a finished resolution in manager->stream; ERROR explains a
   failed one. */
static bool download_finish_resolve(
    OfflineDownloadManager *manager, bool resolved, const char *error)
{
    if (!resolved || manager->stream.content_length == 0
        || manager->stream.content_length > OFFLINE_DOWNLOAD_STREAM_LIMIT
        || (manager->stream.split_streams
            && (manager->stream.audio_content_length == 0
                || manager->stream.audio_content_length
                       > OFFLINE_DOWNLOAD_STREAM_LIMIT))) {
        /* Resolver diagnostics may embed a credential-bearing request URL.
           Only fixed messages may reach the library and its UI. */
        bool cancelled = error != NULL
            && (strcmp(error, "YouTube resolution cancelled") == 0
                || strcmp(error, "player: resolution cancelled") == 0
                || strcmp(error, "watch: resolution cancelled") == 0);
        download_set_state(manager, OFFLINE_ITEM_FAILED,
            cancelled ? "YouTube resolution cancelled"
                : !resolved ? "YouTube video could not be resolved"
                            : "video exceeds the offline size bound");
        download_reset_active(manager);
        return false;
    }
    if (offline_download_manager_adopt_resolved(
            manager, &manager->stream))
        return true;
    if (manager->active_id != 0) {
        download_set_state(manager, OFFLINE_ITEM_FAILED,
                           "resolved video failed download policy");
        download_reset_active(manager);
    }
    return false;
}

/* The resolve runs as the resolver job playback uses: its requests go to
   the worker transport and each call advances it one bounded step, so a
   resolve of up to 30 s (three clients and a watch page of up to 6 MiB)
   never waits on the network on the browser thread while the user reads
   a page; a pump takes one response chunk or makes one parse. False while
   it is pending. The synchronous resolver remains only for builds and
   sessions without that transport (an HTTP trace capture, a host lab);
   a shipping PSP build always has it. */
static bool download_resolve(OfflineDownloadManager *manager)
{
    OfflineLibraryItem *item = offline_library_find_mutable(
        manager->library, manager->active_id);
    if (item == NULL) return false;
    if (manager->resolve_job == NULL
        && !fetch_background_transport_available()) {
        char error[256] = {0};
        memset(&manager->stream, 0, sizeof(manager->stream));
        bool resolved = youtube_resolve_progressive_mp4_cancelable(
            manager->budget, manager->session, item->source_url,
            manager->maximum_height, 30000,
            manager->cancel, manager->cancel_opaque,
            &manager->stream, error, sizeof(error));
        return download_finish_resolve(manager, resolved, error);
    }
    if (manager->resolve_job == NULL) {
        manager->resolve_job = youtube_resolve_job_begin(
            manager->budget, manager->session, item->source_url,
            manager->maximum_height, 30000,
            manager->cancel, manager->cancel_opaque);
        if (manager->resolve_job == NULL)
            return download_finish_resolve(
                manager, false, "player: resolver worker was unavailable");
    }
    YoutubeResolveJobStatus status =
        youtube_resolve_job_pump(manager->resolve_job);
    if (status == YOUTUBE_RESOLVE_JOB_PENDING) return false;
    memset(&manager->stream, 0, sizeof(manager->stream));
    bool resolved = status == YOUTUBE_RESOLVE_JOB_COMPLETE
        && youtube_resolve_job_take(manager->resolve_job, &manager->stream);
    char error[256] = {0};
    if (!resolved)
        snprintf(error, sizeof(error), "%s",
                 youtube_resolve_job_error(manager->resolve_job));
    /* Its response buffers go back before the transfer opens a file. */
    download_release_resolve(manager);
    return download_finish_resolve(manager, resolved, error);
}

static void download_mark_ready(OfflineDownloadManager *manager,
                                OfflineLibraryItem *item)
{
    if (item == NULL) return;
    item->downloaded_bytes = item->content_bytes + item->audio_bytes;
    item->state = OFFLINE_ITEM_READY;
    item->failure_reason[0] = '\0';
    if (!offline_library_save(manager->library)) {
        item->state = OFFLINE_ITEM_PAUSED;
        snprintf(manager->error, sizeof(manager->error),
                 "completed download metadata could not be saved");
        return;
    }
    /* No further append can occur after READY. Keep the receipt until
       both files and the index are committed, not for each saved video. */
    char path[OFFLINE_LIBRARY_DIRECTORY_LIMIT + 40u];
    if (offline_library_item_path(manager->library, manager->active_id,
                                  ".video.identity", path, sizeof(path)))
        (void) remove(path);
}

bool offline_download_manager_adopt_resolved(
    OfflineDownloadManager *manager, const YoutubeStream *resolved)
{
    OfflineLibraryItem *item = manager == NULL ? NULL
        : offline_library_find_mutable(
              manager->library, manager->active_id);
    if (item == NULL || resolved == NULL
        || manager->phase != OFFLINE_DOWNLOAD_RESOLVE
        || !youtube_media_url_supported(resolved->media_url)
        || (resolved->split_streams
            && !youtube_media_url_supported(resolved->audio_url))
        || resolved->content_length == 0
        || resolved->content_length > OFFLINE_DOWNLOAD_STREAM_LIMIT
        || (resolved->split_streams
            && (resolved->audio_content_length == 0
                || resolved->audio_content_length
                       > OFFLINE_DOWNLOAD_STREAM_LIMIT))) {
        return false;
    }
    manager->stream = *resolved;
    const YoutubeStream *stream = &manager->stream;
    uint64_t required = stream->content_length;
    if (stream->split_streams) {
        if (required > UINT64_MAX - stream->audio_content_length) {
            download_set_state(manager, OFFLINE_ITEM_FAILED,
                               "video size is invalid");
            download_reset_active(manager);
            return false;
        }
        required += stream->audio_content_length;
    }
    char video_part[OFFLINE_LIBRARY_DIRECTORY_LIMIT + 40u];
    char audio_part[OFFLINE_LIBRARY_DIRECTORY_LIMIT + 40u];
    char video_final[OFFLINE_LIBRARY_DIRECTORY_LIMIT + 40u];
    char audio_final[OFFLINE_LIBRARY_DIRECTORY_LIMIT + 40u];
    uint64_t existing_video, existing_audio, final_video, final_audio;
    if (!offline_library_item_path(
            manager->library, manager->active_id, ".video.part",
            video_part, sizeof(video_part))
        || !offline_file_size(video_part, &existing_video)
        || !offline_library_item_path(
            manager->library, manager->active_id, ".audio.part",
            audio_part, sizeof(audio_part))
        || !offline_file_size(audio_part, &existing_audio)
        || !offline_library_item_path(
            manager->library, manager->active_id, ".video.mp4",
            video_final, sizeof(video_final))
        || !offline_file_size(video_final, &final_video)
        || !offline_library_item_path(
            manager->library, manager->active_id, ".audio.mp4",
            audio_final, sizeof(audio_final))
        || !offline_file_size(audio_final, &final_audio)) {
        download_set_state(manager, OFFLINE_ITEM_PAUSED,
                           "download files could not be checked");
        download_reset_active(manager);
        return false;
    }
    char identity_path[OFFLINE_LIBRARY_DIRECTORY_LIMIT + 40u];
    TilefinchSha256 hash;
    uint8_t identity[TILEFINCH_SHA256_DIGEST_BYTES];
    tilefinch_sha256_init(&hash);
    download_hash_representation(&hash, stream->media_url);
    if (stream->split_streams) download_hash_representation(&hash, stream->audio_url);
    bool identity_path_ok = tilefinch_sha256_final(&hash, identity)
        && offline_library_item_path(manager->library, manager->active_id,
                                     ".video.identity", identity_path, sizeof(identity_path));
    DownloadReceipt receipt = identity_path_ok
        ? download_identity_read(identity_path, identity)
        : DOWNLOAD_RECEIPT_UNAVAILABLE;
    if (receipt == DOWNLOAD_RECEIPT_UNAVAILABLE) {
        download_set_state(manager, OFFLINE_ITEM_PAUSED,
                           "download metadata could not be read");
        download_reset_active(manager);
        return false;
    }
    bool index_matches = item->content_bytes == stream->content_length
        && item->audio_bytes == stream->audio_content_length
        && item->itag == stream->itag && item->audio_itag == stream->audio_itag
        && item->split_streams == stream->split_streams;
    /* 0.1.52 wrote no receipt: it resumed when the index's lengths and
       itags matched the resolved stream. Accept that same evidence once
       for bytes without a receipt, then bind them with one below. A
       receipt naming another representation still resets. */
    bool unreceipted = receipt == DOWNLOAD_RECEIPT_ABSENT && index_matches;
    if (!index_matches
        || (receipt != DOWNLOAD_RECEIPT_MATCH && !unreceipted)
        || existing_video > stream->content_length
        || existing_audio > stream->audio_content_length
        || (final_video != 0 && final_video != stream->content_length)
        || (final_audio != 0
            && final_audio != stream->audio_content_length)) {
        /* Never publish the new identity until all old bytes are gone. */
        if (!download_remove_stale(video_part)
            || !download_remove_stale(audio_part)
            || !download_remove_stale(video_final)
            || !download_remove_stale(audio_final)
            || !download_identity_write(identity_path, identity)) {
            download_set_state(manager, OFFLINE_ITEM_PAUSED,
                               "stale download data could not be reset");
            download_reset_active(manager);
            return false;
        }
        existing_video = 0;
        existing_audio = 0;
        final_video = 0;
        final_audio = 0;
        item->downloaded_bytes = 0;
    } else {
        if (unreceipted && !download_identity_write(identity_path, identity)) {
            download_set_state(manager, OFFLINE_ITEM_PAUSED,
                               "download metadata could not be saved");
            download_reset_active(manager);
            return false;
        }
        if (final_video == stream->content_length && existing_video != 0) {
            (void) remove(video_part);
            existing_video = 0;
        }
        if (final_audio == stream->audio_content_length
            && existing_audio != 0) {
            (void) remove(audio_part);
            existing_audio = 0;
        }
        item->downloaded_bytes = final_video + final_audio
            + existing_video + existing_audio;
    }
    uint64_t retained = item->downloaded_bytes;
    uint64_t available = 0;
    if (!tilefinch_platform_query_free_space(
            manager->library->directory, &available)) {
        download_set_state(manager, OFFLINE_ITEM_PAUSED,
                           "free " OFFLINE_DL_STORAGE_LOWER " space is unavailable");
        download_reset_active(manager);
        return false;
    }
    manager->available_bytes = available;
    offline_download_speed_reset(&manager->speed, retained);
    uint64_t remaining = required >= retained ? required - retained : required;
    if (!offline_download_space_admits(available, remaining)) {
        download_set_state(manager, OFFLINE_ITEM_PAUSED,
                           "not enough free " OFFLINE_DL_STORAGE_LOWER " space");
        download_reset_active(manager);
        return false;
    }
    if (!offline_library_apply_youtube_stream(
            manager->library, manager->active_id, stream)) {
        download_set_state(manager, OFFLINE_ITEM_PAUSED,
                           "download metadata could not be saved");
        download_reset_active(manager);
        return false;
    }
    item = offline_library_find_mutable(manager->library, manager->active_id);
    if (final_video == stream->content_length
        && (!stream->split_streams
            || final_audio == stream->audio_content_length)) {
        download_mark_ready(manager, item);
        download_reset_active(manager);
        return true;
    }
    if (final_video == stream->content_length && stream->split_streams) {
        if (!download_begin_part(
                manager, stream->audio_url, stream->audio_content_length,
                ".audio.part")) {
            download_set_state(manager, OFFLINE_ITEM_PAUSED,
                               "audio download file could not be opened");
            download_reset_active(manager);
            return false;
        }
        manager->phase = OFFLINE_DOWNLOAD_AUDIO;
        return true;
    }
    if (!download_begin_part(
            manager, stream->media_url, stream->content_length,
            ".video.part")) {
        download_set_state(manager, OFFLINE_ITEM_PAUSED,
                           "video download file could not be opened");
        download_reset_active(manager);
        return false;
    }
    manager->phase = OFFLINE_DOWNLOAD_VIDEO;
    return true;
}

static bool download_enqueue_chunk(OfflineDownloadManager *manager)
{
    if (manager == NULL || manager->request_id != 0
        || manager->output == NULL || manager->part_offset >= manager->part_total)
        return false;
    uint64_t remaining = manager->part_total - manager->part_offset;
    size_t wanted = remaining < OFFLINE_DOWNLOAD_CHUNK_BYTES
        ? (size_t) remaining : OFFLINE_DOWNLOAD_CHUNK_BYTES;
    const char *media_url = manager->phase == OFFLINE_DOWNLOAD_AUDIO
        ? manager->stream.audio_url : manager->stream.media_url;
    if (!media_http_build_range_url(
            media_url, manager->part_offset,
            manager->part_offset + wanted - 1u,
            manager->request_url, sizeof(manager->request_url)))
        return false;
    FetchRequest request = {
        .method = "GET",
        .allow_http_errors = true,
        .accept = "video/mp4,video/*;q=0.9,*/*;q=0.5",
        .sec_fetch_dest = "video",
        .sec_fetch_mode = "no-cors",
        .sec_fetch_site = "cross-site",
        .user_agent = OFFLINE_DOWNLOAD_USER_AGENT,
        .credentials = FETCH_CREDENTIALS_OMIT,
        .redirect_url_validator = youtube_media_url_supported
    };
    /* The request object is deep-copied by the scheduler. Use the selected
       item's watch URL as the referrer rather than any array position. */
    OfflineLibraryItem *item = offline_library_find_mutable(
        manager->library, manager->active_id);
    request.referer = item == NULL ? NULL : item->source_url;
    request.initiator_url = request.referer;
    request.referrer_source = request.referer;
    manager->request_first = manager->part_offset;
    manager->request_length = wanted;
    manager->request_written = 0;
    manager->headers_valid = false;
    FetchStreamOptions stream = {
        .on_headers = download_headers,
        .on_body = download_body,
        .opaque = manager,
        .chunk_bytes = 16u * 1024u
    };
    manager->request_id = fetch_scheduler_enqueue_stream(
        manager->scheduler, manager->request_url, &request,
        wanted, 30000, &stream);
    return manager->request_id != 0;
}

static bool download_publish_part(
    OfflineDownloadManager *manager, const char *part_suffix,
    const char *final_suffix)
{
    char part[OFFLINE_LIBRARY_DIRECTORY_LIMIT + 40u];
    char final[OFFLINE_LIBRARY_DIRECTORY_LIMIT + 40u];
    if (!offline_library_item_path(
            manager->library, manager->active_id, part_suffix,
            part, sizeof(part))
        || !offline_library_item_path(
            manager->library, manager->active_id, final_suffix,
            final, sizeof(final))) return false;
    return tilefinch_platform_replace_file(part, final, NULL);
}

static bool download_advance_part(OfflineDownloadManager *manager)
{
    if (manager->output == NULL || !download_close_output(manager)) {
        download_set_state(manager, OFFLINE_ITEM_PAUSED,
                           download_finalize_error);
        download_reset_active(manager);
        return false;
    }
    if (manager->phase == OFFLINE_DOWNLOAD_VIDEO) {
        if (!download_publish_part(
                manager, ".video.part", ".video.mp4")) {
            download_set_state(manager, OFFLINE_ITEM_PAUSED,
                               "video file could not be published");
            download_reset_active(manager);
            return false;
        }
        if (manager->stream.split_streams) {
            if (!download_begin_part(
                    manager, manager->stream.audio_url,
                    manager->stream.audio_content_length,
                    ".audio.part")) {
                download_set_state(manager, OFFLINE_ITEM_PAUSED,
                                   "audio download file could not be opened");
                download_reset_active(manager);
                return false;
            }
            manager->phase = OFFLINE_DOWNLOAD_AUDIO;
            return true;
        }
    } else if (manager->phase == OFFLINE_DOWNLOAD_AUDIO
               && !download_publish_part(
                      manager, ".audio.part", ".audio.mp4")) {
        download_set_state(manager, OFFLINE_ITEM_PAUSED,
                           "audio file could not be published");
        download_reset_active(manager);
        return false;
    }
    OfflineLibraryItem *item = offline_library_find_mutable(
        manager->library, manager->active_id);
    download_mark_ready(manager, item);
    download_reset_active(manager);
    return true;
}

TilefinchTransfer offline_download_manager_pump(OfflineDownloadManager *manager)
{
    TilefinchTransfer turn = {0};
    uint32_t id;
    if (!offline_download_manager_active(manager, &id)) return turn;
    (void)offline_download_manager_pump_one(manager);
    if (offline_download_manager_active(manager, NULL)) return turn;
    turn.id = id;
    const OfflineLibraryItem *item = offline_library_find(manager->library, id);
    if (!item || item->state != OFFLINE_ITEM_READY) {
        turn.result = TILEFINCH_TRANSFER_STOPPED;
    } else {
        turn.result = item->type == OFFLINE_ITEM_FILE
            ? TILEFINCH_TRANSFER_FILE : TILEFINCH_TRANSFER_VIDEO;
        (void)offline_download_manager_start_next_queued(manager, &turn.next_id);
    }
    return turn;
}

bool offline_download_manager_pump_one(OfflineDownloadManager *manager)
{
    if (manager == NULL || manager->active_id == 0) return false;
    if (manager->phase == OFFLINE_DOWNLOAD_FILE) {
        bool changed = file_download_pump(manager->file);
        if (!file_download_active(manager->file, NULL)) {
            const OfflineLibraryItem *item = offline_library_find(manager->library, manager->active_id);
            snprintf(manager->error, sizeof(manager->error), "%s", item == NULL ? "Download stopped" : item->failure_reason);
            manager->active_id = 0;
            manager->phase = OFFLINE_DOWNLOAD_IDLE;
            file_download_destroy(manager->file);
            manager->file = NULL;
        }
        return changed;
    }
    if (manager->phase == OFFLINE_DOWNLOAD_RESOLVE)
        return download_resolve(manager);
    if (manager->request_id == 0) {
        if (manager->part_offset >= manager->part_total)
            return download_advance_part(manager);
        if (!download_enqueue_chunk(manager)) {
            download_set_state(manager, OFFLINE_ITEM_PAUSED,
                               "download request could not start");
            download_reset_active(manager);
            return false;
        }
        return true;
    }
    offline_download_pump_transfer(manager->scheduler);
    bool success = false;
    FetchStreamMetrics metrics = {0};
    if (manager->completion == NULL) {
        download_set_state(manager, OFFLINE_ITEM_PAUSED,
                           "download completion buffer is unavailable");
        download_reset_active(manager);
        return false;
    }
    FetchResult *result = manager->completion;
    if (!fetch_scheduler_take_stream(
            manager->scheduler, manager->request_id,
            &success, &metrics, result)) return false;
    manager->request_id = 0;
    bool exact = success && manager->headers_valid
        && manager->request_written == manager->request_length
        && metrics.bytes_received == manager->request_length;
    if (exact && fflush(manager->output) != 0) {
        snprintf(manager->error, sizeof(manager->error),
                 OFFLINE_DL_STORAGE_NAME " write failed");
        exact = false;
    }
    if (!exact) {
        fetch_result_destroy(result);
        result->budget = manager->budget;
        /* Do not store transport diagnostics, which may quote the signed
           media URL (including the query) in the library and UI. */
        download_set_state(manager, OFFLINE_ITEM_PAUSED,
                           manager->error[0] == '\0'
                               ? "download chunk was incomplete"
                               : manager->error);
        download_reset_active(manager);
        return false;
    }
    fetch_result_destroy(result);
    result->budget = manager->budget;
    manager->part_offset += manager->request_length;
    OfflineLibraryItem *item = offline_library_find_mutable(
        manager->library, manager->active_id);
    if (item != NULL) {
        uint64_t video_done = manager->phase == OFFLINE_DOWNLOAD_AUDIO
            ? item->content_bytes : 0;
        item->downloaded_bytes = video_done + manager->part_offset;
        offline_download_speed_sample(&manager->speed, item->downloaded_bytes);
        manager->available_bytes = manager->available_bytes
                >= manager->request_length
            ? manager->available_bytes - manager->request_length : 0;
    }
    return true;
}

bool offline_download_manager_pause(
    OfflineDownloadManager *manager, uint32_t id)
{
    if (manager == NULL || id == 0) return false;
    OfflineLibraryItem *item = offline_library_find_mutable(
        manager->library, id);
    if (item != NULL && item->type == OFFLINE_ITEM_FILE) {
        if (manager->active_id == id) {
            if (!file_download_pause(manager->file, id)) return false;
            file_download_destroy(manager->file);
            manager->file = NULL;
            manager->active_id = 0;
            manager->phase = OFFLINE_DOWNLOAD_IDLE;
            return true;
        }
        if (item->state == OFFLINE_ITEM_READY) return false;
        item->state = OFFLINE_ITEM_PAUSED;
        return offline_library_save(manager->library);
    }
    if (item == NULL || item->type != OFFLINE_ITEM_YOUTUBE
        || item->state == OFFLINE_ITEM_READY) return false;
    if (manager->active_id == id) {
        download_cancel_request(manager);
        if (!download_close_output(manager)) {
            snprintf(manager->error, sizeof(manager->error), "%s",
                     download_finalize_error);
            snprintf(item->failure_reason, sizeof(item->failure_reason),
                     "%s", download_finalize_error);
        }
        download_reset_active(manager);
    }
    item->state = OFFLINE_ITEM_PAUSED;
    return offline_library_save(manager->library);
}

bool offline_download_manager_active(
    const OfflineDownloadManager *manager, uint32_t *id)
{
    if (manager == NULL || manager->active_id == 0) return false;
    if (id != NULL) *id = manager->active_id;
    return true;
}

bool offline_download_manager_snapshot(
    const OfflineDownloadManager *manager, uint32_t id,
    OfflineDownloadSnapshot *snapshot)
{
    if (snapshot != NULL) memset(snapshot, 0, sizeof(*snapshot));
    if (manager == NULL || manager->library == NULL || snapshot == NULL
        || id == 0) return false;
    const OfflineLibraryItem *item = offline_library_find(
        manager->library, id);
    if (item == NULL || (item->type != OFFLINE_ITEM_YOUTUBE && item->type != OFFLINE_ITEM_FILE)) return false;
    bool active = manager->active_id == id;
    snapshot->id = id;
    snapshot->phase = active ? manager->phase : OFFLINE_DOWNLOAD_IDLE;
    snapshot->downloaded_bytes = item->downloaded_bytes;
    snapshot->active = active;
    if (item->type == OFFLINE_ITEM_FILE) {
        /* Until a file is READY its record holds the admission bound, not
           a length; only its live response may know one. */
        snapshot->total_bytes = item->state == OFFLINE_ITEM_READY
            ? item->content_bytes : 0;
        if (active)
            (void) file_download_progress(
                manager->file, id, &snapshot->total_bytes,
                &snapshot->available_bytes, &snapshot->bytes_per_second);
    } else {
        snapshot->total_bytes = item->content_bytes + item->audio_bytes;
        if (active) {
            snapshot->available_bytes = manager->available_bytes;
            snapshot->bytes_per_second = manager->speed.bytes_per_second;
        }
    }
    snprintf(snapshot->failure_reason, sizeof(snapshot->failure_reason),
             "%s", item->failure_reason);
    return true;
}

void offline_download_manager_destroy(OfflineDownloadManager *manager)
{
    if (manager == NULL) return;
    if (manager->active_id != 0)
        (void) offline_download_manager_pause(
            manager, manager->active_id);
    file_download_destroy(manager->file);
    manager->file = NULL;
    if (manager->completion != NULL) {
        fetch_result_destroy(manager->completion);
        budget_free(manager->budget, manager->completion);
        manager->completion = NULL;
    }
    if (manager->scheduler != NULL)
        fetch_scheduler_destroy(manager->scheduler);
    manager->scheduler = NULL;
    manager->active_id = 0;
}
#endif

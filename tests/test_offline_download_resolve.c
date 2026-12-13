/* The offline YouTube download's resolve step (review 1109 pass 2, NW-04
   question 4). The download is a frame pump that starts while the user
   reads a page, so its resolve must run as the worker-transport resolver
   job playback uses, one bounded step per pump, never as the synchronous
   resolver (up to 30 s of client ladder and watch page) inside one pump.

   Requests are answered by a response-keyed replay, whose media lane
   stands in for the PSP worker transport on the host. */

#include "tilefinch/budget.h"
#include "tilefinch/fetch.h"
#include "tilefinch/offline_download.h"
#include "tilefinch/offline_library.h"
#include "tilefinch/platform.h"
#include "tilefinch/session.h"
#include "tilefinch/youtube_lite.h"
#include "tilefinch/youtube_resolver.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#ifndef TILEFINCH_TEST_SOURCE_DIR
#define TILEFINCH_TEST_SOURCE_DIR "."
#endif

#define MIB (1024u * 1024u)

#define CHECK(value) do { \
    if (!(value)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #value); \
        return 1; \
    } \
} while (0)

typedef struct {
    const char *method;
    const char *url;
    const char *content_type;
    const char *body;
    size_t body_length;
} ReplayRecord;

static bool write_replay(char directory[128], const ReplayRecord *records,
                         size_t count)
{
    snprintf(directory, 128, "/tmp/tilefinch-offline-resolve-XXXXXX");
    if (mkdtemp(directory) == NULL) return false;
    bool ok = true;
    for (size_t i = 0; ok && i < count; i++) {
        char path[256];
        snprintf(path, sizeof(path), "%s/%04zu.body", directory, i);
        FILE *body = fopen(path, "wb");
        ok = body != NULL
            && (records[i].body == NULL
                || fwrite(records[i].body, 1, records[i].body_length, body)
                       == records[i].body_length);
        if (body != NULL && fclose(body) != 0) ok = false;
        snprintf(path, sizeof(path), "%s/%04zu.meta", directory, i);
        FILE *meta = ok ? fopen(path, "wb") : NULL;
        ok = meta != NULL && fprintf(
            meta,
            "psp-http-trace=1\nmethod=%s\nurl=%s\n"
            "success=%d\nasync-delay-pumps=0\nexternal-cancel=0\n"
            "transport-timeout=0\nerror=%s\nstatus=200\nlength=%zu\n"
            "effective-url=%s\ncontent-type=%s\netag=\nlast-modified=\n"
            "cf-mitigated=\naccept-ch=\ncritical-ch=\n"
            "server=fixture-youtube\ncf-ray=\nset-cookie-count=0\n",
            records[i].method, records[i].url, records[i].body != NULL,
            records[i].body != NULL ? ""
                : "failed while fetching https://media.example/?token=not-for-storage",
            records[i].body_length,
            records[i].url, records[i].content_type) > 0;
        if (meta != NULL && fclose(meta) != 0) ok = false;
    }
    char path[256];
    snprintf(path, sizeof(path), "%s/trace.meta", directory);
    FILE *trace = ok ? fopen(path, "wb") : NULL;
    ok = trace != NULL && fprintf(
        trace, "psp-http-trace-clock=1\norigin-ms=1700000000000\n"
               "capture-complete=yes\nrecord-count=%zu\n", count) > 0;
    if (trace != NULL && fclose(trace) != 0) ok = false;
    return ok;
}

static void remove_tree(const char *path)
{
    DIR *directory = opendir(path);
    if (directory == NULL) {
        (void) unlink(path);
        return;
    }
    struct dirent *entry = NULL;
    while ((entry = readdir(directory)) != NULL) {
        if (strcmp(entry->d_name, ".") == 0
            || strcmp(entry->d_name, "..") == 0) continue;
        char child[400];
        snprintf(child, sizeof(child), "%s/%s", path, entry->d_name);
        remove_tree(child);
    }
    (void) closedir(directory);
    (void) rmdir(path);
}

static char *read_fixture(const char *name, size_t *length)
{
    char path[1024];
    snprintf(path, sizeof(path), "%s/tests/fixtures/%s",
             TILEFINCH_TEST_SOURCE_DIR, name);
    *length = 0;
    FILE *file = fopen(path, "rb");
    if (file == NULL) return NULL;
    char *data = NULL;
    long end = fseek(file, 0, SEEK_END) == 0 ? ftell(file) : -1;
    if (end >= 0 && fseek(file, 0, SEEK_SET) == 0
        && (data = malloc((size_t) end + 1u)) != NULL
        && fread(data, 1, (size_t) end, file) == (size_t) end) {
        data[end] = '\0';
        *length = (size_t) end;
    } else {
        free(data);
        data = NULL;
    }
    fclose(file);
    return data;
}

static size_t replay_requests(void)
{
    FetchTraceReplayStats stats = {0};
    return fetch_trace_replay_stats(&stats) ? stats.request_count : 0;
}

/* A player response the enriched client accepts: one progressive AVC/AAC
   format on a googlevideo host. */
static const char player_response[] =
    "{\"playabilityStatus\":{\"status\":\"OK\"},"
    "\"videoDetails\":{\"videoId\":\"%s\",\"title\":\"Fixture\"},"
    "\"streamingData\":{\"expiresInSeconds\":\"21540\",\"formats\":["
    "{\"itag\":18,\"width\":320,\"height\":240,\"bitrate\":200,"
    "\"contentLength\":\"2000\",\"approxDurationMs\":\"18950\","
    "\"mimeType\":\"video/mp4; codecs=\\\"avc1.42001e, mp4a.40.2\\\"\","
    "\"url\":\"https://rr2.googlevideo.com/videoplayback?"
    "expire=4102444800\\u0026itag=18\"}]}}";

static const char refusal[] =
    "{\"playabilityStatus\":{\"status\":\"UNPLAYABLE\","
    "\"reason\":\"Fixture refusal\"}}";

static const char watch_page[] =
    "<!doctype html><html><head><script>ytcfg.set({"
    "\"VISITOR_DATA\":\"CgtGaXh0dXJlVmlzaXQ%3D\","
    "\"INNERTUBE_API_KEY\":\"fixture-key\",\"STS\":20125});"
    "</script></head><body></body></html>";

typedef struct {
    Budget budget;
    BrowserSession session;
    OfflineLibrary library;
    OfflineDownloadManager download;
    char root[160];
    char replay[128];
    size_t replay_count;
    uint32_t id;
} Fixture;

static int fixture_open(Fixture *fixture, const char *video_id,
                        const ReplayRecord *records, size_t count)
{
    memset(fixture, 0, sizeof(*fixture));
    snprintf(fixture->root, sizeof(fixture->root),
             "/tmp/tilefinch-offline-resolve-%ld-%s", (long) getpid(),
             video_id);
    remove_tree(fixture->root);
    CHECK(mkdir(fixture->root, 0700) == 0);
    budget_init(&fixture->budget, 16u * MIB);
    budget_install_lexbor(&fixture->budget);
    char error[256] = {0};
    CHECK(write_replay(fixture->replay, records, count));
    fixture->replay_count = count;
    CHECK(browser_session_init(&fixture->session, &fixture->budget,
                               512u * 1024u)
          && fetch_trace_replay_begin_response_keyed(
              fixture->replay, error, sizeof(error)));
    offline_library_init(&fixture->library, &fixture->budget,
                         fixture->root);
    CHECK(offline_library_load(&fixture->library));
    char watch[128];
    snprintf(watch, sizeof(watch), "https://www.youtube.com/watch?v=%s",
             video_id);
    CHECK(offline_library_enqueue_youtube(
        &fixture->library, watch, "Fixture video", &fixture->id,
        error, sizeof(error)));
    offline_download_manager_init(&fixture->download, &fixture->budget,
                                  &fixture->session, &fixture->library);
    return 0;
}

static int fixture_close(Fixture *fixture)
{
    offline_download_manager_destroy(&fixture->download);
    fetch_trace_end();
    browser_session_destroy(&fixture->session);
    remove_tree(fixture->replay);
    remove_tree(fixture->root);
    if (fixture->budget.current != 0)
        fprintf(stderr, "budget still holds %zu bytes\n",
                (size_t) fixture->budget.current);
    CHECK(fixture->budget.current == 0
          && fixture->budget.external_reserved == 0);
    return 0;
}

/* Pumps the RESOLVE phase to its end, recording the most replay requests
   any one pump made. */
static size_t pump_resolve(OfflineDownloadManager *download,
                           size_t *most_requests_per_pump)
{
    size_t pumps = 0;
    *most_requests_per_pump = 0;
    while (pumps < 4096 && download->active_id != 0
           && download->phase == OFFLINE_DOWNLOAD_RESOLVE) {
        size_t before = replay_requests();
        (void) offline_download_manager_pump_one(download);
        size_t made = replay_requests() - before;
        if (made > *most_requests_per_pump) *most_requests_per_pump = made;
        pumps++;
    }
    return pumps;
}

/* The full ladder: three refused clients, the watch page, the enriched
   request. Each of those is a request on the worker, and a frame pump
   starts at most one of them; the synchronous resolver made all five
   inside the first pump. */
static int test_resolve_spans_pumps(void)
{
    char player[sizeof(player_response) + 16];
    int player_length = snprintf(player, sizeof(player), player_response,
                                 "TFTEST00002");
    ReplayRecord records[] = {
        {"POST",
         "https://www.youtube.com/youtubei/v1/player?prettyPrint=false",
         "application/json", refusal, sizeof(refusal) - 1u},
        {"GET",
         "https://www.youtube.com/watch?v=TFTEST00002"
         "&bpctr=9999999999&has_verified=1",
         "text/html; charset=utf-8", watch_page, sizeof(watch_page) - 1u},
        {"POST",
         "https://www.youtube.com/youtubei/v1/player?key=fixture-key"
         "&prettyPrint=false",
         "application/json", player, (size_t) player_length}
    };
    Fixture fixture;
    if (fixture_open(&fixture, "TFTEST00002", records, 3) != 0) return 1;
    OfflineDownloadManager *download = &fixture.download;
    CHECK(offline_download_manager_start(download, fixture.id)
          && download->phase == OFFLINE_DOWNLOAD_RESOLVE);
    size_t most = 0;
    size_t pumps = pump_resolve(download, &most);
    size_t requests = replay_requests();
    const OfflineLibraryItem *item =
        offline_library_find(&fixture.library, fixture.id);
    if (most > 1u || pumps < 10u)
        fprintf(stderr, "resolve: %zu pumps, %zu requests, at most %zu in"
                " one pump, phase %d, error \"%s\"\n", pumps, requests,
                most, (int) download->phase,
                item == NULL ? "" : item->failure_reason);
    /* Five requests, never two in one pump, each over several pumps
       (start, poll, parse). */
    CHECK(requests == 5u && most == 1u && pumps >= 10u);
    /* The resolved stream reached the transfer unchanged. */
    CHECK(download->active_id == fixture.id
          && download->phase == OFFLINE_DOWNLOAD_VIDEO
          && download->stream.itag == 18
          && download->stream.content_length == 2000u
          && download->stream.client_attempts == 4u
          && item != NULL && item->state == OFFLINE_ITEM_DOWNLOADING
          && item->content_bytes == 2000u);
    CHECK(offline_download_manager_pause(download, fixture.id)
          && !offline_download_manager_active(download, NULL)
          && item->state == OFFLINE_ITEM_PAUSED);
    return fixture_close(&fixture);
}

/* YT-01: the provider's cached API identity also serves the download, so
   its resolve is the one enriched request. */
static int test_resolve_uses_cached_identity(void)
{
    size_t page_length = 0, next_length = 0;
    char *page = read_fixture("http-site-adapter-youtube/0000.body",
                              &page_length);
    char *next = read_fixture("http-site-adapter-youtube/0001.body",
                              &next_length);
    CHECK(page != NULL && next != NULL);
    char player[sizeof(player_response) + 16];
    int player_length = snprintf(player, sizeof(player), player_response,
                                 "TFTEST00001");
    ReplayRecord records[] = {
        {"GET",
         "https://m.youtube.com/watch?v=TFTEST00001&bpctr=9999999999"
         "&has_verified=1",
         "text/html; charset=utf-8", page, page_length},
        {"POST",
         "https://m.youtube.com/youtubei/v1/next?key=fixture-key"
         "&prettyPrint=false",
         "application/json", next, next_length},
        {"POST",
         "https://www.youtube.com/youtubei/v1/player?key=fixture-key"
         "&prettyPrint=false",
         "application/json", player, (size_t) player_length}
    };
    Fixture fixture;
    if (fixture_open(&fixture, "TFTEST00001", records, 3) != 0) return 1;
    char error[256] = {0};
    YoutubeLiteDocument document = {0};
    YoutubeLiteResolverIdentity identity = {0};
    CHECK(youtube_lite_load(
              &fixture.budget, &fixture.session,
              "https://www.youtube.com/watch?v=TFTEST00001"
              "&tilefinch_view=comments",
              1u * MIB, 1000, &document, error, sizeof(error))
          && youtube_lite_resolver_identity_get(&fixture.session,
                                                &identity));
    youtube_lite_document_destroy(&document);
    OfflineDownloadManager *download = &fixture.download;
    CHECK(offline_download_manager_start(download, fixture.id));
    size_t before = replay_requests(), most = 0;
    size_t pumps = pump_resolve(download, &most);
    size_t made = replay_requests() - before;
    const OfflineLibraryItem *item =
        offline_library_find(&fixture.library, fixture.id);
    if (made != 1u || download->phase != OFFLINE_DOWNLOAD_VIDEO)
        fprintf(stderr, "cached resolve: %zu requests over %zu pumps,"
                " phase %d, error \"%s\"\n", made, pumps,
                (int) download->phase,
                item == NULL ? "" : item->failure_reason);
    CHECK(made == 1u && pumps >= 3u
          && download->phase == OFFLINE_DOWNLOAD_VIDEO
          && download->stream.itag == 18
          && download->stream.client_attempts == 1u);
    free(page);
    free(next);
    return fixture_close(&fixture);
}

/* Pause in the middle of the resolve (the request is on the worker):
   the job and its buffers go back, and nothing more is requested. */
static int test_pause_during_resolve(void)
{
    char player[sizeof(player_response) + 16];
    int player_length = snprintf(player, sizeof(player), player_response,
                                 "TFTEST00003");
    ReplayRecord records[] = {
        {"POST",
         "https://www.youtube.com/youtubei/v1/player?prettyPrint=false",
         "application/json", refusal, sizeof(refusal) - 1u},
        {"POST",
         "https://www.youtube.com/youtubei/v1/player?key=fixture-key"
         "&prettyPrint=false",
         "application/json", player, (size_t) player_length}
    };
    Fixture fixture;
    if (fixture_open(&fixture, "TFTEST00003", records, 2) != 0) return 1;
    OfflineDownloadManager *download = &fixture.download;
    CHECK(offline_download_manager_start(download, fixture.id));
    (void) offline_download_manager_pump_one(download);
    CHECK(download->phase == OFFLINE_DOWNLOAD_RESOLVE
          && replay_requests() == 1u);
    CHECK(offline_download_manager_pause(download, fixture.id)
          && !offline_download_manager_active(download, NULL));
    const OfflineLibraryItem *item =
        offline_library_find(&fixture.library, fixture.id);
    CHECK(item != NULL && item->state == OFFLINE_ITEM_PAUSED
          && download->phase == OFFLINE_DOWNLOAD_IDLE);
    for (unsigned pump = 0; pump < 8u; pump++)
        CHECK(!offline_download_manager_pump_one(download));
    CHECK(replay_requests() == 1u);
    /* A retry resolves again from the start; tearing the manager down in
       the middle of it returns the job too (fixture_close checks the
       Budget). */
    CHECK(offline_download_manager_start(download, fixture.id)
          && download->phase == OFFLINE_DOWNLOAD_RESOLVE);
    (void) offline_download_manager_pump_one(download);
    CHECK(download->phase == OFFLINE_DOWNLOAD_RESOLVE
          && replay_requests() == 2u);
    return fixture_close(&fixture);
}

typedef struct {
    unsigned polls;
    unsigned cancel_after;
} CancelProbe;

static bool cancel_after_polls(void *opaque)
{
    CancelProbe *probe = opaque;
    return ++probe->polls > probe->cancel_after;
}

/* O during the resolve: the frame pump's cancel callback is polled by the
   job, which stops with the resolver's cancel message, and the PSP loop
   then pauses the item. */
static int test_cancel_during_resolve(void)
{
    char player[sizeof(player_response) + 16];
    int player_length = snprintf(player, sizeof(player), player_response,
                                 "TFTEST00004");
    ReplayRecord records[] = {
        {"POST",
         "https://www.youtube.com/youtubei/v1/player?prettyPrint=false",
         "application/json", refusal, sizeof(refusal) - 1u},
        {"POST",
         "https://www.youtube.com/youtubei/v1/player?key=fixture-key"
         "&prettyPrint=false",
         "application/json", player, (size_t) player_length}
    };
    Fixture fixture;
    if (fixture_open(&fixture, "TFTEST00004", records, 2) != 0) return 1;
    OfflineDownloadManager *download = &fixture.download;
    CancelProbe probe = {.cancel_after = 2u};
    offline_download_manager_set_cancel(download, cancel_after_polls,
                                        &probe);
    CHECK(offline_download_manager_start(download, fixture.id));
    size_t most = 0;
    size_t pumps = pump_resolve(download, &most);
    const OfflineLibraryItem *item =
        offline_library_find(&fixture.library, fixture.id);
    CHECK(item != NULL);
    if (strstr(item->failure_reason, "cancelled") == NULL)
        fprintf(stderr, "cancel: %zu pumps, state %d, error \"%s\"\n",
                pumps, (int) item->state, item->failure_reason);
    CHECK(!offline_download_manager_active(download, NULL)
          && item->state == OFFLINE_ITEM_FAILED
          && strcmp(item->failure_reason,
                    "YouTube resolution cancelled") == 0
          && strcmp(download->error, "YouTube resolution cancelled") == 0
          && pumps == 3u && replay_requests() <= 1u);
    /* psp_loop_pump_offline_download pauses a cancelled item. */
    CHECK(offline_download_manager_pause(download, fixture.id)
          && item->state == OFFLINE_ITEM_PAUSED);
    return fixture_close(&fixture);
}

/* Raw transport diagnostics may contain a signed URL; never persist them. */
static int test_failed_resolve_message(void)
{
    ReplayRecord records[] = {
        {"POST",
         "https://www.youtube.com/youtubei/v1/player?prettyPrint=false",
         "application/json", refusal, sizeof(refusal) - 1u},
        {"GET",
         "https://www.youtube.com/watch?v=TFTEST00005"
         "&bpctr=9999999999&has_verified=1",
         "text/html; charset=utf-8", NULL, 0u}
    };
    Fixture fixture;
    if (fixture_open(&fixture, "TFTEST00005", records, 2) != 0) return 1;
    OfflineDownloadManager *download = &fixture.download;
    CHECK(offline_download_manager_start(download, fixture.id));
    size_t most = 0;
    (void) pump_resolve(download, &most);
    const OfflineLibraryItem *item =
        offline_library_find(&fixture.library, fixture.id);
    CHECK(item != NULL);
    CHECK(!offline_download_manager_active(download, NULL)
          && item->state == OFFLINE_ITEM_FAILED && most <= 1u
          && strcmp(item->failure_reason,
                    "YouTube video could not be resolved") == 0
          && strcmp(download->error, item->failure_reason) == 0);
    OfflineLibrary saved;
    offline_library_init(&saved, &fixture.budget, fixture.root);
    CHECK(offline_library_load(&saved));
    item = offline_library_find(&saved, fixture.id);
    CHECK(item != NULL && strcmp(item->failure_reason, download->error) == 0);
    return fixture_close(&fixture);
}

static int test_failed_media_message(void)
{
    static const char url[] =
        "https://rr2.googlevideo.com/videoplayback?id=v&token=not-for-storage";
    ReplayRecord records[] = {{"GET", url, "video/mp4", NULL, 0u}};
    Fixture fixture;
    if (fixture_open(&fixture, "TFTEST00013", records, 1) != 0) return 1;
    YoutubeStream stream = {
        .video_id = "TFTEST00013", .content_length = 2000, .itag = 18,
    };
    snprintf(stream.media_url, sizeof(stream.media_url), "%s", url);
    OfflineDownloadManager *download = &fixture.download;
    CHECK(offline_download_manager_start(download, fixture.id)
          && offline_download_manager_adopt_resolved(download, &stream));
    for (unsigned i = 0; i < 32 && offline_download_manager_active(download, NULL); i++)
        (void) offline_download_manager_pump_one(download);
    const OfflineLibraryItem *item =
        offline_library_find(&fixture.library, fixture.id);
    CHECK(!offline_download_manager_active(download, NULL)
          && item != NULL && item->state == OFFLINE_ITEM_PAUSED
          && strstr(item->failure_reason, "not-for-storage") == NULL
          && strcmp(download->error, item->failure_reason) == 0);
    return fixture_close(&fixture);
}

static int test_resume_representation(void)
{
    Fixture fixture;
    ReplayRecord records[] = {
        {"GET", "https://www.youtube.com/watch?v=TFTEST00006",
         "text/html", watch_page, sizeof(watch_page) - 1u},
    };
    if (fixture_open(&fixture, "TFTEST00006", records, 1) != 0) return 1;
    OfflineDownloadManager *download = &fixture.download;
    YoutubeStream stream = {
        .video_id = "TFTEST00006", .content_length = 2000, .itag = 18,
        .media_url = "https://rr2.googlevideo.com/videoplayback?id=asset&lmt=1&expire=1",
    };
    CHECK(offline_download_manager_start(download, fixture.id)
          && offline_download_manager_adopt_resolved(download, &stream));
    CHECK(fputs("old prefix", download->output) >= 0
          && offline_download_manager_pause(download, fixture.id));
    snprintf(stream.media_url, sizeof(stream.media_url),
             "https://rr3.googlevideo.com/videoplayback?id=asset&lmt=1&expire=2");
    CHECK(offline_download_manager_start(download, fixture.id)
          && offline_download_manager_adopt_resolved(download, &stream)
          && download->part_offset == strlen("old prefix")
          && offline_download_manager_pause(download, fixture.id));
    snprintf(stream.media_url, sizeof(stream.media_url),
             "https://rr3.googlevideo.com/videoplayback?id=asset&lmt=2&expire=3");
    CHECK(offline_download_manager_start(download, fixture.id)
          && offline_download_manager_adopt_resolved(download, &stream)
          && download->part_offset == 0
          && offline_download_manager_pause(download, fixture.id));
    /* A nonempty directory at a partial path models a removal refusal.
       The old index must not be relabelled to the incoming representation. */
    char path[384], child[400];
    CHECK(offline_library_item_path(&fixture.library, fixture.id, ".audio.part",
                                     path, sizeof(path)) && mkdir(path, 0700) == 0);
    snprintf(child, sizeof(child), "%s/refuse", path);
    FILE *file = fopen(child, "wb");
    CHECK(file != NULL && fclose(file) == 0);
    stream.content_length = 3000; stream.itag = 134;
    CHECK(offline_download_manager_start(download, fixture.id)
          && !offline_download_manager_adopt_resolved(download, &stream));
    const OfflineLibraryItem *item = offline_library_find(&fixture.library, fixture.id);
    CHECK(item->state == OFFLINE_ITEM_PAUSED && item->content_bytes == 2000
          && item->itag == 18 && access(child, F_OK) == 0);
    return fixture_close(&fixture);
}

static bool item_file(const Fixture *fixture, const char *suffix,
                      char *path, size_t size)
{
    return offline_library_item_path(&fixture->library, fixture->id, suffix,
                                     path, size);
}

static bool write_bytes(const char *path, size_t length)
{
    FILE *file = fopen(path, "wb");
    if (file == NULL) return false;
    bool ok = true;
    for (size_t i = 0; ok && i < length; i++) ok = fputc('v', file) != EOF;
    return fclose(file) == 0 && ok;
}

static off_t file_length(const char *path)
{
    struct stat status;
    return stat(path, &status) == 0 ? status.st_size : -1;
}

static int test_unreadable_receipt_keeps_partial(void)
{
    Fixture fixture;
    ReplayRecord records[] = {
        {"GET", "https://www.youtube.com/watch?v=TFTEST00006",
         "text/html", watch_page, sizeof(watch_page) - 1u},
    };
    if (fixture_open(&fixture, "TFTEST00006", records, 1) != 0) return 1;
    OfflineDownloadManager *download = &fixture.download;
    YoutubeStream stream = {
        .video_id = "TFTEST00006", .content_length = 2000, .itag = 18,
        .media_url = "https://rr2.googlevideo.com/videoplayback?id=asset&lmt=1",
    };
    char receipt[384], part[384], held[400];
    CHECK(item_file(&fixture, ".video.identity", receipt, sizeof(receipt))
          && item_file(&fixture, ".video.part", part, sizeof(part)));
    snprintf(held, sizeof(held), "%s.held", receipt);
    CHECK(offline_download_manager_start(download, fixture.id)
          && offline_download_manager_adopt_resolved(download, &stream)
          && fputs("old prefix", download->output) >= 0
          && offline_download_manager_pause(download, fixture.id)
          && rename(receipt, held) == 0 && mkdir(receipt, 0700) == 0);
    /* A directory can open for input, but cannot supply receipt bytes. */
    CHECK(offline_download_manager_start(download, fixture.id)
          && !offline_download_manager_adopt_resolved(download, &stream));
    const OfflineLibraryItem *item = offline_library_find(&fixture.library, fixture.id);
    CHECK(item->state == OFFLINE_ITEM_PAUSED
          && strstr(item->failure_reason, "metadata could not be read") != NULL
          && file_length(part) == (off_t) strlen("old prefix"));
    CHECK(rmdir(receipt) == 0 && rename(held, receipt) == 0
          && offline_download_manager_start(download, fixture.id)
          && offline_download_manager_adopt_resolved(download, &stream)
          && download->part_offset == strlen("old prefix")
          && offline_download_manager_pause(download, fixture.id));
    return fixture_close(&fixture);
}

static int test_unavailable_video_payload_keeps_partial(void)
{
    Fixture fixture;
    ReplayRecord records[] = {
        {"GET", "https://www.youtube.com/watch?v=TFTEST00006",
         "text/html", watch_page, sizeof(watch_page) - 1u},
    };
    if (fixture_open(&fixture, "TFTEST00006", records, 1) != 0) return 1;
    OfflineDownloadManager *download = &fixture.download;
    YoutubeStream stream = {
        .video_id = "TFTEST00006", .content_length = 2000, .itag = 18,
        .media_url = "https://rr2.googlevideo.com/videoplayback?id=asset&lmt=1",
    };
    char part[384], audio[384];
    CHECK(item_file(&fixture, ".video.part", part, sizeof(part))
          && item_file(&fixture, ".audio.mp4", audio, sizeof(audio))
          && offline_download_manager_start(download, fixture.id)
          && offline_download_manager_adopt_resolved(download, &stream)
          && fputs("old prefix", download->output) >= 0
          && offline_download_manager_pause(download, fixture.id)
          && symlink(audio, audio) == 0);
    char *revision = strstr(stream.media_url, "lmt=1");
    CHECK(revision != NULL);
    revision[4] = '2';
    CHECK(offline_download_manager_start(download, fixture.id)
          && !offline_download_manager_adopt_resolved(download, &stream));
    const OfflineLibraryItem *item = offline_library_find(&fixture.library, fixture.id);
    CHECK(item->state == OFFLINE_ITEM_PAUSED
          && strstr(item->failure_reason, "files could not be checked") != NULL
          && file_length(part) == (off_t) strlen("old prefix"));
    revision[4] = '1';
    CHECK(unlink(audio) == 0 && offline_download_manager_start(download, fixture.id)
          && offline_download_manager_adopt_resolved(download, &stream)
          && download->part_offset == strlen("old prefix")
          && offline_download_manager_pause(download, fixture.id));
    return fixture_close(&fixture);
}

/* A brand-new download takes the reset branch with none of its files on
   the card: every removal answers ENOENT and must still count as done. */
static int test_new_download_resets_without_files(void)
{
    Fixture fixture;
    ReplayRecord records[] = {
        {"GET", "https://www.youtube.com/watch?v=TFTEST00007",
         "text/html", watch_page, sizeof(watch_page) - 1u},
    };
    if (fixture_open(&fixture, "TFTEST00007", records, 1) != 0) return 1;
    static const char *suffixes[] = {
        ".video.part", ".audio.part", ".video.mp4", ".audio.mp4",
        ".video.identity"
    };
    char path[384];
    for (size_t i = 0; i < sizeof(suffixes) / sizeof(suffixes[0]); i++)
        CHECK(item_file(&fixture, suffixes[i], path, sizeof(path))
              && access(path, F_OK) != 0);
    YoutubeStream stream = {
        .video_id = "TFTEST00007", .content_length = 2000, .itag = 135,
        .audio_content_length = 1000, .audio_itag = 140,
        .split_streams = true,
        .media_url = "https://rr2.googlevideo.com/videoplayback?id=v&lmt=1",
        .audio_url = "https://rr2.googlevideo.com/videoplayback?id=a&lmt=1",
    };
    OfflineDownloadManager *download = &fixture.download;
    CHECK(offline_download_manager_start(download, fixture.id)
          && offline_download_manager_adopt_resolved(download, &stream)
          && download->phase == OFFLINE_DOWNLOAD_VIDEO
          && download->part_offset == 0);
    CHECK(item_file(&fixture, ".video.identity", path, sizeof(path))
          && file_length(path) == 32);
    const OfflineLibraryItem *item =
        offline_library_find(&fixture.library, fixture.id);
    CHECK(item->state == OFFLINE_ITEM_DOWNLOADING
          && offline_download_manager_pause(download, fixture.id));
    return fixture_close(&fixture);
}

/* A download paused on 0.1.52 has an index naming the stream (lengths,
   itags, split flag) but no receipt. Updating must keep its bytes. */
static int test_unreceipted_download_resumes(void)
{
    Fixture fixture;
    ReplayRecord records[] = {
        {"GET", "https://www.youtube.com/watch?v=TFTEST00008",
         "text/html", watch_page, sizeof(watch_page) - 1u},
    };
    if (fixture_open(&fixture, "TFTEST00008", records, 1) != 0) return 1;
    YoutubeStream stream = {
        .video_id = "TFTEST00008", .content_length = 2000, .itag = 135,
        .audio_content_length = 1000, .audio_itag = 140,
        .split_streams = true,
        .media_url = "https://rr2.googlevideo.com/videoplayback?id=v&lmt=1&expire=1",
        .audio_url = "https://rr2.googlevideo.com/videoplayback?id=a&lmt=1&expire=1",
    };
    /* What 0.1.52 left: the index applied, a finished video and part of
       the audio, and no .video.identity. */
    CHECK(offline_library_apply_youtube_stream(
        &fixture.library, fixture.id, &stream));
    char video_final[384], audio_part[384], receipt[384];
    CHECK(item_file(&fixture, ".video.mp4", video_final, sizeof(video_final))
          && item_file(&fixture, ".audio.part", audio_part, sizeof(audio_part))
          && item_file(&fixture, ".video.identity", receipt, sizeof(receipt))
          && write_bytes(video_final, 2000) && write_bytes(audio_part, 300)
          && access(receipt, F_OK) != 0);
    snprintf(stream.media_url, sizeof(stream.media_url),
             "https://rr3.googlevideo.com/videoplayback?id=v&lmt=1&expire=2");
    snprintf(stream.audio_url, sizeof(stream.audio_url),
             "https://rr3.googlevideo.com/videoplayback?id=a&lmt=1&expire=2");
    OfflineDownloadManager *download = &fixture.download;
    CHECK(offline_download_manager_start(download, fixture.id)
          && offline_download_manager_adopt_resolved(download, &stream)
          && download->phase == OFFLINE_DOWNLOAD_AUDIO
          && download->part_offset == 300
          && file_length(video_final) == 2000
          && file_length(receipt) == 32);
    const OfflineLibraryItem *item =
        offline_library_find(&fixture.library, fixture.id);
    CHECK(item->downloaded_bytes == 2300
          && offline_download_manager_pause(download, fixture.id));
    /* The receipt now binds those bytes: another revision resets them. */
    snprintf(stream.audio_url, sizeof(stream.audio_url),
             "https://rr3.googlevideo.com/videoplayback?id=a&lmt=2&expire=3");
    CHECK(offline_download_manager_start(download, fixture.id)
          && offline_download_manager_adopt_resolved(download, &stream)
          && download->phase == OFFLINE_DOWNLOAD_VIDEO
          && download->part_offset == 0
          && access(video_final, F_OK) != 0
          && offline_download_manager_pause(download, fixture.id));
    return fixture_close(&fixture);
}

/* Without a receipt, an index that names another stream still resets. */
static int test_unreceipted_mismatch_resets(void)
{
    Fixture fixture;
    ReplayRecord records[] = {
        {"GET", "https://www.youtube.com/watch?v=TFTEST00009",
         "text/html", watch_page, sizeof(watch_page) - 1u},
    };
    if (fixture_open(&fixture, "TFTEST00009", records, 1) != 0) return 1;
    YoutubeStream stream = {
        .video_id = "TFTEST00009", .content_length = 2000, .itag = 18,
        .media_url = "https://rr2.googlevideo.com/videoplayback?id=v&lmt=1",
    };
    CHECK(offline_library_apply_youtube_stream(
        &fixture.library, fixture.id, &stream));
    char video_part[384], receipt[384];
    CHECK(item_file(&fixture, ".video.part", video_part, sizeof(video_part))
          && item_file(&fixture, ".video.identity", receipt, sizeof(receipt))
          && write_bytes(video_part, 500));
    stream.itag = 22; /* same length, another format */
    OfflineDownloadManager *download = &fixture.download;
    CHECK(offline_download_manager_start(download, fixture.id)
          && offline_download_manager_adopt_resolved(download, &stream)
          && download->phase == OFFLINE_DOWNLOAD_VIDEO
          && download->part_offset == 0
          && file_length(video_part) == 0
          && file_length(receipt) == 32
          && offline_download_manager_pause(download, fixture.id));
    return fixture_close(&fixture);
}

/* A part longer than its stream is not a prefix of it. Opening it for
   the next stream restarts that stream instead of failing the attempt. */
static int test_oversized_part_restarts(void)
{
    Fixture fixture;
    ReplayRecord records[] = {
        {"GET", "https://www.youtube.com/watch?v=TFTEST00010",
         "text/html", watch_page, sizeof(watch_page) - 1u},
    };
    if (fixture_open(&fixture, "TFTEST00010", records, 1) != 0) return 1;
    YoutubeStream stream = {
        .video_id = "TFTEST00010", .content_length = 2000, .itag = 135,
        .audio_content_length = 1000, .audio_itag = 140,
        .split_streams = true,
        .media_url = "https://rr2.googlevideo.com/videoplayback?id=v&lmt=1",
        .audio_url = "https://rr2.googlevideo.com/videoplayback?id=a&lmt=1",
    };
    OfflineDownloadManager *download = &fixture.download;
    CHECK(offline_download_manager_start(download, fixture.id)
          && offline_download_manager_adopt_resolved(download, &stream)
          && download->phase == OFFLINE_DOWNLOAD_VIDEO
          && offline_download_manager_pause(download, fixture.id));
    /* The whole video arrived but was not yet published. */
    char video_part[384], video_final[384], audio_part[384];
    CHECK(item_file(&fixture, ".video.part", video_part, sizeof(video_part))
          && item_file(&fixture, ".video.mp4", video_final, sizeof(video_final))
          && item_file(&fixture, ".audio.part", audio_part, sizeof(audio_part))
          && write_bytes(video_part, 2000));
    CHECK(offline_download_manager_start(download, fixture.id)
          && offline_download_manager_adopt_resolved(download, &stream)
          && download->phase == OFFLINE_DOWNLOAD_VIDEO
          && download->part_offset == download->part_total);
    CHECK(write_bytes(audio_part, 1500));
    (void) offline_download_manager_pump_one(download);
    const OfflineLibraryItem *item =
        offline_library_find(&fixture.library, fixture.id);
    CHECK(download->active_id == fixture.id
          && download->phase == OFFLINE_DOWNLOAD_AUDIO
          && download->part_offset == 0
          && item->state == OFFLINE_ITEM_DOWNLOADING
          && file_length(video_final) == 2000
          && file_length(audio_part) == 0
          && offline_download_manager_pause(download, fixture.id));
    return fixture_close(&fixture);
}

static int test_final_close_failure(bool audio, bool pause)
{
    Fixture fixture;
    ReplayRecord records[] = {
        {"GET", "https://www.youtube.com/watch?v=TFTEST00011",
         "text/html", watch_page, sizeof(watch_page) - 1u},
    };
    if (fixture_open(&fixture, "TFTEST00011", records, 1) != 0) return 1;
    YoutubeStream stream = {
        .video_id = "TFTEST00011", .content_length = 2000, .itag = 135,
        .audio_content_length = 1000, .audio_itag = 140,
        .split_streams = true,
        .media_url = "https://rr2.googlevideo.com/videoplayback?id=v",
        .audio_url = "https://rr2.googlevideo.com/videoplayback?id=a",
    };
    OfflineDownloadManager *download = &fixture.download;
    CHECK(offline_download_manager_start(download, fixture.id)
          && offline_download_manager_adopt_resolved(download, &stream)
          && offline_download_manager_pause(download, fixture.id));
    char part[384], final[384], video[384];
    CHECK(item_file(&fixture, ".video.mp4", video, sizeof(video))
          && item_file(&fixture, audio ? ".audio.part" : ".video.part",
                       part, sizeof(part))
          && item_file(&fixture, audio ? ".audio.mp4" : ".video.mp4",
                       final, sizeof(final))
          && (!audio || write_bytes(video, 2000))
          && write_bytes(part, audio ? 1000 : 2000));
    CHECK(offline_download_manager_start(download, fixture.id)
          && offline_download_manager_adopt_resolved(download, &stream)
          && download->phase == (audio ? OFFLINE_DOWNLOAD_AUDIO
                                      : OFFLINE_DOWNLOAD_VIDEO)
          && download->part_offset == download->part_total);
    /* The length looks complete, but the underlying writer fails at close.
       Leave pending data in the pause case to fault the flush as well. */
    if (pause) CHECK(fputc('x', download->output) != EOF);
    CHECK(close(fileno(download->output)) == 0);
    if (pause) CHECK(offline_download_manager_pause(download, fixture.id));
    else (void) offline_download_manager_pump_one(download);
    const OfflineLibraryItem *item =
        offline_library_find(&fixture.library, fixture.id);
    CHECK(!offline_download_manager_active(download, NULL)
          && item != NULL && item->state == OFFLINE_ITEM_PAUSED
          && strstr(item->failure_reason, "could not be finalized") != NULL
          && item->downloaded_bytes == (audio ? 2000u : 0u)
          && access(final, F_OK) != 0 && access(part, F_OK) != 0
          && (!audio || file_length(video) == 2000));
    CHECK(offline_download_manager_start(download, fixture.id)
          && offline_download_manager_adopt_resolved(download, &stream)
          && download->part_offset == 0
          && offline_download_manager_pause(download, fixture.id));
    return fixture_close(&fixture);
}

int main(void)
{
    if (test_resolve_spans_pumps() != 0
        || test_resolve_uses_cached_identity() != 0
        || test_pause_during_resolve() != 0
        || test_cancel_during_resolve() != 0
        || test_failed_resolve_message() != 0
        || test_failed_media_message() != 0
        || test_resume_representation() != 0
        || test_unreadable_receipt_keeps_partial() != 0
        || test_unavailable_video_payload_keeps_partial() != 0
        || test_new_download_resets_without_files() != 0
        || test_unreceipted_download_resumes() != 0
        || test_unreceipted_mismatch_resets() != 0
        || test_oversized_part_restarts() != 0
        || test_final_close_failure(false, false) != 0
        || test_final_close_failure(true, false) != 0
        || test_final_close_failure(false, true) != 0
        || test_final_close_failure(true, true) != 0)
        return 1;
    printf("offline download resolve tests passed\n");
    return 0;
}

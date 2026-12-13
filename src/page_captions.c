#include "page_captions.h"
#include "tilefinch/url.h"
#include "tilefinch/user_agent.h"
#include "tilefinch/utf8_encode.h"

#include <limits.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

struct PageCaptions {
    Budget *budget;
    TilefinchRequestMode mode;
    TilefinchCredentialsMode credentials;
    uint8_t count;
    int8_t selected;
    MediaTrack tracks[MEDIA_TRACK_LIMIT];
    char urls[MEDIA_TRACK_LIMIT][MEDIA_CAPTION_URL_CAPACITY];
    FetchScheduler *scheduler;
    uint64_t request;
    WebVttBuilder *builder;
    size_t received;
};

static void track_label(lxb_dom_node_t *track, const char *attribute,
                        char *out, size_t capacity)
{
    size_t length = 0;
    const char *value = document_attribute(track, attribute, &length);
    if (!value) return;
    if (length >= capacity)
        length = tilefinch_utf8_complete_prefix(value, capacity - 1u);
    for (size_t i = 0; i < length; i++)
        out[i] = (unsigned char) value[i] < 32u ? ' ' : value[i];
    out[length] = '\0';
}

PageCaptions *page_captions_collect(BrowserEngine *engine, int64_t handle)
{
    NavigationSession *nav = browser_engine_navigation(engine);
    if (!nav || !nav->page.loaded || handle < 0 || handle > LONG_MAX)
        return NULL;
    /* With scripting off only native activation can open a video. Never
       search by URL: two elements can play one file with different tracks. */
    lxb_dom_node_t *video = handle
        ? script_runtime_node_handle_resolve(nav->page.runtime, (long)handle)
        : nav->page.runtime ? NULL
        : controller_focused_node(browser_engine_controller_view(engine));
    const char *url = navigation_active_document_url(nav);
    if (!video || !url || !document_element_name_is(video, "video")) return NULL;
    PocDocument *document = &nav->page.document;
    PageCaptions *captions = NULL;
    char base[NAVIGATION_URL_LIMIT];
    unsigned scanned = 0;
    for (lxb_dom_node_t *node = video->first_child; node && scanned++ < 128u;
         node = node->next) {
        if (!document_element_name_is(node, "track")) continue;
        size_t length = 0;
        const char *kind = document_attribute(node, "kind", &length);
        if (kind && length
            && !(length == 8u && !strncasecmp(kind, "captions", 8u))
            && !(length == 9u && !strncasecmp(kind, "subtitles", 9u)))
            continue;
        const char *src = document_attribute(node, "src", &length);
        char reference[MEDIA_CAPTION_URL_CAPACITY];
        if (!src || !length || length >= sizeof(reference)) continue;
        if (!captions) {
            if (!document_base_url(document, url, base, sizeof(base))) return NULL;
            Budget *budget = browser_engine_budget(engine);
            captions = budget_calloc_category(budget, BUDGET_CATEGORY_SESSION,
                                               1u, sizeof(*captions));
            if (!captions) return NULL;
            captions->budget = budget;
            captions->selected = -1;
            TilefinchCorsSettings settings = document_cors_settings(video);
            bool cors = settings != TILEFINCH_CORS_SETTINGS_NONE;
            captions->mode = cors ? TILEFINCH_REQUEST_MODE_CORS
                                  : TILEFINCH_REQUEST_MODE_SAME_ORIGIN;
            captions->credentials =
                tilefinch_cors_settings_credentials(settings, cors);
        }
        memcpy(reference, src, length);
        reference[length] = '\0';
        size_t i = captions->count;
        char *target = captions->urls[i];
        if (!fetch_resolve_url(base, reference, target, sizeof(captions->urls[i]))
            || (strncmp(target, "https://", 8) && strncmp(target, "http://", 7))
            || (captions->mode == TILEFINCH_REQUEST_MODE_SAME_ORIGIN
                && !tilefinch_url_same_origin(url, target))
            || !tilefinch_csp_allows_request(&document->content_security_policy,
                                             TILEFINCH_DESTINATION_MEDIA, target))
            continue;
        MediaTrack *track = &captions->tracks[i];
        snprintf(track->id, sizeof(track->id), "vtt-%u", (unsigned)i + 1u);
        track_label(node, "label", track->label, sizeof(track->label));
        track_label(node, "srclang", track->language, sizeof(track->language));
        if (!*track->label && !*track->language)
            snprintf(track->label, sizeof(track->label), "#%u", (unsigned)i + 1u);
        track->authored_default = document_attribute(node, "default", &length) != NULL;
        if (track->authored_default && captions->selected < 0)
            captions->selected = (int8_t)i;
        if (++captions->count == MEDIA_TRACK_LIMIT) break;
    }
    if (captions && !captions->count) {
        page_captions_destroy(captions);
        return NULL;
    }
    return captions;
}

bool page_captions_match(const PageCaptions *a, const PageCaptions *b)
{
    if (!a || !b) return a == b;
    if (a->count != b->count || a->mode != b->mode
        || a->credentials != b->credentials) return false;
    for (size_t i = 0; i < a->count; i++) {
        if (strcmp(a->urls[i], b->urls[i])
            || strcmp(a->tracks[i].label, b->tracks[i].label)
            || strcmp(a->tracks[i].language, b->tracks[i].language)
            || a->tracks[i].authored_default != b->tracks[i].authored_default)
            return false;
    }
    return true;
}

void page_captions_publish(const PageCaptions *captions, MediaCaptionSelection *out,
                           char selected_id[MEDIA_TRACK_ID_CAPACITY])
{
    out->count = captions ? captions->count : 0;
    out->selected = captions ? captions->selected : -1;
    selected_id[0] = out->url[0] = '\0';
    if (!captions) return;
    memcpy(out->tracks, captions->tracks,
           captions->count * sizeof(captions->tracks[0]));
    int i = captions->selected;
    if (i < 0) return;
    memcpy(selected_id, captions->tracks[i].id, sizeof(captions->tracks[i].id));
    memcpy(out->url, captions->urls[i], sizeof(out->url));
}

bool page_captions_select(PageCaptions *captions, int index)
{
    if (!captions || index < -1 || index >= captions->count) return false;
    captions->selected = (int8_t)index;
    return true;
}

static bool caption_headers(void *opaque, const FetchResult *result)
{
    (void)opaque;
    return result->status_code == 200;
}

static bool caption_bytes(void *opaque, const unsigned char *bytes, size_t length)
{
    PageCaptions *captions = opaque;
    if (!webvtt_builder_feed(captions->builder, bytes, length))
        return false;
    captions->received += length;
    return true;
}

void page_captions_cancel(PageCaptions *captions)
{
    if (!captions) return;
    fetch_scheduler_destroy(captions->scheduler);
    captions->scheduler = NULL;
    captions->request = 0;
    captions->builder = NULL;
}

void page_captions_destroy(PageCaptions *captions)
{
    if (!captions) return;
    page_captions_cancel(captions);
    budget_free(captions->budget, captions);
}

uint64_t page_captions_start(PageCaptions *captions, BrowserSession *session,
    const char *document_url, const TilefinchContentSecurityPolicy *policy,
    WebVttBuilder *builder)
{
    if (!captions || captions->selected < 0 || captions->request || !builder)
        return 0;
    const char *url = captions->urls[captions->selected];
    TilefinchRequestContext context = {
        .target_url = url, .initiator_url = document_url,
        .top_level_url = document_url, .method = "GET",
        .mode = captions->mode, .credentials = captions->credentials,
        .destination = TILEFINCH_DESTINATION_MEDIA
    };
    FetchRequest transport = {
        .accept = "text/vtt", .user_agent = TILEFINCH_BROWSER_USER_AGENT,
        .connect_timeout_ms = 10000
    };
    FetchPreparedPageRequest *prepared = budget_malloc_category(
        captions->budget, BUDGET_CATEGORY_NAVIGATION, sizeof(*prepared));
    if (!prepared) return 0;
    if (fetch_prepare_page_request_context(
            &context, document_url, "no-referrer", session, policy,
            session ? session->content_blocker : NULL, &transport, prepared, NULL)) {
        captions->scheduler = fetch_scheduler_create(
            captions->budget, 1, WEBVTT_WIRE_LIMIT);
        /* Use ordinary worker slots, not descriptors reserved for playback. */
        if (captions->scheduler
#ifdef __PSP__
            && (fetch_trace_replay_active()
                || fetch_scheduler_enable_background_transport(captions->scheduler, true))
#endif
        ) {
            captions->builder = builder;
            captions->received = 0;
            const FetchStreamOptions stream = {
                .on_headers = caption_headers, .on_body = caption_bytes,
                .opaque = captions
            };
            captions->request = fetch_scheduler_enqueue_stream(
                captions->scheduler, url, fetch_prepared_page_request(prepared),
                WEBVTT_WIRE_LIMIT, 20000, &stream);
        }
    }
    budget_free(captions->budget, prepared);
    if (!captions->request) page_captions_cancel(captions);
    return captions->request;
}

/* Keep the response metadata frame off the stack during the pump and
   allocate it only once at completion, never once per parsed KiB. */
static __attribute__((noinline)) bool caption_result(PageCaptions *captions)
{
    FetchResult result;
    FetchStreamMetrics metrics;
    bool success = false;
    if (!fetch_scheduler_take_stream(captions->scheduler, captions->request,
                                     &success, &metrics, &result)) return false;
    fetch_result_destroy(&result);
    return success;
}

bool page_captions_pump(PageCaptions *captions, size_t quota,
                        size_t *received, bool *success)
{
    *success = false;
    if (!captions || !captions->request) return true;
    FetchPumpQuota limit = {.maximum_body_callbacks = 1, .maximum_body_bytes = quota};
    fetch_scheduler_pump_bounded(captions->scheduler, 1, 0, &limit, NULL);
    *received = captions->received;
    if (fetch_scheduler_request_complete(captions->scheduler, captions->request)) {
        *success = caption_result(captions);
    } else if (webvtt_builder_full(captions->builder)) {
        /* Only admitted bytes reach the parser; stop at the window limit. */
        *success = true;
    } else {
        return false;
    }
    page_captions_cancel(captions);
    return true;
}

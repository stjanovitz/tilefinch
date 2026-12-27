#include "tilefinch/budget.h"
#include "tilefinch/content_blocker.h"
#include "tilefinch/document.h"
#include "tilefinch/fetch.h"
#include "tilefinch/platform.h"
#include "tilefinch/resources.h"
#include "tilefinch/resource_integrity.h"
#include "tilefinch/style.h"
#include "tilefinch/user_agent.h"
#include "../src/style_internal.h"
#include "../src/resources_internal.h"

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#ifndef TILEFINCH_TEST_SOURCE_DIR
#define TILEFINCH_TEST_SOURCE_DIR "."
#endif

#define MIB (1024u * 1024u)

static lxb_dom_node_t *find_element_id(
    lxb_dom_node_t *node, const char *wanted)
{
    for (; node != NULL; node = node->next) {
        size_t length = 0;
        const char *id = document_attribute(node, "id", &length);
        if (id != NULL && length == strlen(wanted)
            && memcmp(id, wanted, length) == 0) return node;
        lxb_dom_node_t *nested = find_element_id(node->first_child, wanted);
        if (nested != NULL) return nested;
    }
    return NULL;
}

static lxb_dom_node_t *find_element_href(
    lxb_dom_node_t *node, const char *wanted)
{
    for (; node != NULL; node = node->next) {
        size_t length = 0;
        const char *href = document_attribute(node, "href", &length);
        if (href != NULL && length == strlen(wanted)
            && memcmp(href, wanted, length) == 0) return node;
        lxb_dom_node_t *nested = find_element_href(node->first_child, wanted);
        if (nested != NULL) return nested;
    }
    return NULL;
}

static bool begin_layout_css_replay(void)
{
    char error[256] = {0};
    return fetch_trace_replay_begin(
        TILEFINCH_TEST_SOURCE_DIR "/fixtures/http-section-external-layout",
        error, sizeof(error));
}

static bool test_nonmatching_media_settles_without_applying(void)
{
    static const char html[] =
        "<!doctype html><link rel=stylesheet "
        "media='screen and (min-width: 768px)' "
        "href='https://fixture.test/layout.css'>"
        "<body class=external-flex>media</body>";
    Budget budget;
    budget_init(&budget, 8u * MIB);
    bool installed = budget_install_lexbor(&budget);
    PocDocument document = {0};
    Stylesheet stylesheet = {0};
    StylesheetDocumentResources resources = {0};
    ExternalStylesheetStats stats = {0};
    bool replaying = false;
    bool ok = installed
        && document_parse(&document, &budget, html, sizeof(html) - 1u, 17)
        && stylesheet_build(&stylesheet, &budget, &document, 480);
    size_t rules_before = stylesheet.count;
    if (ok) {
        replaying = begin_layout_css_replay();
        ok = replaying && stylesheets_load_external_tracked(
            &document, &stylesheet, &budget, "https://fixture.test/page",
            4, 4096, 4096, 1000, NULL, NULL, &resources, &stats);
    }
    ok = ok && stats.discovered == 1 && stats.attempted == 1
        && stats.loaded == 1 && stats.failed == 0
        && stats.skipped_media == 1 && stats.rules_added == 0
        && stylesheet.count == rules_before && resources.count == 1
        && resources.items[0].state == STYLESHEET_DOCUMENT_RESOURCE_LOADED
        && resources.items[0].body != NULL
        && stylesheet_document_resources_link_state(
               &resources, "https://fixture.test/page",
               "https://fixture.test/layout.css",
               strlen("https://fixture.test/layout.css"))
               == STYLESHEET_DOCUMENT_RESOURCE_LOADED;
    if (replaying) fetch_trace_end();
    stylesheet_document_resources_destroy(&resources);
    stylesheet_destroy(&stylesheet);
    document_destroy(&document);
    bool clean = budget.current == 0;
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

static bool test_integrity_mismatch_rejects_stylesheet(void)
{
    static const char html[] =
        "<!doctype html><link rel=stylesheet "
        "integrity='sha256-AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA=' "
        "href='https://fixture.test/layout.css'>"
        "<body class=external-flex>integrity</body>";
    Budget budget;
    budget_init(&budget, 8u * MIB);
    bool installed = budget_install_lexbor(&budget);
    PocDocument document = {0};
    Stylesheet stylesheet = {0};
    StylesheetDocumentResources resources = {0};
    ExternalStylesheetStats stats = {0};
    bool replaying = false;
    bool ok = installed
        && document_parse(&document, &budget, html, sizeof(html) - 1u, 17)
        && stylesheet_build(&stylesheet, &budget, &document, 480);
    size_t rules_before = stylesheet.count;
    if (ok) {
        replaying = begin_layout_css_replay();
        ok = replaying && stylesheets_load_external_tracked(
            &document, &stylesheet, &budget, "https://fixture.test/page",
            4, 4096, 4096, 1000, NULL, NULL, &resources, &stats);
    }
    ok = ok && stats.discovered == 1 && stats.attempted == 1
        && stats.loaded == 0 && stats.failed == 1
        && stylesheet.count == rules_before;
    if (replaying) fetch_trace_end();
    stylesheet_document_resources_destroy(&resources);
    stylesheet_destroy(&stylesheet);
    document_destroy(&document);
    bool clean = budget.current == 0;
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

static bool test_integrity_is_scoped_to_each_link_element(void);

static bool test_matching_duplicate_promotes_queued_response(void)
{
    static const char html[] =
        "<!doctype html>"
        "<link rel=stylesheet media='(min-width: 768px)' "
        "href='https://fixture.test/layout.css'>"
        "<link rel=stylesheet media=screen "
        "href='https://fixture.test/layout.css'>"
        "<body class=external-flex>promoted</body>";
    Budget budget;
    budget_init(&budget, 8u * MIB);
    bool installed = budget_install_lexbor(&budget);
    PocDocument document = {0};
    Stylesheet stylesheet = {0};
    StylesheetDocumentResources resources = {0};
    ExternalStylesheetStats stats = {0};
    bool replaying = false;
    bool ok = installed
        && document_parse(&document, &budget, html, sizeof(html) - 1u, 17)
        && stylesheet_build(&stylesheet, &budget, &document, 480);
    size_t rules_before = stylesheet.count;
    if (ok) {
        replaying = begin_layout_css_replay();
        ok = replaying && stylesheets_load_external_tracked(
            &document, &stylesheet, &budget, "https://fixture.test/page",
            4, 4096, 4096, 1000, NULL, NULL, &resources, &stats);
    }
    ok = ok && stats.discovered == 2 && stats.attempted == 1
        && stats.loaded == 1 && stats.failed == 0
        && stats.skipped_media == 1 && stats.duplicate == 1
        && stats.rules_added == 1 && stylesheet.count == rules_before + 1
        && resources.count == 1
        && resources.items[0].state == STYLESHEET_DOCUMENT_RESOURCE_LOADED;
    if (replaying) fetch_trace_end();
    stylesheet_document_resources_destroy(&resources);
    stylesheet_destroy(&stylesheet);
    document_destroy(&document);
    bool clean = budget.current == 0;
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

static bool test_inactive_declared_themes_do_not_consume_quota(void)
{
    static const char html[] =
        "<!doctype html><html data-color-mode=dark data-dark-theme=dark "
        "data-color-mode=light data-light-theme=light data-dark-theme=dark>"
        "<head>"
        "<link rel=stylesheet href='https://fixture.test/light.css'>"
        "<link rel=stylesheet href='https://fixture.test/layout.css'>"
        "<link rel=stylesheet data-color-theme=light "
        "data-href='https://fixture.test/light.css'>"
        "<link rel=stylesheet data-color-theme=dark "
        "data-href='https://fixture.test/layout.css'>"
        "</head><body id=probe class=external-flex>theme</body></html>";
    Budget budget;
    budget_init(&budget, 8u * MIB);
    bool installed = budget_install_lexbor(&budget);
    PocDocument document = {0};
    Stylesheet stylesheet = {0};
    StylesheetDocumentResources resources = {0};
    ExternalStylesheetStats stats = {0};
    bool replaying = false;
    bool ok = installed
        && document_parse(&document, &budget, html, sizeof(html) - 1u, 17)
        && stylesheet_build(&stylesheet, &budget, &document, 480);
    if (ok) {
        replaying = begin_layout_css_replay();
        ok = replaying && stylesheets_load_external_tracked(
            &document, &stylesheet, &budget, "https://fixture.test/page",
            1, 4096, 4096, 1000, NULL, NULL, &resources, &stats);
    }
    lxb_dom_node_t *probe = ok ? find_element_id(
        lxb_dom_interface_node(document.html), "probe") : NULL;
    ComputedStyle style = probe == NULL ? (ComputedStyle) {0}
        : style_for_node(&stylesheet, probe, NULL);
    ok = ok && stats.discovered == 4 && stats.attempted == 1
        && stats.loaded == 1 && stats.failed == 0
        && stats.skipped_alternate_theme == 3
        && style.display == DISPLAY_FLEX
        && resources.alternate_theme_selection_valid
        && resources.alternate_theme_count == 2;
    /* Parser checkpoints append only the new source-order nodes and cannot
       rescan the earlier registry. The page-lifetime decision must still
       suppress an inactive href before it consumes a fetch/quota slot. */
    ExternalStylesheetStats suffix_stats = {0};
    lxb_dom_node_t *inactive = ok ? find_element_href(
        lxb_dom_interface_node(document.html),
        "https://fixture.test/light.css") : NULL;
    FetchScheduler *scheduler = ok
        ? fetch_scheduler_create(&budget, 1, 4096) : NULL;
    lxb_dom_node_t *suffix[1] = {inactive};
    ok = ok && inactive != NULL && scheduler != NULL
        && stylesheets_append_ordered_suffix_with_context(
               &stylesheet, &budget, suffix, 1,
               "https://fixture.test/page", "https://fixture.test/page",
               "", &document.content_security_policy, 1, 4096, 4096, 1000,
               scheduler, NULL, &resources, &suffix_stats)
        && suffix_stats.discovered == 1
        && suffix_stats.attempted == 0
        && suffix_stats.skipped_alternate_theme == 1;
    fetch_scheduler_destroy(scheduler);
    if (replaying) fetch_trace_end();
    stylesheet_document_resources_destroy(&resources);
    stylesheet_destroy(&stylesheet);
    document_destroy(&document);
    bool clean = budget.current == 0;
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

static bool write_http_error_replay(char *directory, size_t capacity)
{
    static const char body[] = "body{color:red}";
    if (snprintf(directory, capacity,
                 "/tmp/tilefinch-stylesheet-http-%ld", (long) getpid())
            < 0
        || mkdir(directory, 0700) != 0) return false;
    char body_path[512];
    char meta_path[512];
    char clock_path[512];
    if (snprintf(body_path, sizeof(body_path), "%s/0000.body", directory)
            < 0
        || snprintf(meta_path, sizeof(meta_path), "%s/0000.meta", directory)
            < 0
        || snprintf(clock_path, sizeof(clock_path), "%s/trace.meta", directory)
            < 0) return false;
    FILE *body_file = fopen(body_path, "wb");
    bool ok = false;
    if (body_file != NULL) {
        bool wrote = fwrite(body, 1, sizeof(body) - 1u, body_file)
                     == sizeof(body) - 1u;
        bool closed = fclose(body_file) == 0;
        ok = wrote && closed;
    }
    FILE *meta = ok ? fopen(meta_path, "wb") : NULL;
    if (meta == NULL) return false;
    bool meta_written = fprintf(
        meta,
        "psp-http-trace=3\n"
        "method=GET\n"
        "url=https://fixture.test/missing.css\n"
        "success=1\n"
        "async-delay-pumps=1\n"
        "external-cancel=0\n"
        "transport-timeout=0\n"
        "error=\n"
        "request-body-length=0\n"
        "request-body-hash=cbf29ce484222325\n"
        "request-send-client-hints=0\n"
        "request-send-low-client-hints=0\n"
        "request-sec-fetch-user=0\n"
        "request-upgrade-insecure=0\n"
        "status=404\n"
        "length=%zu\n"
        "effective-url=https://fixture.test/missing.css\n"
        "content-type=text/css\n"
        "etag=\nlast-modified=\ncf-mitigated=\naccept-ch=\ncritical-ch=\n"
        "server=fixture\ncf-ray=\n"
        "response-header-count=1\nset-cookie-count=0\n"
        "response-header-0=content-type: text/css\n",
        sizeof(body) - 1u) > 0;
    bool meta_closed = fclose(meta) == 0;
    ok = meta_written && meta_closed;
    if (!ok) return false;
    FILE *clock = fopen(clock_path, "wb");
    if (clock == NULL) return false;
    bool clock_written = fprintf(
        clock, "psp-http-trace-clock=1\norigin-ms=1000\n") > 0;
    bool clock_closed = fclose(clock) == 0;
    return clock_written && clock_closed;
}

static void remove_http_error_replay(const char *directory)
{
    char path[512];
    const char *files[] = {"0000.body", "0000.meta", "trace.meta"};
    for (size_t i = 0; i < sizeof(files) / sizeof(files[0]); i++) {
        if (snprintf(path, sizeof(path), "%s/%s", directory, files[i]) > 0) {
            (void) unlink(path);
        }
    }
    (void) rmdir(directory);
}

typedef struct {
    const char *url;
    const char *body;
    const char *effective_url;
    const char *content_type;
    const char *request_accept;
    const char *request_sec_fetch_dest;
    const char *request_sec_fetch_mode;
    const char *request_referer;
    const char *request_origin;
    const char *request_sec_fetch_site;
    const char *request_credential_origin;
    const char *request_initiator_url;
    const char *request_referrer_source;
    const char *request_referrer_policy;
    const char *request_if_none_match;
    const char *request_if_modified_since;
    const char *response_referrer_policy;
    const char *response_cache_control;
    size_t request_cookie_bytes;
    long status;
    bool request_send_low_client_hints;
    bool request_enforce_cors;
    /* Non-NULL records a failed transfer (success=0) with this error, the
       way a capture records a response that stopped at its byte cap. */
    const char *error;
    /* Scheduler pumps the replayed response waits before completing. */
    unsigned async_delay_pumps;
    /* The capture saw the request cancelled by its caller. */
    bool external_cancel;
} StylesheetReplayRecord;

static uint64_t stylesheet_replay_body_hash(const char *data, size_t length)
{
    uint64_t value = UINT64_C(14695981039346656037);
    for (size_t i = 0; i < length; i++) {
        value ^= (unsigned char) data[i];
        value *= UINT64_C(1099511628211);
    }
    return value;
}

static bool write_stylesheet_replay_record(
    FILE *meta, const StylesheetReplayRecord *record, size_t length)
{
    if (meta == NULL || record == NULL || record->url == NULL
        || record->body == NULL || record->effective_url == NULL
        || record->request_sec_fetch_site == NULL
        || record->request_credential_origin == NULL
        || record->request_initiator_url == NULL
        || record->request_referrer_source == NULL
        || record->request_referrer_policy == NULL) return false;
    const char *content_type = record->content_type == NULL
        ? "text/css" : record->content_type;
    const char *request_accept = record->request_accept == NULL
        ? "text/css,*/*;q=0.1" : record->request_accept;
    const char *request_destination = record->request_sec_fetch_dest == NULL
        ? "style" : record->request_sec_fetch_dest;
    const char *request_mode = record->request_sec_fetch_mode == NULL
        ? "no-cors" : record->request_sec_fetch_mode;
    size_t header_count = 1u
        + (record->response_referrer_policy == NULL ? 0u : 1u)
        + (record->response_cache_control == NULL ? 0u : 1u);
    bool ok = fprintf(
        meta,
        "psp-http-trace=10\n"
        "cookie-values=redacted\n"
        "method=GET\nurl=%s\nlogical-request-url=%s\nsuccess=%d\n"
        "async-delay-pumps=%u\nexternal-cancel=%d\n"
        "transport-timeout=0\nredirect-origin-tainted=0\nerror=%s\n"
        "request-body-length=0\n"
        "request-body-hash=cbf29ce484222325\n"
        "request-content-type=\n"
        "request-cookie-bytes=%zu\nrequest-has-cf-clearance=0\n"
        "request-extra-header-bytes=0\nrequest-extra-header-shape=\n"
        "request-allow-http-errors=0\nrequest-enforce-cors=%d\n"
        "request-redirect-same-origin-only=0\n"
        "request-cors-cached-response-validated=0\n"
        "request-if-none-match=%s\nrequest-if-modified-since=%s\n"
        "request-referer=%s\nrequest-origin=%s\n"
        "request-accept=%s\n"
        "request-sec-fetch-dest=%s\n"
        "request-sec-fetch-mode=%s\n"
        "request-sec-fetch-site=%s\n"
        "request-send-client-hints=0\nrequest-client-hint-tokens=\n"
        "request-client-hint-origin=\n"
        "request-send-low-client-hints=%d\n"
        "request-sec-fetch-user=0\nrequest-upgrade-insecure=0\n"
        "request-user-agent=" TILEFINCH_BROWSER_USER_AGENT "\n"
        "request-diagnostic-mobile-safari=0\nrequest-credentials=0\n"
        "request-credential-origin=%s\nrequest-initiator-url=%s\n"
        "request-referrer-source=%s\nrequest-referrer-policy=%s\n"
        "status=%ld\nlength=%zu\nresponse-body-hash=%016llx\n"
        "effective-url=%s\ncontent-type=%s\netag=\n"
        "last-modified=\ncf-mitigated=\naccept-ch=\ncritical-ch=\n"
        "server=fixture\ncf-ray=\n"
        "response-referrer-policy-metadata-valid=1\n"
        "response-referrer-policy-present=%d\n"
        "response-referrer-policy=%s\n"
        "response-security-headers-truncated=0\n"
        "response-header-count=%zu\n"
        "set-cookie-count=0\nresponse-header-0=content-type: %s\n",
        record->url, record->url,
        record->error == NULL ? 1 : 0,
        record->async_delay_pumps, record->external_cancel ? 1 : 0,
        record->error == NULL ? "" : record->error,
        record->request_cookie_bytes,
        record->request_enforce_cors ? 1 : 0,
        record->request_if_none_match == NULL
            ? "" : record->request_if_none_match,
        record->request_if_modified_since == NULL
            ? "" : record->request_if_modified_since,
        record->request_referer == NULL ? "" : record->request_referer,
        record->request_origin == NULL ? "" : record->request_origin,
        request_accept, request_destination, request_mode,
        record->request_sec_fetch_site,
        record->request_send_low_client_hints ? 1 : 0,
        record->request_credential_origin,
        record->request_initiator_url,
        record->request_referrer_source,
        record->request_referrer_policy,
        record->status, length,
        (unsigned long long) stylesheet_replay_body_hash(
            record->body, length),
        record->effective_url, content_type,
        record->response_referrer_policy == NULL ? 0 : 1,
        record->response_referrer_policy == NULL
            ? "" : record->response_referrer_policy,
        header_count,
        content_type) > 0;
    size_t header_index = 1;
    if (ok && record->response_referrer_policy != NULL) {
        ok = fprintf(meta, "response-header-%zu=referrer-policy: %s\n",
                     header_index++,
                     record->response_referrer_policy) > 0;
    }
    if (ok && record->response_cache_control != NULL) {
        ok = fprintf(meta, "response-header-%zu=cache-control: %s\n",
                     header_index, record->response_cache_control) > 0;
    }
    return ok;
}

static bool write_stylesheet_replay(
    char directory[128], const StylesheetReplayRecord *records, size_t count)
{
    snprintf(directory, 128, "%s", "/tmp/tilefinch-stylesheet-XXXXXX");
    if (records == NULL || count == 0 || mkdtemp(directory) == NULL) {
        return false;
    }
    bool ok = true;
    for (size_t i = 0; ok && i < count; i++) {
        char body_path[192], meta_path[192];
        ok = snprintf(body_path, sizeof(body_path), "%s/%04zu.body",
                      directory, i) > 0
            && snprintf(meta_path, sizeof(meta_path), "%s/%04zu.meta",
                        directory, i) > 0;
        size_t length = strlen(records[i].body);
        FILE *body = ok ? fopen(body_path, "wb") : NULL;
        bool body_written = body != NULL
            && fwrite(records[i].body, 1, length, body) == length;
        bool body_closed = body != NULL && fclose(body) == 0;
        if (!body_written || !body_closed) {
            ok = false;
            break;
        }
        FILE *meta = fopen(meta_path, "wb");
        if (meta == NULL) {
            ok = false;
            break;
        }
        bool written = write_stylesheet_replay_record(
            meta, &records[i], length);
        ok = fclose(meta) == 0 && written;
    }
    char clock_path[192];
    if (ok && snprintf(clock_path, sizeof(clock_path), "%s/trace.meta",
                       directory) > 0) {
        FILE *clock = fopen(clock_path, "wb");
        ok = clock != NULL
            && fprintf(clock,
                       "psp-http-trace-clock=1\norigin-ms=1000\n") > 0
            && fclose(clock) == 0;
    } else {
        ok = false;
    }
    return ok;
}

static void remove_stylesheet_replay(const char *directory, size_t count)
{
    char path[192];
    for (size_t i = 0; i < count; i++) {
        if (snprintf(path, sizeof(path), "%s/%04zu.body", directory, i)
                > 0) (void) unlink(path);
        if (snprintf(path, sizeof(path), "%s/%04zu.meta", directory, i)
                > 0) (void) unlink(path);
    }
    if (snprintf(path, sizeof(path), "%s/trace.meta", directory) > 0) {
        (void) unlink(path);
    }
    (void) rmdir(directory);
}

#define MOTION_ORIGIN_BODY \
    "<p id=protected-selector>a<p id=imported-selector>b"
static bool motion_origin_animates(PocDocument *document, Stylesheet *sheet)
{
    lxb_dom_node_t *root = lxb_dom_interface_node(document->html);
    lxb_dom_node_t *own = find_element_id(root, "protected-selector");
    lxb_dom_node_t *imported = find_element_id(root, "imported-selector");
    return sheet->has_motion_keyframes && own != NULL && imported != NULL
        && style_for_node(sheet, own, NULL).opacity == 128
        && style_for_node(sheet, imported, NULL).opacity == 128;
}

/* A sheet the page may not read animates it like any other. */
static bool test_motion_origin_case(bool cross_origin)
{
    static const char document_url[] = "https://document.example/page";
    const char *sheet_url = cross_origin
        ? "https://assets.example/motion.css"
        : "https://document.example/motion.css";
    const char *import_url = cross_origin
        ? "https://assets.example/imported.css"
        : "https://document.example/imported.css";
    const char *html = cross_origin
        ? "<!doctype html><link rel=stylesheet href=https://assets.example/motion.css>"
          MOTION_ORIGIN_BODY
        : "<!doctype html><link rel=stylesheet href=https://document.example/motion.css>"
          MOTION_ORIGIN_BODY;
    const StylesheetReplayRecord replay[] = {
        {
            .url = sheet_url,
            .body = "@import 'imported.css';"
                    "@keyframes hidden-motion{from{opacity:0}to{opacity:.5}}"
                    "#protected-selector{animation:hidden-motion .2s;color:#123456}",
            .effective_url = sheet_url,
            .request_sec_fetch_site = cross_origin ? "cross-site" : "same-origin",
            .request_credential_origin = document_url,
            .request_initiator_url = document_url,
            .request_referrer_source = document_url,
            .request_referrer_policy = "no-referrer",
            .response_referrer_policy = "no-referrer",
            .status = 200
        },
        {
            .url = import_url,
            .body = "@keyframes imported-motion{from{opacity:0}to{opacity:.5}}"
                    "#imported-selector{animation:imported-motion .2s}",
            .effective_url = import_url,
            .request_sec_fetch_site = cross_origin ? "cross-site" : "same-origin",
            .request_credential_origin = document_url,
            .request_initiator_url = document_url,
            .request_referrer_source = sheet_url,
            .request_referrer_policy = "no-referrer",
            .status = 200
        }
    };
    char directory[128] = {0};
    bool written = write_stylesheet_replay(directory, replay, 2);
    Budget budget;
    budget_init(&budget, 8u * MIB);
    bool installed = budget_install_lexbor(&budget);
    PocDocument document = {0};
    Stylesheet sheet = {0};
    StylesheetDocumentResources resources = {0};
    ExternalStylesheetStats stats = {0};
    bool replaying = false;
    bool ok = written && installed
        && document_parse(&document, &budget, html, strlen(html), 17)
        && stylesheet_build(&sheet, &budget, &document, 480);
    if (ok) {
        char error[256] = {0};
        replaying = fetch_trace_replay_begin(directory, error, sizeof(error));
        ok = replaying && stylesheets_load_external_tracked_with_context(
            &document, &sheet, &budget, document_url, document_url,
            "no-referrer", 4, 4096, 4096, 1000, NULL, NULL,
            &resources, &stats);
    }
    ok = ok && stats.loaded == 2 && stats.imports_loaded == 1
        && motion_origin_animates(&document, &sheet);
    if (!ok) fprintf(stderr,
        "motion origin cross=%d loaded=%zu failed=%zu keyframes=%d\n",
        cross_origin, stats.loaded, stats.failed,
        sheet.has_motion_keyframes);
    if (replaying) fetch_trace_end();
    stylesheet_destroy(&sheet);
    memset(&stats, 0, sizeof(stats));
    if (ok) {
        ok = stylesheet_build(&sheet, &budget, &document, 480)
            && stylesheets_load_external_tracked_with_context(
                &document, &sheet, &budget, document_url, document_url,
                "no-referrer", 4, 4096, 4096, 1000, NULL, NULL,
                &resources, &stats)
            && stats.retained_body_hits == 2
            && stats.imports_loaded == 1
            && motion_origin_animates(&document, &sheet);
    }
    stylesheet_document_resources_destroy(&resources);
    stylesheet_destroy(&sheet);
    document_destroy(&document);
    bool clean = budget.current == 0;
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    if (written) remove_stylesheet_replay(directory, 2);
    return ok && clean;
}

/* A sheet served as another type is not applied, except from the page's own
   origin in quirks mode; an empty address asks for nothing. */
static bool test_sheet_type_and_empty_address_case(bool quirks)
{
    static const char document_url[] = "https://document.example/page";
    static const char sheet_url[] = "https://document.example/site.css";
    static const char standards_html[] =
        "<!doctype html><link rel=stylesheet href=''>"
        "<link rel=stylesheet href=site.css>";
    const char *html = quirks ? standards_html + 15 : standards_html;
    const StylesheetReplayRecord replay = {
        .url = sheet_url, .body = "#wrong-type{color:#123456}",
        .effective_url = sheet_url, .content_type = "text/html",
        .request_sec_fetch_site = "same-origin",
        .request_credential_origin = document_url,
        .request_initiator_url = document_url,
        .request_referrer_source = document_url,
        .request_referrer_policy = "no-referrer", .status = 200
    };
    char directory[128] = {0};
    bool written = write_stylesheet_replay(directory, &replay, 1);
    Budget budget;
    budget_init(&budget, 8u * MIB);
    bool installed = budget_install_lexbor(&budget);
    PocDocument document = {0};
    Stylesheet sheet = {0};
    StylesheetDocumentResources resources = {0};
    ExternalStylesheetStats stats = {0};
    bool replaying = false;
    bool ok = written && installed
        && document_parse(&document, &budget, html, strlen(html), 17)
        && stylesheet_build(&sheet, &budget, &document, 480);
    size_t rules = sheet.count;
    if (ok) {
        char error[256] = {0};
        replaying = fetch_trace_replay_begin(directory, error, sizeof(error));
        ok = replaying && stylesheets_load_external_tracked_with_context(
            &document, &sheet, &budget, document_url, document_url,
            "no-referrer", 4, 4096, 4096, 1000, NULL, NULL,
            &resources, &stats);
    }
    ok = ok && stats.attempted == 1 && stats.loaded == (quirks ? 1u : 0u)
        && sheet.count == rules + (quirks ? 1u : 0u);
    if (!ok) fprintf(stderr,
        "sheet type quirks=%d attempted=%zu loaded=%zu rules=%zu/%zu\n",
        quirks, stats.attempted, stats.loaded, rules, sheet.count);
    if (replaying) fetch_trace_end();
    stylesheet_document_resources_destroy(&resources);
    stylesheet_destroy(&sheet);
    document_destroy(&document);
    bool clean = budget.current == 0;
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    if (written) remove_stylesheet_replay(directory, 1);
    return ok && clean;
}

static bool test_sheet_type_and_empty_address(void)
{
    return test_sheet_type_and_empty_address_case(false)
        && test_sheet_type_and_empty_address_case(true);
}

static bool test_integrity_rechecks_cross_origin_redirect(void)
{
    static const char document_url[] = "https://document.example/page";
    static const char request_url[] = "https://document.example/site.css";
    static const char final_url[] = "https://cross-origin.example/site.css";
    static const char html[] =
        "<!doctype html><link rel=stylesheet "
        "href='https://document.example/site.css' "
        "integrity='sha256-FcQqt3aNlV7AZnGV4zkQRVeCeJOxbMPnQSx258L803E='>";
    static const StylesheetReplayRecord replay[] = {{
        .url = request_url, .body = "body{color:red}",
        .effective_url = final_url, .request_referer = document_url,
        .request_sec_fetch_site = "same-origin",
        .request_credential_origin = document_url,
        .request_initiator_url = document_url,
        .request_referrer_source = document_url,
        .request_referrer_policy = ""
    }};
    char replay_directory[128] = {0};
    bool replay_written = write_stylesheet_replay(
        replay_directory, replay, 1);
    Budget budget;
    budget_init(&budget, 8u * MIB);
    bool installed = budget_install_lexbor(&budget);
    PocDocument document = {0};
    Stylesheet stylesheet = {0};
    StylesheetDocumentResources resources = {0};
    ExternalStylesheetStats stats = {0};
    bool replaying = false;
    bool ok = replay_written && installed
        && document_parse(&document, &budget, html, sizeof(html) - 1u, 17)
        && stylesheet_build(&stylesheet, &budget, &document, 480);
    size_t rules_before = stylesheet.count;
    if (ok) {
        char error[256] = {0};
        replaying = fetch_trace_replay_begin(
            replay_directory, error, sizeof(error));
        ok = replaying && stylesheets_load_external_tracked(
            &document, &stylesheet, &budget, document_url,
            4, 4096, 4096, 1000, NULL, NULL, &resources, &stats);
    }
    ok = ok && stats.attempted == 1 && stats.loaded == 0
        && stats.failed == 1 && stylesheet.count == rules_before;
    if (replaying) fetch_trace_end();
    stylesheet_document_resources_destroy(&resources);
    stylesheet_destroy(&stylesheet);
    document_destroy(&document);
    bool clean = budget.current == 0;
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    if (replay_written) remove_stylesheet_replay(replay_directory, 1);
    return ok && clean;
}

static bool test_integrity_is_scoped_to_each_link_element(void)
{
    static const char url[] = "https://fixture.test/layout.css";
    static const char page[] = "https://fixture.test/page";
    static const char body[] = ".external-flex { display: flex; }\n";
    static const char html[] =
        "<!doctype html>"
        "<link rel=stylesheet href='https://fixture.test/layout.css' "
        "integrity='sha256-AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA='>"
        "<link rel=stylesheet href='https://fixture.test/layout.css' "
        "integrity='sha256-tRqapj4TB07ICTf060V3hrmSeXqDEIrl7pj6gge6rzY='>"
        "<body class=external-flex>element scoped integrity</body>";
    Budget budget;
    budget_init(&budget, 8u * MIB);
    bool installed = budget_install_lexbor(&budget);
    BrowserSession session = {0};
    PocDocument document = {0};
    Stylesheet stylesheet = {0};
    StylesheetDocumentResources resources = {0};
    ExternalStylesheetStats stats = {0};
    unsigned char *cached_copy = budget_malloc(&budget, sizeof(body) - 1u);
    if (cached_copy != NULL) {
        memcpy(cached_copy, body, sizeof(body) - 1u);
    }
    BrowserSharedBody *cached_body = browser_shared_body_take(
        &budget, cached_copy, sizeof(body) - 1u);
    if (cached_body == NULL) budget_free(&budget, cached_copy);
    TilefinchRequestContext cached_context = {
        .target_url = url,
        .initiator_url = page,
        .top_level_url = page,
        .method = "GET",
        .mode = TILEFINCH_REQUEST_MODE_NO_CORS,
        .credentials = TILEFINCH_CREDENTIALS_INCLUDE,
        .destination = TILEFINCH_DESTINATION_STYLE
    };
    TilefinchResourceGrant cached_grant = {
        .destination = TILEFINCH_DESTINATION_STYLE,
        .mode = TILEFINCH_REQUEST_MODE_NO_CORS,
        .credentials = TILEFINCH_CREDENTIALS_INCLUDE,
        .final_same_origin = true,
        .final_same_site = true,
        .cors_validated = true
    };
    bool ok = installed
        && browser_session_init(&session, &budget, 512u * 1024u)
        && cached_body != NULL
        && browser_session_cache_put_http_shared_resource(
               &session, url, cached_body, NULL, NULL, "text/css",
               "max-age=3600", NULL,
               tilefinch_platform_monotonic_time_ns(), &cached_context,
               &cached_grant)
        && browser_session_cache_set_resource_response_provenance(
               &session, url, &cached_context, url, "")
        && tilefinch_resource_integrity_verify(
               "sha256-tRqapj4TB07ICTf060V3hrmSeXqDEIrl7pj6gge6rzY=",
               strlen("sha256-tRqapj4TB07ICTf060V3hrmSeXqDEIrl7pj6gge6rzY="),
               (const uint8_t *) body, sizeof(body) - 1u)
               == TILEFINCH_INTEGRITY_MATCH
        && document_parse(&document, &budget, html, sizeof(html) - 1u, 17)
        && stylesheet_build(&stylesheet, &budget, &document, 480);
    browser_shared_body_release(cached_body);
    size_t rules_before = stylesheet.count;
    if (ok) ok = stylesheets_load_external_tracked_with_context(
        &document, &stylesheet, &budget, page, page, "", 4, 4096,
        4096, 1000, NULL, &session, &resources, &stats);
    if (!(ok && stats.discovered == 2 && stats.attempted == 2
          && stats.loaded == 1 && stats.failed == 1
          && stylesheet.count > rules_before)) {
        fprintf(stderr,
                "element SRI stats ok=%d discovered=%zu attempted=%zu "
                "loaded=%zu failed=%zu rules=%zu/%zu duplicate=%zu\n",
                ok, stats.discovered, stats.attempted, stats.loaded,
                stats.failed, stylesheet.count, rules_before,
                stats.duplicate);
    }
    ok = ok && stats.discovered == 2 && stats.attempted == 2
        && stats.loaded == 1 && stats.failed == 1
        && stylesheet.count > rules_before;
    stylesheet_document_resources_destroy(&resources);
    stylesheet_destroy(&stylesheet);
    document_destroy(&document);
    browser_session_destroy(&session);
    bool clean = budget.current == 0;
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

static const StylesheetDocumentResource *find_stylesheet_resource(
    const StylesheetDocumentResources *resources, const char *url)
{
    if (resources == NULL || url == NULL) return NULL;
    for (size_t i = 0; i < resources->count; i++) {
        if (resources->items[i].url != NULL
            && strcmp(resources->items[i].url, url) == 0) {
            return &resources->items[i];
        }
    }
    return NULL;
}

static bool test_initial_link_uses_document_context_and_attribute_policy(void)
{
    static const char html[] =
        "<!doctype html><link rel=stylesheet href='site.css' "
        "referrerpolicy='NO-REFERRER'><body>context</body>";
    static const char base_url[] = "https://assets.example/theme/";
    static const char document_url[] =
        "https://document.example/articles/page.html";
    static const char stylesheet_url[] =
        "https://assets.example/theme/site.css";
    static const StylesheetReplayRecord replay[] = {{
        .url = stylesheet_url,
        .body = "body{color:#123456}",
        .effective_url = stylesheet_url,
        .request_sec_fetch_site = "cross-site",
        .request_credential_origin = document_url,
        .request_initiator_url = document_url,
        .request_referrer_source = document_url,
        .request_referrer_policy = "no-referrer",
        .response_cache_control = "max-age=3600",
        .status = 200
    }};
    char replay_directory[128] = {0};
    bool replay_written = write_stylesheet_replay(
        replay_directory, replay, sizeof(replay) / sizeof(replay[0]));
    Budget budget;
    budget_init(&budget, 8u * MIB);
    bool installed = budget_install_lexbor(&budget);
    BrowserSession session = {0};
    PocDocument document = {0};
    Stylesheet stylesheet = {0};
    StylesheetDocumentResources resources = {0};
    ExternalStylesheetStats stats = {0};
    bool replaying = false;
    bool ok = replay_written && installed
        && browser_session_init(&session, &budget, 512u * 1024u)
        && document_parse(&document, &budget, html, sizeof(html) - 1u, 17)
        && stylesheet_build(&stylesheet, &budget, &document, 480);
    if (ok) {
        char error[256] = {0};
        replaying = fetch_trace_replay_begin(
            replay_directory, error, sizeof(error));
        ok = replaying && stylesheets_load_external_tracked_with_context(
            &document, &stylesheet, &budget, base_url, document_url,
            "unsafe-url", 4, 4096, 4096, 1000, NULL, &session,
            &resources, &stats);
    }
    const StylesheetDocumentResource *resource = find_stylesheet_resource(
        &resources, stylesheet_url);
    ok = ok && stats.attempted == 1 && stats.loaded == 1
        && stats.cache_hits == 0 && resource != NULL
        && resource->response_provenance_known
        && resource->response_referrer_policy[0] == '\0';
    if (replaying) fetch_trace_end();
    stylesheet_document_resources_destroy(&resources);
    stylesheet_destroy(&stylesheet);
    document_destroy(&document);
    browser_session_destroy(&session);
    bool clean = budget.current == 0;
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    if (replay_written) remove_stylesheet_replay(
        replay_directory, sizeof(replay) / sizeof(replay[0]));
    return ok && clean;
}

static bool test_author_rules_follow_document_input_order(void)
{
    static const char document_url[] =
        "https://document.example/article/page.html";
    static const char stylesheet_url[] =
        "https://document.example/article/middle.css";
    static const char html[] =
        "<!doctype html><style>.target{color:#110000}</style>"
        "<link rel=stylesheet href=middle.css>"
        "<style>.target{color:#003300}</style>"
        "<body><div id=target class=target>ordered</div></body>";
    static const StylesheetReplayRecord replay[] = {{
        .url = stylesheet_url,
        .body = ".target{color:#000022}",
        .effective_url = stylesheet_url,
        .request_referer = document_url,
        .request_sec_fetch_site = "same-origin",
        .request_credential_origin = document_url,
        .request_initiator_url = document_url,
        .request_referrer_source = document_url,
        .request_referrer_policy = "unsafe-url",
        .response_cache_control = "max-age=3600",
        .status = 200
    }};
    char replay_directory[128] = {0};
    bool replay_written = write_stylesheet_replay(
        replay_directory, replay, sizeof(replay) / sizeof(replay[0]));
    Budget budget;
    budget_init(&budget, 8u * MIB);
    bool installed = budget_install_lexbor(&budget);
    PocDocument document = {0};
    Stylesheet stylesheet = {0};
    StylesheetDocumentResources resources = {0};
    ExternalStylesheetStats stats = {0};
    bool replaying = false;
    bool ok = replay_written && installed
        && document_parse(&document, &budget, html, sizeof(html) - 1u, 17)
        && stylesheet_build(&stylesheet, &budget, &document, 480);
    if (ok) {
        char error[256] = {0};
        replaying = fetch_trace_replay_begin(
            replay_directory, error, sizeof(error));
        ok = replaying && stylesheets_load_external_tracked_with_context(
            &document, &stylesheet, &budget, document_url, document_url,
            "unsafe-url", 4, 4096, 4096, 1000, NULL, NULL,
            &resources, &stats);
    }
    lxb_dom_node_t *target = find_element_id(
        document.html == NULL ? NULL
            : lxb_dom_interface_node(document.html),
        "target");
    ComputedStyle computed = style_for_node(&stylesheet, target, NULL);
    ok = ok && target != NULL && stats.loaded == 1
        && stylesheet.count == 3 && computed.color == 0x003300;
    if (replaying) fetch_trace_end();
    stylesheet_document_resources_destroy(&resources);
    stylesheet_destroy(&stylesheet);
    document_destroy(&document);
    bool clean = budget.current == 0;
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    if (replay_written) remove_stylesheet_replay(
        replay_directory, sizeof(replay) / sizeof(replay[0]));
    return ok && clean;
}

static bool test_inline_import_precedes_its_local_rules(void)
{
    static const char document_url[] =
        "https://document.example/article/page.html";
    static const char imported_url[] =
        "https://document.example/article/imported.css";
    static const char html[] =
        "<!doctype html><style>"
        /* A stray at sign can precede the real, mixed-case import. */
        "/* Styles by editor@example.test. This preamble is long enough "
        "to exercise import discovery on a sheet with sparse at signs. "
        "The local rule should override the imported one. */"
        "@ImPoRt 'imported.css';"
        ".target{color:#003300}"
        "</style><body><div id=target class=target>ordered</div></body>";
    static const StylesheetReplayRecord replay[] = {{
        .url = imported_url,
        .body = ".target{color:#110000}",
        .effective_url = imported_url,
        .request_referer = document_url,
        .request_sec_fetch_site = "same-origin",
        .request_credential_origin = document_url,
        .request_initiator_url = document_url,
        .request_referrer_source = document_url,
        .request_referrer_policy = "unsafe-url",
        .response_cache_control = "max-age=3600",
        .status = 200
    }};
    char replay_directory[128] = {0};
    bool replay_written = write_stylesheet_replay(
        replay_directory, replay, sizeof(replay) / sizeof(replay[0]));
    Budget budget;
    budget_init(&budget, 8u * MIB);
    bool installed = budget_install_lexbor(&budget);
    PocDocument document = {0};
    Stylesheet stylesheet = {0};
    StylesheetDocumentResources resources = {0};
    ExternalStylesheetStats stats = {0};
    bool replaying = false;
    bool ok = replay_written && installed
        && document_parse(&document, &budget, html, sizeof(html) - 1u, 17)
        && stylesheet_build(&stylesheet, &budget, &document, 480);
    if (ok) {
        char error[256] = {0};
        replaying = fetch_trace_replay_begin(
            replay_directory, error, sizeof(error));
        ok = replaying && stylesheets_load_external_tracked_with_context(
            &document, &stylesheet, &budget, document_url, document_url,
            "unsafe-url", 4, 4096, 4096, 1000, NULL, NULL,
            &resources, &stats);
    }
    lxb_dom_node_t *target = find_element_id(
        document.html == NULL ? NULL
            : lxb_dom_interface_node(document.html),
        "target");
    ComputedStyle computed = style_for_node(&stylesheet, target, NULL);
    ok = ok && target != NULL && stats.discovered == 1
        && stats.attempted == 1 && stats.loaded == 1
        && stylesheet.count == 2 && computed.color == 0x003300;
    if (replaying) fetch_trace_end();
    stylesheet_document_resources_destroy(&resources);
    stylesheet_destroy(&stylesheet);
    document_destroy(&document);
    bool clean = budget.current == 0;
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    if (replay_written) remove_stylesheet_replay(
        replay_directory, sizeof(replay) / sizeof(replay[0]));
    return ok && clean;
}

static bool test_redirected_stylesheet_base_survives_retention(void)
{
    static const char html[] =
        "<!doctype html><link rel=stylesheet "
        "href='https://fixture.test/start.css'>"
        "<body class=target>redirect</body>";
    static const char document_url[] = "https://document.example/page";
    static const char final_url[] =
        "https://cdn.example/styles/final/site.css";
    static const char nested_url[] =
        "https://cdn.example/styles/final/nested.css";
    static const char root_css[] =
        "@import 'nested.css';"
        "@font-face{font-family:Redirected;"
        "src:url(../fonts/face.woff) format(woff)}"
        ".target{font-family:Redirected,serif}";
    static const StylesheetReplayRecord replay[] = {
        {
            .url = "https://fixture.test/start.css",
            .body = root_css,
            .effective_url = final_url,
            .request_referer = document_url,
            .request_sec_fetch_site = "cross-site",
            .request_credential_origin = document_url,
            .request_initiator_url = document_url,
            .request_referrer_source = document_url,
            .request_referrer_policy = "unsafe-url",
            .response_referrer_policy = "no-referrer",
            .response_cache_control = "max-age=3600",
            .status = 200
        },
        {
            .url = nested_url,
            .body = ".target{color:#123456}",
            .effective_url = nested_url,
            .request_sec_fetch_site = "cross-site",
            .request_credential_origin = document_url,
            .request_initiator_url = document_url,
            .request_referrer_source = final_url,
            .request_referrer_policy = "no-referrer",
            .response_cache_control = "max-age=3600",
            .status = 200
        }
    };
    char replay_directory[128] = {0};
    bool replay_written = write_stylesheet_replay(
        replay_directory, replay, sizeof(replay) / sizeof(replay[0]));
    Budget budget;
    budget_init(&budget, 8u * MIB);
    bool installed = budget_install_lexbor(&budget);
    BrowserSession session = {0};
    PocDocument document = {0};
    Stylesheet first = {0}, rebuilt = {0};
    StylesheetDocumentResources resources = {0};
    ExternalStylesheetStats stats = {0};
    bool replaying = false;
    bool ok = replay_written && installed
        && browser_session_init(&session, &budget, 512u * 1024u)
        && document_parse(&document, &budget, html, sizeof(html) - 1u, 17)
        && stylesheet_build(&first, &budget, &document, 480);
    if (ok) {
        char error[256] = {0};
        replaying = fetch_trace_replay_begin(
            replay_directory, error, sizeof(error));
        ok = replaying && stylesheets_load_external_tracked_with_context(
            &document, &first, &budget, document_url, document_url,
            "unsafe-url", 4, 4096, 4096, 1000, NULL, &session,
            &resources, &stats);
    }
    const StylesheetDocumentResource *root_resource = NULL;
    const StylesheetDocumentResource *nested_resource = NULL;
    for (size_t i = 0; i < resources.count; i++) {
        if (resources.items[i].url != NULL
            && strcmp(resources.items[i].url,
                      "https://fixture.test/start.css") == 0) {
            root_resource = &resources.items[i];
        }
        if (resources.items[i].url != NULL
            && strcmp(resources.items[i].url, nested_url) == 0) {
            nested_resource = &resources.items[i];
        }
    }
    StylesheetWebFontSource source = {0};
    TilefinchRequestContext root_cache_context = {
        .target_url = "https://fixture.test/start.css",
        .initiator_url = document_url,
        .top_level_url = document_url,
        .method = "GET",
        .mode = TILEFINCH_REQUEST_MODE_NO_CORS,
        .credentials = TILEFINCH_CREDENTIALS_INCLUDE,
        .destination = TILEFINCH_DESTINATION_STYLE
    };
    const BrowserCacheEntry *cached = NULL;
    BrowserCacheStatus root_cache_status = browser_session_cache_match_resource(
        &session, root_cache_context.target_url, &root_cache_context,
        tilefinch_platform_monotonic_time_ns(), &cached);
    ok = ok && resources.count == 2 && root_resource != NULL
        && root_resource->response_provenance_known
        && root_resource->response_url != NULL
        && strcmp(root_resource->response_url, final_url) == 0
        && strcmp(root_resource->response_referrer_policy,
                  "no-referrer") == 0
        && nested_resource != NULL
        && nested_resource->response_provenance_known
        && root_cache_status == BROWSER_CACHE_FRESH
        && cached != NULL && cached->response_url_known
        && cached->response_referrer_policy_known
        && strcmp(browser_cache_entry_response_url(cached), final_url) == 0
        && strcmp(cached->response_referrer_policy, "no-referrer") == 0
        && stylesheet_web_font_source_count(&first) == 1
        && stylesheet_web_font_source(&first, 0, &source)
        && source.source_base_url != NULL
        && strcmp(source.source_base_url, final_url) == 0;
    if (replaying) fetch_trace_end();
    stylesheet_destroy(&first);
    memset(&stats, 0, sizeof(stats));
    if (ok) {
        ok = stylesheet_build(&rebuilt, &budget, &document, 480)
            && stylesheets_load_external_tracked_with_context(
                &document, &rebuilt, &budget, document_url, document_url,
                "unsafe-url", 4, 4096, 4096, 1000, NULL, &session,
                &resources, &stats)
            && stats.retained_body_hits == 2
            && stats.imports_loaded == 1
            && stylesheet_web_font_source_count(&rebuilt) == 1
            && stylesheet_web_font_source(&rebuilt, 0, &source)
            && source.source_base_url != NULL
            && strcmp(source.source_base_url, final_url) == 0;
    }
    stylesheet_destroy(&rebuilt);
    stylesheet_document_resources_destroy(&resources);
    document_destroy(&document);
    browser_session_destroy(&session);
    bool clean = budget.current == 0;
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    if (replay_written) remove_stylesheet_replay(
        replay_directory, sizeof(replay) / sizeof(replay[0]));
    return ok && clean;
}

static bool test_absent_response_policy_uses_default_for_import(void)
{
    static const char html[] =
        "<!doctype html><link rel=stylesheet "
        "href='https://sheet.example/root.css'><body>imports</body>";
    static const char document_url[] = "https://document.example/page";
    static const char root_url[] = "https://sheet.example/root.css";
    static const char child_url[] = "https://other.example/child.css";
    static const StylesheetReplayRecord replay[] = {
        {
            .url = root_url,
            .body = "@import 'https://other.example/child.css';",
            .effective_url = root_url,
            .request_sec_fetch_site = "cross-site",
            .request_credential_origin = document_url,
            .request_initiator_url = document_url,
            .request_referrer_source = document_url,
            .request_referrer_policy = "no-referrer",
            .response_cache_control = "max-age=3600",
            .status = 200
        },
        {
            .url = child_url,
            .body = "body{background:#abcdef}",
            .effective_url = child_url,
            .request_referer = "https://sheet.example/",
            .request_sec_fetch_site = "cross-site",
            .request_credential_origin = document_url,
            .request_initiator_url = document_url,
            .request_referrer_source = root_url,
            .request_referrer_policy = "",
            .response_cache_control = "max-age=3600",
            .status = 200
        }
    };
    char replay_directory[128] = {0};
    bool replay_written = write_stylesheet_replay(
        replay_directory, replay, sizeof(replay) / sizeof(replay[0]));
    Budget budget;
    budget_init(&budget, 8u * MIB);
    bool installed = budget_install_lexbor(&budget);
    BrowserSession session = {0};
    PocDocument document = {0};
    Stylesheet stylesheet = {0};
    StylesheetDocumentResources resources = {0};
    ExternalStylesheetStats stats = {0};
    bool replaying = false;
    bool ok = replay_written && installed
        && browser_session_init(&session, &budget, 512u * 1024u)
        && document_parse(&document, &budget, html, sizeof(html) - 1u, 17)
        && stylesheet_build(&stylesheet, &budget, &document, 480);
    if (ok) {
        char error[256] = {0};
        replaying = fetch_trace_replay_begin(
            replay_directory, error, sizeof(error));
        ok = replaying && stylesheets_load_external_tracked_with_context(
            &document, &stylesheet, &budget, document_url, document_url,
            "no-referrer", 4, 4096, 4096, 1000, NULL, &session,
            &resources, &stats);
    }
    const StylesheetDocumentResource *root = find_stylesheet_resource(
        &resources, root_url);
    ok = ok && stats.attempted == 2 && stats.loaded == 2
        && stats.imports_discovered == 1 && stats.imports_loaded == 1
        && root != NULL && root->response_provenance_known
        && root->response_referrer_policy[0] == '\0';
    if (replaying) fetch_trace_end();
    stylesheet_document_resources_destroy(&resources);
    stylesheet_destroy(&stylesheet);
    document_destroy(&document);
    browser_session_destroy(&session);
    bool clean = budget.current == 0;
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    if (replay_written) remove_stylesheet_replay(
        replay_directory, sizeof(replay) / sizeof(replay[0]));
    return ok && clean;
}

static bool stale_304_case(const char *html)
{
    static const char document_url[] = "https://document.example/page";
    static const char stylesheet_url[] =
        "https://document.example/site.css";
    static const unsigned char cached_css[] = "body{color:#102030}";
    static const StylesheetReplayRecord replay[] = {
        {
            .url = stylesheet_url,
            .body = "",
            .effective_url = stylesheet_url,
            .request_referer = document_url,
            .request_sec_fetch_site = "same-origin",
            .request_credential_origin = document_url,
            .request_initiator_url = document_url,
            .request_referrer_source = document_url,
            .request_referrer_policy = "unsafe-url",
            .request_if_none_match = "\"v1\"",
            .response_cache_control = "max-age=0",
            .status = 304
        },
        {
            .url = stylesheet_url,
            .body = "",
            .effective_url = stylesheet_url,
            .request_referer = document_url,
            .request_sec_fetch_site = "same-origin",
            .request_credential_origin = document_url,
            .request_initiator_url = document_url,
            .request_referrer_source = document_url,
            .request_referrer_policy = "unsafe-url",
            .request_if_none_match = "\"v1\"",
            .response_referrer_policy = "no-referrer",
            .response_cache_control = "max-age=0",
            .status = 304
        }
    };
    char replay_directory[128] = {0};
    bool replay_written = write_stylesheet_replay(
        replay_directory, replay, sizeof(replay) / sizeof(replay[0]));
    Budget budget;
    budget_init(&budget, 8u * MIB);
    bool installed = budget_install_lexbor(&budget);
    BrowserSession session = {0};
    PocDocument document = {0};
    Stylesheet first = {0}, second = {0};
    ExternalStylesheetStats stats = {0};
    bool replaying = false;
    unsigned char *cached_copy = budget_malloc(
        &budget, sizeof(cached_css) - 1u);
    if (cached_copy != NULL) {
        memcpy(cached_copy, cached_css, sizeof(cached_css) - 1u);
    }
    BrowserSharedBody *cached_body = browser_shared_body_take(
        &budget, cached_copy, sizeof(cached_css) - 1u);
    if (cached_body == NULL) budget_free(&budget, cached_copy);
    TilefinchRequestContext cached_context = {
        .target_url = stylesheet_url,
        .initiator_url = document_url,
        .top_level_url = document_url,
        .method = "GET",
        .mode = TILEFINCH_REQUEST_MODE_NO_CORS,
        .credentials = TILEFINCH_CREDENTIALS_INCLUDE,
        .destination = TILEFINCH_DESTINATION_STYLE
    };
    TilefinchResourceGrant cached_grant = {
        .destination = TILEFINCH_DESTINATION_STYLE,
        .mode = TILEFINCH_REQUEST_MODE_NO_CORS,
        .credentials = TILEFINCH_CREDENTIALS_INCLUDE,
        .final_same_origin = true,
        .final_same_site = true,
        .cors_validated = true
    };
    bool ok = replay_written && installed
        && browser_session_init(&session, &budget, 512u * 1024u)
        && cached_body != NULL
        && browser_session_cache_put_http_shared_resource(
            &session, stylesheet_url, cached_body, "\"v1\"", NULL,
            "text/css", "max-age=0", NULL, 1, &cached_context,
            &cached_grant)
        && browser_session_cache_set_resource_response_provenance(
            &session, stylesheet_url, &cached_context, stylesheet_url,
            "origin")
        && document_parse(&document, &budget, html, strlen(html), 17)
        && stylesheet_build(&first, &budget, &document, 480);
    browser_shared_body_release(cached_body);
    if (ok) {
        char error[256] = {0};
        replaying = fetch_trace_replay_begin(
            replay_directory, error, sizeof(error));
        ok = replaying && stylesheets_load_external_with_context(
            &document, &first, &budget, document_url, document_url,
            "unsafe-url", 4, 4096, 4096, 1000, NULL, &session, &stats);
    }
    const BrowserCacheEntry *cached = NULL;
    BrowserCacheStatus cached_status = browser_session_cache_match_resource(
        &session, stylesheet_url, &cached_context,
        tilefinch_platform_monotonic_time_ns(), &cached);
    ok = ok && stats.cache_hits == 1 && cached_status == BROWSER_CACHE_STALE
        && cached != NULL
        && cached->response_url_known
        && cached->response_referrer_policy_known
        && strcmp(cached->response_referrer_policy, "origin") == 0;
    stylesheet_destroy(&first);
    memset(&stats, 0, sizeof(stats));
    if (ok) {
        ok = stylesheet_build(&second, &budget, &document, 480)
            && stylesheets_load_external_with_context(
                &document, &second, &budget, document_url, document_url,
                "unsafe-url", 4, 4096, 4096, 1000, NULL, &session,
                &stats);
    }
    cached_status = browser_session_cache_match_resource(
        &session, stylesheet_url, &cached_context,
        tilefinch_platform_monotonic_time_ns(), &cached);
    ok = ok && stats.cache_hits == 1 && cached_status == BROWSER_CACHE_STALE
        && cached != NULL
        && cached->response_url_known
        && cached->response_referrer_policy_known
        && strcmp(cached->response_referrer_policy, "no-referrer") == 0;
    if (replaying) fetch_trace_end();
    stylesheet_destroy(&second);
    document_destroy(&document);
    browser_session_destroy(&session);
    bool clean = budget.current == 0;
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    if (replay_written) remove_stylesheet_replay(
        replay_directory, sizeof(replay) / sizeof(replay[0]));
    return ok && clean;
}

static bool test_stale_304_merges_response_policy(void)
{
    return stale_304_case("<!doctype html><link rel=stylesheet "
                          "href='https://document.example/site.css'><body>304</body>")
        && stale_304_case("<!doctype html><style>@import 'site.css';</style>"
                          "<body>304</body>");
}

static bool test_image_admission_matches_loader_cap(void)
{
    Budget budget;
    budget_init(&budget, 32u * MIB);
    ImageResources images = {.budget = &budget};
    images.stats.count_exempt = 3;
    images.stats.attempted = image_attempt_limit(&budget) + 2;
    if (images_admission_scarce(&images, SIZE_MAX, SIZE_MAX, SIZE_MAX)) return false;
    images.stats.attempted++;
    if (!images_admission_scarce(&images, SIZE_MAX, SIZE_MAX, SIZE_MAX)) return false;
    budget_init(&budget, 128u * MIB);
    return !images_admission_scarce(&images, SIZE_MAX, SIZE_MAX, SIZE_MAX);
}

static bool test_unknown_cache_provenance_is_bypassed(void)
{
    static const char html[] =
        "<!doctype html><link rel=stylesheet "
        "href='https://document.example/site.css'><body>cache</body>";
    static const char document_url[] = "https://document.example/page";
    static const char stylesheet_url[] =
        "https://document.example/site.css";
    static const unsigned char stale_css[] = "body{color:#ff0000}";
    static const char network_css[] = "body{color:#00ff00}";
    static const StylesheetReplayRecord replay[] = {{
        .url = stylesheet_url,
        .body = network_css,
        .effective_url = stylesheet_url,
        .request_referer = document_url,
        .request_sec_fetch_site = "same-origin",
        .request_credential_origin = document_url,
        .request_initiator_url = document_url,
        .request_referrer_source = document_url,
        .request_referrer_policy = "unsafe-url",
        .response_cache_control = "max-age=3600",
        .status = 200
    }};
    char replay_directory[128] = {0};
    bool replay_written = write_stylesheet_replay(
        replay_directory, replay, sizeof(replay) / sizeof(replay[0]));
    Budget budget;
    budget_init(&budget, 8u * MIB);
    bool installed = budget_install_lexbor(&budget);
    BrowserSession session = {0};
    PocDocument document = {0};
    Stylesheet stylesheet = {0};
    ExternalStylesheetStats stats = {0};
    bool replaying = false;
    bool ok = replay_written && installed
        && browser_session_init(&session, &budget, 512u * 1024u)
        && browser_session_cache_put_http(
            &session, stylesheet_url, stale_css, sizeof(stale_css) - 1u,
            NULL, NULL, "text/css", "max-age=3600, immutable", NULL, 1)
        && document_parse(&document, &budget, html, sizeof(html) - 1u, 17)
        && stylesheet_build(&stylesheet, &budget, &document, 480);
    const BrowserCacheEntry *cached = browser_session_cache_lookup(
        &session, stylesheet_url);
    ok = ok && cached != NULL && !cached->response_url_known
        && !cached->response_referrer_policy_known;
    if (ok) {
        char error[256] = {0};
        replaying = fetch_trace_replay_begin(
            replay_directory, error, sizeof(error));
        ok = replaying && stylesheets_load_external_with_context(
            &document, &stylesheet, &budget, document_url, document_url,
            "unsafe-url", 4, 4096, 4096, 1000, NULL, &session, &stats);
    }
    cached = browser_session_cache_lookup(&session, stylesheet_url);
    TilefinchRequestContext resource_context = {
        .target_url = stylesheet_url,
        .initiator_url = document_url,
        .top_level_url = document_url,
        .method = "GET",
        .mode = TILEFINCH_REQUEST_MODE_NO_CORS,
        .credentials = TILEFINCH_CREDENTIALS_INCLUDE,
        .destination = TILEFINCH_DESTINATION_STYLE
    };
    const BrowserCacheEntry *authorized = NULL;
    BrowserCacheStatus authorized_status =
        browser_session_cache_match_resource(
            &session, stylesheet_url, &resource_context,
            tilefinch_platform_monotonic_time_ns(), &authorized);
    ok = ok && stats.attempted == 1 && stats.loaded == 1
        && stats.cache_hits == 0 && cached != NULL
        && !cached->response_url_known
        && cached->length == sizeof(stale_css) - 1u
        && authorized_status == BROWSER_CACHE_FRESH
        && authorized != NULL && authorized->response_url_known
        && authorized->response_referrer_policy_known
        && authorized->length == sizeof(network_css) - 1u
        && memcmp(authorized->data, network_css,
                  sizeof(network_css) - 1u) == 0;
    if (replaying) fetch_trace_end();
    stylesheet_destroy(&stylesheet);
    document_destroy(&document);
    browser_session_destroy(&session);
    bool clean = budget.current == 0;
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    if (replay_written) remove_stylesheet_replay(
        replay_directory, sizeof(replay) / sizeof(replay[0]));
    return ok && clean;
}

static bool test_css_images_keep_declaring_source_context(void)
{
    static const char html[] =
        "<!doctype html><base href='https://assets.document.example/base/'>"
        "<style>#inline-image{background-image:url(shared.svg)}</style>"
        "<link rel=stylesheet "
        "href='https://document.example/theme/start.css'>"
        "<body><div id=inline-image></div>"
        "<img id=html-image src=shared.svg>"
        "<div class=external-image></div></body>";
    static const char external_css[] =
        ".external-image{background-image:url(shared.svg);"
        "mask-image:url(mask.svg)}";
    static const char svg[] =
        "<svg xmlns='http://www.w3.org/2000/svg' width='1' height='1'>"
        "<rect width='1' height='1' fill='#123456'/></svg>";
    static const char document_url[] =
        "https://document.example/articles/page.html";
    static const char document_base_url[] =
        "https://assets.document.example/base/";
    static const char stylesheet_request_url[] =
        "https://document.example/theme/start.css";
    static const char stylesheet_response_url[] =
        "https://cdn.example/theme/v2/main.css";
    static const char document_image_url[] =
        "https://assets.document.example/base/shared.svg";
    static const char external_image_url[] =
        "https://cdn.example/theme/v2/shared.svg";
    static const char external_mask_url[] =
        "https://cdn.example/theme/v2/mask.svg";
    static const char image_accept[] =
#if defined(TILEFINCH_DISABLE_GIF)
        "image/png,image/jpeg,image/webp,image/svg+xml,image/*;q=0.8,"
        "*/*;q=0.5";
#else
        "image/png,image/jpeg,image/gif,image/webp,image/svg+xml,"
        "image/*;q=0.8,*/*;q=0.5";
#endif
    static const StylesheetReplayRecord replay[] = {
        {
            .url = stylesheet_request_url,
            .body = external_css,
            .effective_url = stylesheet_response_url,
            .request_referer = document_url,
            .request_sec_fetch_site = "same-origin",
            .request_credential_origin = document_url,
            .request_initiator_url = document_url,
            .request_referrer_source = document_url,
            .request_referrer_policy = "unsafe-url",
            .response_referrer_policy = "no-referrer",
            .response_cache_control = "max-age=3600",
            .status = 200
        },
        {
            .url = document_image_url,
            .body = svg,
            .effective_url = document_image_url,
            .content_type = "image/svg+xml",
            .request_accept = image_accept,
            .request_sec_fetch_dest = "image",
            .request_sec_fetch_mode = "no-cors",
            .request_referer = document_url,
            .request_sec_fetch_site = "same-site",
            .request_credential_origin = document_url,
            .request_initiator_url = document_url,
            .request_referrer_source = document_url,
            .request_referrer_policy = "unsafe-url",
            .response_cache_control = "max-age=3600",
            .status = 200,
            .request_send_low_client_hints = true
        },
        {
            .url = external_image_url,
            .body = svg,
            .effective_url = external_image_url,
            .content_type = "image/svg+xml",
            .request_accept = image_accept,
            .request_sec_fetch_dest = "image",
            .request_sec_fetch_mode = "no-cors",
            .request_sec_fetch_site = "cross-site",
            .request_credential_origin = document_url,
            .request_initiator_url = document_url,
            .request_referrer_source = stylesheet_response_url,
            .request_referrer_policy = "no-referrer",
            .response_cache_control = "max-age=3600",
            .request_cookie_bytes = 3,
            .status = 200,
            .request_send_low_client_hints = true
        },
        {
            .url = external_mask_url,
            .body = svg,
            .effective_url = external_mask_url,
            .content_type = "image/svg+xml",
            .request_accept = image_accept,
            .request_sec_fetch_dest = "image",
            .request_sec_fetch_mode = "no-cors",
            .request_sec_fetch_site = "cross-site",
            .request_credential_origin = document_url,
            .request_initiator_url = document_url,
            .request_referrer_source = stylesheet_response_url,
            .request_referrer_policy = "no-referrer",
            .response_cache_control = "max-age=3600",
            .request_cookie_bytes = 3,
            .status = 200,
            .request_send_low_client_hints = true
        }
    };
    char replay_directory[128] = {0};
    bool replay_written = write_stylesheet_replay(
        replay_directory, replay, sizeof(replay) / sizeof(replay[0]));
    Budget budget;
    budget_init(&budget, 8u * MIB);
    bool installed = budget_install_lexbor(&budget);
    BrowserSession session = {0};
    PocDocument document = {0};
    Stylesheet stylesheet = {0};
    StylesheetDocumentResources resources = {0};
    ImageResources images = {0};
    ExternalStylesheetStats stylesheet_stats = {0};
    FetchTraceReplayStats replay_stats = {0};
    bool replaying = false;
    char cookie_header[64] = {0};
    char replay_error[256] = {0};
    TilefinchRequestContext cookie_context = {
        .target_url = external_image_url,
        .initiator_url = document_url,
        .top_level_url = document_url,
        .method = "GET",
        .mode = TILEFINCH_REQUEST_MODE_NO_CORS,
        .credentials = TILEFINCH_CREDENTIALS_INCLUDE,
        .destination = TILEFINCH_DESTINATION_IMAGE
    };
    bool ok = replay_written && installed
        && browser_session_init(&session, &budget, 512u * 1024u)
        && browser_session_cookie_set_http_context(
            &session, &cookie_context,
            "n=1; Path=/; Secure; SameSite=None; Partitioned")
        && browser_session_cookie_set_http(
            &session, "https://cdn.example/",
            "l=1; Path=/; Secure; SameSite=Lax")
        && browser_session_cookie_header_context(
            &session, &cookie_context, cookie_header,
            sizeof(cookie_header))
        && strcmp(cookie_header, "n=1") == 0
        && document_parse(&document, &budget, html, sizeof(html) - 1u, 17)
        && stylesheet_build(&stylesheet, &budget, &document, 480);
    if (ok) {
        replaying = fetch_trace_replay_begin(
            replay_directory, replay_error, sizeof(replay_error));
        ok = replaying && stylesheets_load_external_tracked_with_context(
            &document, &stylesheet, &budget, document_base_url,
            document_url, "unsafe-url", 4, 4096, 4096, 1000, NULL,
            &session, &resources, &stylesheet_stats)
            && images_load_external(
                &document, &stylesheet, &images, &budget,
                document_base_url, document_url, "unsafe-url", 8,
                16u * 1024u, 4096, 4096, 1000, NULL, &session)
            && fetch_trace_replay_stats(&replay_stats);
    }
    ok = ok && stylesheet_stats.attempted == 1
        && stylesheet_stats.loaded == 1
        /* The HTML image and inline declaration intentionally share their
           document URL; the text-identical external declaration must not be
           collapsed into that context. */
        && images.stats.discovered == 4 && images.stats.attempted == 3
        && images.stats.loaded == 3 && images.stats.duplicate == 1
        && images.stats.failed == 0 && images.count == 4
        && replay_stats.record_count == 4
        && replay_stats.request_count == 4
        && replay_stats.matched_request_count == 4
        && replay_stats.served_request_count == 4
        && replay_stats.unmatched_request_count == 0
        && replay_stats.request_shape_mismatch_count == 0;
    /* The next page with the same SVGs reuses their rasterizations from the
       session instead of parsing and filling them again. */
    ImageResources again = {0};
    ok = ok && images_load_external(
            &document, &stylesheet, &again, &budget,
            document_base_url, document_url, "unsafe-url", 8,
            16u * 1024u, 4096, 4096, 1000, NULL, &session)
        && again.stats.loaded == 3 && again.stats.decoded_cache_hits == 3
        && again.count == images.count;
    for (size_t i = 0; ok && i < again.count; i++) {
        const ImageResource *first = &images.items[i];
        const ImageResource *reused = &again.items[i];
        ok = reused->pixels != NULL && first->pixels != NULL
            && reused->width == first->width
            && reused->height == first->height
            && memcmp(reused->pixels, first->pixels,
                      (size_t) first->width * (size_t) first->height * 4u)
                   == 0;
    }
    images_destroy(&again);
    if (!ok) {
        fprintf(stderr,
                "css image provenance cookie='%s' replay='%s' "
                "css=%zu/%zu image=%zu/%zu/%zu/%zu failed=%zu "
                "replay=%zu/%zu/%zu/%zu mismatch=%zu\n",
                cookie_header, replay_error,
                stylesheet_stats.loaded, stylesheet_stats.attempted,
                images.count, images.stats.discovered,
                images.stats.loaded, images.stats.attempted,
                images.stats.failed, replay_stats.request_count,
                replay_stats.matched_request_count,
                replay_stats.served_request_count,
                replay_stats.unmatched_request_count,
                replay_stats.request_shape_mismatch_count);
    }
    if (replaying) fetch_trace_end();
    images_destroy(&images);
    stylesheet_document_resources_destroy(&resources);
    stylesheet_destroy(&stylesheet);
    document_destroy(&document);
    browser_session_destroy(&session);
    bool clean = budget.current == 0;
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    if (replay_written) remove_stylesheet_replay(
        replay_directory, sizeof(replay) / sizeof(replay[0]));
    return ok && clean;
}

static bool test_css_data_svg_mask_uses_bounded_image_pipeline(void)
{
    static const char html[] =
        "<!doctype html><style>"
        "#icon{display:block;width:20px;height:20px;background:#54595d;"
        "mask-image:url(\"data:image/svg+xml;utf8,"
        "<svg xmlns=\\\"http://www.w3.org/2000/svg\\\" width=\\\"20\\\" "
        "height=\\\"20\\\" viewBox=\\\"0 0 20 20\\\" fill=\\\"%23000\\\">"
        "<path d=\\\"m4.66 7.93 5.34 5.33 5.34-5.33L14.26 6.87 "
        "10 11.1 5.74 6.87z\\\"/></svg>\")}"
        "</style><body><span id=icon></span></body>";
    Budget budget;
    budget_init(&budget, 8u * MIB);
    bool installed = budget_install_lexbor(&budget);
    PocDocument document = {0};
    Stylesheet stylesheet = {0};
    ImageResources images = {0};
    bool ok = installed
        && document_parse(&document, &budget, html, sizeof(html) - 1u, 17)
        && stylesheet_build(&stylesheet, &budget, &document, 480)
        && images_load_external(
            &document, &stylesheet, &images, &budget,
            "https://fixture.test/page", "https://fixture.test/page",
            "strict-origin-when-cross-origin", 4, 4096, 2048, 4096,
            1000, NULL, NULL);
    lxb_dom_node_t *icon = ok ? find_element_id(
        lxb_dom_interface_node(document.html), "icon") : NULL;
    const ImageResource *mask = icon == NULL
        ? NULL : images_find_mask_node(&images, icon);
    ok = ok && images.stats.discovered == 1
        && images.stats.attempted == 1 && images.stats.loaded == 1
        && images.stats.masks_loaded == 1 && images.stats.failed == 0
        && images.stats.unsupported == 0 && images.count == 1
        && mask != NULL && mask->pixels != NULL
        && mask->width == 20 && mask->height == 20;
    images_destroy(&images);
    stylesheet_destroy(&stylesheet);
    document_destroy(&document);
    bool clean = budget.current == 0;
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

/* A filename/query suffix is not authority to request a different resource.
   Only the exact authored URLs exist in this trace; guessed siblings fail. */
static bool test_webp_url_preserves_authored_resource(void)
{
    static const char html[] =
        "<!doctype html><body><img id=hero "
        "src='image?id=hero.jpg.webp&quality=80'>"
        "<img id=card src='news/480/card.jpg.webp'>"
        "<img id=plain src='plain.webp'>";
    static const char document_url[] = "https://image.example/page";
    static const char jpeg_url[] =
        "https://image.example/image?id=hero.jpg.webp&quality=80";
    static const char card_url[] = "https://image.example/news/480/card.jpg.webp";
    static const char plain_url[] = "https://image.example/plain.webp";
    static const char svg[] =
        "<svg xmlns='http://www.w3.org/2000/svg' width='2' height='1'>"
        "<rect width='2' height='1' fill='#123456'/></svg>";
    static const char image_accept[] =
#if defined(TILEFINCH_DISABLE_GIF)
        "image/png,image/jpeg,image/webp,image/svg+xml,image/*;q=0.8,"
        "*/*;q=0.5";
#else
        "image/png,image/jpeg,image/gif,image/webp,image/svg+xml,"
        "image/*;q=0.8,*/*;q=0.5";
#endif
    static const StylesheetReplayRecord replay[] = {{
        .url = jpeg_url,
        .body = svg,
        .effective_url = jpeg_url,
        .content_type = "image/svg+xml",
        .request_accept = image_accept,
        .request_sec_fetch_dest = "image",
        .request_sec_fetch_mode = "no-cors",
        .request_referer = document_url,
        .request_sec_fetch_site = "same-origin",
        .request_credential_origin = document_url,
        .request_initiator_url = document_url,
        .request_referrer_source = document_url,
        .request_referrer_policy = "strict-origin-when-cross-origin",
        .status = 200,
        .request_send_low_client_hints = true
    }, {
        .url = card_url,
        .body = svg,
        .effective_url = card_url,
        .content_type = "image/svg+xml",
        .request_accept = image_accept,
        .request_sec_fetch_dest = "image",
        .request_sec_fetch_mode = "no-cors",
        .request_referer = document_url,
        .request_sec_fetch_site = "same-origin",
        .request_credential_origin = document_url,
        .request_initiator_url = document_url,
        .request_referrer_source = document_url,
        .request_referrer_policy = "strict-origin-when-cross-origin",
        .status = 200,
        .request_send_low_client_hints = true
    }, {
        .url = plain_url,
        .body = svg,
        .effective_url = plain_url,
        .content_type = "image/svg+xml",
        .request_accept = image_accept,
        .request_sec_fetch_dest = "image",
        .request_sec_fetch_mode = "no-cors",
        .request_referer = document_url,
        .request_sec_fetch_site = "same-origin",
        .request_credential_origin = document_url,
        .request_initiator_url = document_url,
        .request_referrer_source = document_url,
        .request_referrer_policy = "strict-origin-when-cross-origin",
        .status = 200,
        .request_send_low_client_hints = true
    }};
    char replay_directory[128] = {0};
    bool replay_written = write_stylesheet_replay(
        replay_directory, replay, sizeof(replay) / sizeof(replay[0]));
    Budget budget;
    budget_init(&budget, 8u * MIB);
    bool installed = budget_install_lexbor(&budget);
    PocDocument document = {0};
    Stylesheet stylesheet = {0};
    ImageResources images = {0};
    FetchTraceReplayStats replay_stats = {0};
    char replay_error[256] = {0};
    bool replaying = false;
    bool ok = replay_written && installed
        && document_parse(&document, &budget, html, sizeof(html) - 1u, 17)
        && stylesheet_build(&stylesheet, &budget, &document, 480);
    if (ok) {
        replaying = fetch_trace_replay_begin(
            replay_directory, replay_error, sizeof(replay_error));
        ok = replaying && images_load_external(
            &document, &stylesheet, &images, &budget,
            document_url, document_url, "strict-origin-when-cross-origin",
            4, 4096, 2048, 4096, 1000, NULL, NULL)
            && fetch_trace_replay_stats(&replay_stats);
    }
    ok = ok && images.stats.compatible_format_rewrites == 0
        && images.stats.loaded == 3 && images.stats.unsupported == 0
        && replay_stats.matched_request_count == 3
        && replay_stats.unmatched_request_count == 0;
    if (!ok) {
        fprintf(stderr,
                "authored image replay='%s' rewrites=%zu loaded=%zu "
                "unsupported=%zu requests=%zu/%zu\n",
                replay_error, images.stats.compatible_format_rewrites,
                images.stats.loaded, images.stats.unsupported,
                replay_stats.matched_request_count,
                replay_stats.unmatched_request_count);
    }
    if (replaying) fetch_trace_end();
    images_destroy(&images);
    stylesheet_destroy(&stylesheet);
    document_destroy(&document);
    bool clean = budget.current == 0;
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    if (replay_written) remove_stylesheet_replay(
        replay_directory, sizeof(replay) / sizeof(replay[0]));
    return ok && clean;
}

/* Only an image whose source failed for good gets a failure record (and so
   an error event). Markup no decoder takes is one; this engine's limits
   are not: an SVG refused because the decoded-bytes quota is spent, a
   network URL of 2,048 bytes or more, and a data: URL longer than the
   source-text ceiling are limit skips, like a data: body too large to
   decode. */
static bool test_image_limits_record_no_failure(void)
{
    static const char head[] =
        "<!doctype html><body>"
        "<img id=bad src=\"data:image/svg+xml,not%20an%20svg\">"
        "<img id=first src=\"data:image/svg+xml,%3Csvg "
        "xmlns='http://www.w3.org/2000/svg' width='4' height='4'%3E"
        "%3Crect width='4' height='4' fill='%23123456'/%3E%3C/svg%3E\">"
        "<img id=spent src=\"data:image/svg+xml,%3Csvg "
        "xmlns='http://www.w3.org/2000/svg' width='2' height='2'%3E"
        "%3Crect width='2' height='2' fill='%23654321'/%3E%3C/svg%3E\">"
        "<img id=long src=\"https://images.example/";
    static const char middle[] = "\"><img id=huge src=\"data:image/svg+xml,";
    static const char tail[] = "\"></body>";
    const size_t long_path = 2100u, huge_body = 256u * 1024u + 16u;
    size_t length = sizeof(head) - 1u + long_path + sizeof(middle) - 1u
        + huge_body + sizeof(tail) - 1u;
    char *html = malloc(length + 1u);
    if (html == NULL) return false;
    char *at = html;
    memcpy(at, head, sizeof(head) - 1u); at += sizeof(head) - 1u;
    memset(at, 'a', long_path); at += long_path;
    memcpy(at, middle, sizeof(middle) - 1u); at += sizeof(middle) - 1u;
    memset(at, 'b', huge_body); at += huge_body;
    memcpy(at, tail, sizeof(tail));
    static const char document_url[] = "https://images.example/page";
    Budget budget;
    budget_init(&budget, 8u * MIB);
    bool installed = budget_install_lexbor(&budget);
    PocDocument document = {0};
    Stylesheet stylesheet = {0};
    ImageResources images = {0};
    /* The first SVG decodes 64 bytes and leaves 2 of the 66-byte quota,
       too few for any raster. */
    bool ok = installed
        && document_parse(&document, &budget, html, length, 17)
        && stylesheet_build(&stylesheet, &budget, &document, 480)
        && images_load_external(
            &document, &stylesheet, &images, &budget,
            document_url, document_url, "strict-origin-when-cross-origin",
            8, 64 * 1024, 16 * 1024, 66, 1000, NULL, NULL);
    lxb_dom_node_t *root = ok ? lxb_dom_interface_node(document.html) : NULL;
    lxb_dom_node_t *bad = root ? find_element_id(root, "bad") : NULL;
    lxb_dom_node_t *first = root ? find_element_id(root, "first") : NULL;
    ok = ok && bad != NULL && first != NULL
        && image_resource_available(images_find_node(&images, first))
        && images.stats.unsupported == 1 && images.stats.failed == 0
        && images.stats.skipped_limit == 3
        && images.failure_count == 1 && images.failures[0].node == bad;
    if (!ok) {
        fprintf(stderr,
                "image limits loaded=%zu unsupported=%zu failed=%zu "
                "skipped=%zu failures=%zu\n",
                images.stats.loaded, images.stats.unsupported,
                images.stats.failed, images.stats.skipped_limit,
                images.failure_count);
    }
    images_destroy(&images);
    stylesheet_destroy(&stylesheet);
    document_destroy(&document);
    free(html);
    bool clean = budget.current == 0;
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

/* Failure records follow the table's resources. A retry that publishes the
   source that failed drops the element's record, so recovered images never
   fill the bounded list. A priority load that is rolled back restores the
   list: records it noted are dropped and records its discarded resources
   recovered come back. */
static bool test_image_failure_records_follow_retries(void)
{
    static const char html[] =
        "<!doctype html><body>"
        "<img id=net src='net.svg'><img id=slow src='slow.svg'>"
        "<img id=bad src=\"data:image/svg+xml,not%20an%20svg\">"
        "</body>";
    static const char document_url[] = "https://retry.example/page";
    static const char net_url[] = "https://retry.example/net.svg";
    static const char slow_url[] = "https://retry.example/slow.svg";
    static const char svg[] =
        "<svg xmlns='http://www.w3.org/2000/svg' width='4' height='3'>"
        "<rect width='4' height='3' fill='#123456'/></svg>";
    static const char image_accept[] =
#if defined(TILEFINCH_DISABLE_GIF)
        "image/png,image/jpeg,image/webp,image/svg+xml,image/*;q=0.8,"
        "*/*;q=0.5";
#else
        "image/png,image/jpeg,image/gif,image/webp,image/svg+xml,"
        "image/*;q=0.8,*/*;q=0.5";
#endif
#define RETRY_RECORD(address, failure, delay) {                              \
        .url = address, .body = failure == NULL ? svg : "",                 \
        .effective_url = address, .content_type = "image/svg+xml",           \
        .request_accept = image_accept, .request_sec_fetch_dest = "image",  \
        .request_sec_fetch_mode = "no-cors",                                \
        .request_referer = document_url,                                    \
        .request_sec_fetch_site = "same-origin",                            \
        .request_credential_origin = document_url,                          \
        .request_initiator_url = document_url,                              \
        .request_referrer_source = document_url,                            \
        .request_referrer_policy = "strict-origin-when-cross-origin",       \
        .status = failure == NULL ? 200 : 0,                                \
        .request_send_low_client_hints = true, .error = failure,            \
        .async_delay_pumps = delay }
    static const StylesheetReplayRecord failing[] = {
        RETRY_RECORD(net_url, "connection reset", 0),
        RETRY_RECORD(slow_url, "connection reset", 0)
    };
    static const StylesheetReplayRecord recovering[] = {
        RETRY_RECORD(net_url, NULL, 0),
        RETRY_RECORD(slow_url, NULL, 200)
    };
#undef RETRY_RECORD
    char failing_directory[128] = {0}, recovering_directory[128] = {0};
    bool written = write_stylesheet_replay(failing_directory, failing, 2)
        && write_stylesheet_replay(recovering_directory, recovering, 2);
    Budget budget;
    budget_init(&budget, 8u * MIB);
    bool installed = budget_install_lexbor(&budget);
    PocDocument document = {0};
    Stylesheet stylesheet = {0};
    ImageResources images = {0};
    char replay_error[256] = {0};
    bool ok = written && installed
        && document_parse(&document, &budget, html, sizeof(html) - 1u, 17)
        && stylesheet_build(&stylesheet, &budget, &document, 480);
    lxb_dom_node_t *root = ok ? lxb_dom_interface_node(document.html) : NULL;
    lxb_dom_node_t *net = root ? find_element_id(root, "net") : NULL;
    lxb_dom_node_t *slow = root ? find_element_id(root, "slow") : NULL;
    lxb_dom_node_t *bad = root ? find_element_id(root, "bad") : NULL;
    ok = ok && net != NULL && slow != NULL && bad != NULL;
    /* All three fail: two transfers and the markup. */
    bool replaying = ok && fetch_trace_replay_begin(
        failing_directory, replay_error, sizeof(replay_error));
    ok = replaying && images_load_external(
        &document, &stylesheet, &images, &budget,
        document_url, document_url, "strict-origin-when-cross-origin",
        8, 64 * 1024, 16 * 1024, 1024 * 1024, 1000, NULL, NULL);
    if (replaying) fetch_trace_end();
    size_t failed_records = images.failure_count;
    ok = ok && failed_records == 3;
    /* The retry publishes net and is then rolled back while slow is still
       in flight: net's record comes back with its source. */
    size_t recovered_at = 0, restored = 0;
    FetchScheduler *scheduler = ok
        ? fetch_scheduler_create(&budget, 2, 1024 * 1024) : NULL;
    replaying = scheduler != NULL && fetch_trace_replay_begin(
        recovering_directory, replay_error, sizeof(replay_error));
    size_t retained_items = images.count;
    ImagePriorityTarget targets[2] = {
        {.node = net, .kind = IMAGE_PRIORITY_KIND_DOCUMENT},
        {.node = slow, .kind = IMAGE_PRIORITY_KIND_DOCUMENT}
    };
    ImagePriorityLoadJob *job = replaying ? images_priority_load_begin_batch(
        &document, &stylesheet, &images, targets, 2, &budget,
        document_url, document_url, "strict-origin-when-cross-origin",
        8, 64 * 1024, 16 * 1024, 1024 * 1024, 5000, scheduler, NULL) : NULL;
    for (size_t pump = 0; job != NULL && pump < 100 && recovered_at == 0;
         pump++) {
        if (images_priority_load_pump(job) != IMAGE_PRIORITY_LOAD_PENDING)
            break;
        if (image_resource_available(images_find_node(&images, net)))
            recovered_at = images.failure_count == failed_records - 1u
                ? pump + 1u : SIZE_MAX;
    }
    images_priority_load_destroy(job);
    bool net_record = false;
    for (size_t i = 0; i < images.failure_count; i++)
        net_record |= images.failures[i].node == net
            && images.failures[i].source_hash
                   == image_current_source_hash(&stylesheet, net);
    restored = images.failure_count;
    ok = ok && job != NULL && recovered_at != 0 && recovered_at != SIZE_MAX
        && images.count == retained_items && restored == failed_records
        && net_record;
    /* A rolled-back load's own failures are dropped: bad's record is
       discarded first, then noted again by a load that is abandoned. */
    size_t noted = 0;
    bool dropped = false;
    if (replaying) {
        images_discard_nodes(&images, &bad, 1, 0);
        dropped = images.failure_count == failed_records - 1u;
        targets[0] = (ImagePriorityTarget) {
            .node = bad, .kind = IMAGE_PRIORITY_KIND_DOCUMENT
        };
        job = dropped ? images_priority_load_begin_batch(
            &document, &stylesheet, &images, targets, 2, &budget,
            document_url, document_url, "strict-origin-when-cross-origin",
            8, 64 * 1024, 16 * 1024, 1024 * 1024, 5000, scheduler, NULL)
            : NULL;
        dropped = job != NULL
            && images_priority_load_pump(job) == IMAGE_PRIORITY_LOAD_PENDING;
        noted = images.failure_count;
        images_priority_load_destroy(job);
        dropped = dropped && noted == failed_records
            && images.failure_count == failed_records - 1u;
    }
    ok = ok && dropped;
    if (!ok) {
        fprintf(stderr,
                "failure retries replay='%s' failed=%zu recovered-at=%zu "
                "restored=%zu net-record=%d items=%zu/%zu noted=%zu "
                "final=%zu dropped=%d\n", replay_error, failed_records,
                recovered_at, restored, net_record, images.count,
                retained_items, noted, images.failure_count, dropped);
    }
    if (replaying) fetch_trace_end();
    if (scheduler != NULL) fetch_scheduler_destroy(scheduler);
    images_destroy(&images);
    stylesheet_destroy(&stylesheet);
    document_destroy(&document);
    bool clean = budget.current == 0;
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    if (failing_directory[0] != '\0')
        remove_stylesheet_replay(failing_directory, 2);
    if (recovering_directory[0] != '\0')
        remove_stylesheet_replay(recovering_directory, 2);
    return ok && clean;
}

/* A video decoder (or a frame snapshot) adopts its surface into the page's
   table while a deferred priority load is still in flight. Abandoning that
   load rolls back only what the load itself added: the adopted surface, whose
   producer keeps writing to the pixels, stays in the table with its bytes
   accounted, instead of being freed under the producer. */
static bool test_priority_rollback_keeps_adopted_surface(void)
{
    static const char html[] =
        "<!doctype html><body><img id=slow src='slow.svg'>"
        "<video id=player></video></body>";
    static const char document_url[] = "https://adopt.example/page";
    static const char slow_url[] = "https://adopt.example/slow.svg";
    static const char image_accept[] =
#if defined(TILEFINCH_DISABLE_GIF)
        "image/png,image/jpeg,image/webp,image/svg+xml,image/*;q=0.8,"
        "*/*;q=0.5";
#else
        "image/png,image/jpeg,image/gif,image/webp,image/svg+xml,"
        "image/*;q=0.8,*/*;q=0.5";
#endif
    static const StylesheetReplayRecord slow[] = {{
        .url = slow_url, .effective_url = slow_url,
        .body = "<svg xmlns='http://www.w3.org/2000/svg' width='4' "
                "height='3'><rect width='4' height='3'/></svg>",
        .content_type = "image/svg+xml",
        .request_accept = image_accept, .request_sec_fetch_dest = "image",
        .request_sec_fetch_mode = "no-cors",
        .request_referer = document_url,
        .request_sec_fetch_site = "same-origin",
        .request_credential_origin = document_url,
        .request_initiator_url = document_url,
        .request_referrer_source = document_url,
        .request_referrer_policy = "strict-origin-when-cross-origin",
        .status = 200, .request_send_low_client_hints = true,
        .async_delay_pumps = 200
    }};
    char directory[128] = {0};
    bool written = write_stylesheet_replay(directory, slow, 1);
    Budget budget;
    budget_init(&budget, 8u * MIB);
    bool installed = budget_install_lexbor(&budget);
    PocDocument document = {0};
    Stylesheet stylesheet = {0};
    ImageResources images = {0};
    char replay_error[256] = {0};
    bool ok = written && installed
        && document_parse(&document, &budget, html, sizeof(html) - 1u, 17)
        && stylesheet_build(&stylesheet, &budget, &document, 480);
    lxb_dom_node_t *root = ok ? lxb_dom_interface_node(document.html) : NULL;
    lxb_dom_node_t *image = root ? find_element_id(root, "slow") : NULL;
    lxb_dom_node_t *video = root ? find_element_id(root, "player") : NULL;
    ok = ok && image != NULL && video != NULL;
    FetchScheduler *scheduler = ok
        ? fetch_scheduler_create(&budget, 2, 1024 * 1024) : NULL;
    bool replaying = scheduler != NULL && fetch_trace_replay_begin(
        directory, replay_error, sizeof(replay_error));
    ImagePriorityTarget target = {
        .node = image, .kind = IMAGE_PRIORITY_KIND_DOCUMENT
    };
    ImagePriorityLoadJob *job = replaying ? images_priority_load_begin(
        &document, &stylesheet, &images, &target, &budget,
        document_url, document_url, "strict-origin-when-cross-origin",
        8, 64 * 1024, 16 * 1024, 1024 * 1024, 5000, scheduler, NULL) : NULL;
    bool pending = job != NULL
        && images_priority_load_pump(job) == IMAGE_PRIORITY_LOAD_PENDING;
    size_t retained = images.count;
    size_t decoded_before = images.stats.decoded_bytes;
    unsigned char *pixels = pending
        ? budget_malloc_category(&budget, BUDGET_CATEGORY_RESOURCE,
                                 16u * 9u * 4u) : NULL;
    if (pixels != NULL) memset(pixels, 0x5a, 16u * 9u * 4u);
    bool adopted = pixels != NULL && images_adopt_decoded_surface(
        &images, &budget, video, pixels, 16, 9);
    if (pixels != NULL && !adopted) budget_free(&budget, pixels);
    images_priority_load_destroy(job);
    const ImageResource *kept = images_find_node(&images, video);
    ok = ok && pending && adopted && kept != NULL && kept->pixels == pixels
        && kept->owns_pixels && kept->pixels[0] == 0x5a
        && images.count == retained + 1u
        && images.stats.decoded_bytes == decoded_before + 16u * 9u * 4u
        && images_find_node(&images, image) == NULL;
    if (!ok) {
        fprintf(stderr,
                "priority rollback adopted surface replay='%s' pending=%d "
                "adopted=%d kept=%d count=%zu/%zu decoded=%zu/%zu\n",
                replay_error, pending, adopted, kept != NULL, images.count,
                retained, images.stats.decoded_bytes, decoded_before);
    }
    if (replaying) fetch_trace_end();
    if (scheduler != NULL) fetch_scheduler_destroy(scheduler);
    images_destroy(&images);
    stylesheet_destroy(&stylesheet);
    document_destroy(&document);
    bool clean = budget.current == 0;
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    if (directory[0] != '\0') remove_stylesheet_replay(directory, 1);
    return ok && clean;
}

/* A deferred job given up while its request is in flight (a relayout
   releases the batch after committing what it published) kept that
   request's attempt, and the batch that took the image up again started a
   second request and spent a second attempt. The given-up request now runs
   on, unpublished and holding no attempt, and the next job adopts it: one
   request, one attempt and one unit of fetch work for the image. */
static bool test_given_up_priority_request_is_adopted(void)
{
    static const char html[] =
        "<!doctype html><body><img id=slow src='slow.svg'></body>";
    static const char document_url[] = "https://adopt.example/page";
    static const char slow_url[] = "https://adopt.example/slow.svg";
    static const char image_accept[] =
#if defined(TILEFINCH_DISABLE_GIF)
        "image/png,image/jpeg,image/webp,image/svg+xml,image/*;q=0.8,"
        "*/*;q=0.5";
#else
        "image/png,image/jpeg,image/gif,image/webp,image/svg+xml,"
        "image/*;q=0.8,*/*;q=0.5";
#endif
    static const StylesheetReplayRecord slow[] = {{
        .url = slow_url, .effective_url = slow_url,
        .body = "<svg xmlns='http://www.w3.org/2000/svg' width='4' "
                "height='3'><rect width='4' height='3'/></svg>",
        .content_type = "image/svg+xml",
        .request_accept = image_accept, .request_sec_fetch_dest = "image",
        .request_sec_fetch_mode = "no-cors",
        .request_referer = document_url,
        .request_sec_fetch_site = "same-origin",
        .request_credential_origin = document_url,
        .request_initiator_url = document_url,
        .request_referrer_source = document_url,
        .request_referrer_policy = "strict-origin-when-cross-origin",
        .status = 200, .request_send_low_client_hints = true,
        .async_delay_pumps = 20
    }};
    char directory[128] = {0};
    bool written = write_stylesheet_replay(directory, slow, 1);
    Budget budget;
    budget_init(&budget, 8u * MIB);
    bool installed = budget_install_lexbor(&budget);
    PocDocument document = {0};
    Stylesheet stylesheet = {0};
    ImageResources images = {0};
    char replay_error[256] = {0};
    bool ok = written && installed
        && document_parse(&document, &budget, html, sizeof(html) - 1u, 17)
        && stylesheet_build(&stylesheet, &budget, &document, 480);
    lxb_dom_node_t *root = ok ? lxb_dom_interface_node(document.html) : NULL;
    lxb_dom_node_t *image = root ? find_element_id(root, "slow") : NULL;
    ok = ok && image != NULL;
    FetchScheduler *scheduler = ok
        ? fetch_scheduler_create(&budget, 2, 1024 * 1024) : NULL;
    bool replaying = scheduler != NULL && fetch_trace_replay_begin(
        directory, replay_error, sizeof(replay_error));
    ImagePriorityTarget target = {
        .node = image, .kind = IMAGE_PRIORITY_KIND_DOCUMENT
    };
#define ADOPT_JOB() images_priority_load_begin(                               \
        &document, &stylesheet, &images, &target, &budget, document_url,      \
        document_url, "strict-origin-when-cross-origin", 8, 64 * 1024,        \
        16 * 1024, 1024 * 1024, 5000, scheduler, NULL)
    ImagePriorityLoadJob *job = replaying ? ADOPT_JOB() : NULL;
    bool pending = job != NULL
        && images_priority_load_pump(job) == IMAGE_PRIORITY_LOAD_PENDING
        && images_priority_load_pump(job) == IMAGE_PRIORITY_LOAD_PENDING;
    size_t attempted = images.stats.attempted, work = images.stats.work;
    images_priority_load_commit_progress(job);
    images_priority_load_destroy(job);
    size_t given_up = images.stats.attempted;
    job = pending ? ADOPT_JOB() : NULL;
#undef ADOPT_JOB
    ImagePriorityLoadStatus status = IMAGE_PRIORITY_LOAD_PENDING;
    for (size_t pump = 0; job != NULL && pump < 100
         && status == IMAGE_PRIORITY_LOAD_PENDING; pump++)
        status = images_priority_load_pump(job);
    images_priority_load_destroy(job);
    bool loaded = image_resource_available(images_find_node(&images, image));
    ok = ok && pending && attempted == 1u && given_up == 0u
        && status == IMAGE_PRIORITY_LOAD_COMPLETE && loaded
        && images.stats.attempted == 1u && images.stats.work == work
        && images.stats.failed == 0;
    if (!ok) {
        fprintf(stderr,
                "given-up request replay='%s' pending=%d attempted=%zu "
                "given-up=%zu status=%d loaded=%d final=%zu work=%zu/%zu "
                "failed=%zu\n", replay_error, pending, attempted, given_up,
                (int) status, loaded, images.stats.attempted,
                images.stats.work, work, images.stats.failed);
    }
    if (replaying) fetch_trace_end();
    if (scheduler != NULL) fetch_scheduler_destroy(scheduler);
    images_destroy(&images);
    stylesheet_destroy(&stylesheet);
    document_destroy(&document);
    bool clean = budget.current == 0;
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    if (directory[0] != '\0') remove_stylesheet_replay(directory, 1);
    return ok && clean;
}

/* Parked-request fixture: one document image, its replay records, a
   scheduler and image jobs over one or more image tables. */
static const char park_document_url[] = "https://adopt.example/page";
static const char park_image_url[] = "https://adopt.example/slow.svg";

static StylesheetReplayRecord park_record(unsigned delay_pumps)
{
    static const char image_accept[] =
#if defined(TILEFINCH_DISABLE_GIF)
        "image/png,image/jpeg,image/webp,image/svg+xml,image/*;q=0.8,"
        "*/*;q=0.5";
#else
        "image/png,image/jpeg,image/gif,image/webp,image/svg+xml,"
        "image/*;q=0.8,*/*;q=0.5";
#endif
    return (StylesheetReplayRecord) {
        .url = park_image_url, .effective_url = park_image_url,
        .body = "<svg xmlns='http://www.w3.org/2000/svg' width='4' "
                "height='3'><rect width='4' height='3'/></svg>",
        .content_type = "image/svg+xml",
        .request_accept = image_accept, .request_sec_fetch_dest = "image",
        .request_sec_fetch_mode = "no-cors",
        .request_referer = park_document_url,
        .request_sec_fetch_site = "same-origin",
        .request_credential_origin = park_document_url,
        .request_initiator_url = park_document_url,
        .request_referrer_source = park_document_url,
        .request_referrer_policy = "strict-origin-when-cross-origin",
        .status = 200, .request_send_low_client_hints = true,
        .async_delay_pumps = delay_pumps
    };
}

typedef struct {
    Budget budget;
    bool installed;
    bool replaying;
    PocDocument document;
    Stylesheet stylesheet;
    lxb_dom_node_t *image;
    FetchScheduler *scheduler;
    char directory[128];
    size_t records;
} ParkFixture;

static bool park_fixture_begin(ParkFixture *fixture,
                               const StylesheetReplayRecord *records,
                               size_t count, size_t scheduler_bytes)
{
    static const char html[] =
        "<!doctype html><body><img id=slow src='slow.svg'></body>";
    memset(fixture, 0, sizeof(*fixture));
    bool written = write_stylesheet_replay(fixture->directory, records,
                                           count);
    if (written) fixture->records = count;
    budget_init(&fixture->budget, 8u * MIB);
    fixture->installed = budget_install_lexbor(&fixture->budget);
    char error[256] = {0};
    bool ok = written && fixture->installed
        && document_parse(&fixture->document, &fixture->budget, html,
                          sizeof(html) - 1u, 17)
        && stylesheet_build(&fixture->stylesheet, &fixture->budget,
                            &fixture->document, 480);
    fixture->image = ok ? find_element_id(
        lxb_dom_interface_node(fixture->document.html), "slow") : NULL;
    fixture->scheduler = fixture->image == NULL ? NULL
        : fetch_scheduler_create(&fixture->budget, 2, scheduler_bytes);
    fixture->replaying = fixture->scheduler != NULL
        && fetch_trace_replay_begin(fixture->directory, error, sizeof(error));
    return fixture->replaying;
}

static ImagePriorityLoadJob *park_job(ParkFixture *fixture,
                                      ImageResources *images,
                                      size_t single_bytes)
{
    ImagePriorityTarget target = {
        .node = fixture->image, .kind = IMAGE_PRIORITY_KIND_DOCUMENT
    };
    return images_priority_load_begin(
        &fixture->document, &fixture->stylesheet, images, &target,
        &fixture->budget, park_document_url, park_document_url,
        "strict-origin-when-cross-origin", 8, 64 * 1024, single_bytes,
        1024 * 1024, 5000, fixture->scheduler, NULL);
}

/* A job takes the image's request out, and a relayout gives it up. */
static bool park_give_up(ParkFixture *fixture, ImageResources *images,
                         size_t single_bytes)
{
    ImagePriorityLoadJob *job = park_job(fixture, images, single_bytes);
    bool pending = job != NULL
        && images_priority_load_pump(job) == IMAGE_PRIORITY_LOAD_PENDING
        && fetch_scheduler_pending(fixture->scheduler) != 0;
    images_priority_load_commit_progress(job);
    images_priority_load_destroy(job);
    return pending;
}

static bool park_load(ParkFixture *fixture, ImageResources *images,
                      size_t single_bytes)
{
    ImagePriorityLoadJob *job = park_job(fixture, images, single_bytes);
    ImagePriorityLoadStatus status = IMAGE_PRIORITY_LOAD_PENDING;
    for (size_t pump = 0; job != NULL && pump < 100
         && status == IMAGE_PRIORITY_LOAD_PENDING; pump++)
        status = images_priority_load_pump(job);
    images_priority_load_destroy(job);
    return status == IMAGE_PRIORITY_LOAD_COMPLETE
        && image_resource_available(images_find_node(images, fixture->image));
}

static bool park_fixture_end(ParkFixture *fixture, ImageResources *images,
                             size_t image_tables)
{
    if (fixture->replaying) fetch_trace_end();
    if (fixture->scheduler != NULL) fetch_scheduler_destroy(fixture->scheduler);
    for (size_t i = 0; i < image_tables; i++) images_destroy(&images[i]);
    stylesheet_destroy(&fixture->stylesheet);
    document_destroy(&fixture->document);
    bool clean = fixture->budget.current == 0;
    if (fixture->installed)
        clean = budget_uninstall_lexbor(&fixture->budget) && clean;
    if (fixture->records != 0)
        remove_stylesheet_replay(fixture->directory, fixture->records);
    return clean;
}

/* A cancelled transfer cannot be parked. Its last owner must be able to
   release the result even when allocating a FetchResult would fail. */
static bool test_cancelled_image_releases_slot_under_pressure(void)
{
    StylesheetReplayRecord record = park_record(20);
    ParkFixture fixture;
    ImageResources images = {0};
    bool ok = park_fixture_begin(&fixture, &record, 1, 32u * 1024u);
    ImagePriorityLoadJob *job = ok ? park_job(&fixture, &images, 16u * 1024u) : NULL;
    ok = job && images_priority_load_pump(job) == IMAGE_PRIORITY_LOAD_PENDING
        && fetch_scheduler_cancel_all(fixture.scheduler, "page stopped") == 1;
    size_t failures = fixture.budget.injected_failure_count;
    budget_inject_failure_after(&fixture.budget, 0);
    images_priority_load_destroy(job);
    budget_clear_failure_injection(&fixture.budget);
    ok = ok && fixture.budget.injected_failure_count == failures
        && !fetch_scheduler_pending(fixture.scheduler) && !images.count;
    return park_fixture_end(&fixture, &images, 1) && ok;
}

/* A parked request frees only the bytes it holds when enqueue releases it.
   With the rest of the byte pool reserved by a response its owner has not
   taken, a request that still would not fit waits (it is not refused
   outright), while one that fits once the parked request goes does not. */
static bool test_parked_request_room_counts_for_waiting(void)
{
    StylesheetReplayRecord record = park_record(20);
    ParkFixture fixture;
    ImageResources images = {0};
    bool ok = park_fixture_begin(&fixture, &record, 1, 32u * 1024u)
        && park_give_up(&fixture, &images, 16u * 1024u);
    fetch_inject_failure_once(FETCH_INJECT_TIMEOUT);
    uint64_t held = ok ? fetch_scheduler_enqueue(
        fixture.scheduler, "https://adopt.example/held", NULL,
        16u * 1024u, 5000) : 0;
    bool waits = fetch_scheduler_enqueue_would_block(fixture.scheduler,
                                                     24u * 1024u);
    bool fits = !fetch_scheduler_enqueue_would_block(fixture.scheduler,
                                                     16u * 1024u);
    ok = ok && held != 0 && waits && fits;
    if (!ok)
        fprintf(stderr, "parked room: held=%llu waits=%d fits=%d\n",
                (unsigned long long) held, waits, fits);
    bool success = false;
    FetchResult *taken = fetch_result_create(&fixture.budget);
    if (taken != NULL && held != 0)
        (void) fetch_scheduler_take(fixture.scheduler, held, &success, taken);
    fetch_result_free(taken);
    return park_fixture_end(&fixture, &images, 1) && ok;
}

/* The adoption key is a hash of the request. A frame's table shares the
   page's scheduler: the same image wanted under another top-level page is
   a request of its own, so it does not adopt the parked one. */
static bool test_parked_request_is_not_adopted_across_documents(void)
{
    StylesheetReplayRecord records[2] = { park_record(20), park_record(0) };
    ParkFixture fixture;
    ImageResources images[2] = {{0}, {0}};
    bool ok = park_fixture_begin(&fixture, records, 2, 1024u * 1024u);
    /* A frame's table, as frame loading sets it up. */
    images[1].budget = &fixture.budget;
    images[1].top_level_url = "https://top.example/";
    ok = ok && park_give_up(&fixture, &images[0], 16u * 1024u);
    ImagePriorityLoadJob *job = ok
        ? park_job(&fixture, &images[1], 16u * 1024u) : NULL;
    bool started = job != NULL
        && images_priority_load_pump(job) == IMAGE_PRIORITY_LOAD_PENDING;
    size_t in_flight = fetch_scheduler_pending(fixture.scheduler);
    images_priority_load_destroy(job);
    ok = ok && started && in_flight == 2u;
    if (!ok)
        fprintf(stderr, "cross-document adoption: started=%d in-flight=%zu\n",
                started, in_flight);
    return park_fixture_end(&fixture, images, 2) && ok;
}

/* A capture made before parking holds the given-up request as cancelled,
   then the image's request again. Replay cancels the first as the capture
   did, so the image takes the second record and loads. */
static bool test_replayed_cancel_is_not_parked(void)
{
    StylesheetReplayRecord records[2] = { park_record(20), park_record(0) };
    records[0].error = "image pipeline aborted";
    records[0].external_cancel = true;
    records[0].status = 0;
    records[0].body = "";
    ParkFixture fixture;
    ImageResources images = {0};
    bool ok = park_fixture_begin(&fixture, records, 2, 1024u * 1024u)
        && park_give_up(&fixture, &images, 16u * 1024u);
    bool loaded = ok && park_load(&fixture, &images, 16u * 1024u);
    if (ok && !loaded)
        fprintf(stderr, "replayed cancel: image not loaded (failed=%zu)\n",
                images.stats.failed);
    return park_fixture_end(&fixture, &images, 1) && ok && loaded;
}

/* An adopter with a larger bound parks the request again: it is still
   bounded by what it was made with, so a third admission whose bound lies
   between adopts it too. */
static bool test_reparked_request_keeps_its_bound(void)
{
    StylesheetReplayRecord record = park_record(20);
    ParkFixture fixture;
    ImageResources images = {0};
    bool ok = park_fixture_begin(&fixture, &record, 1, 1024u * 1024u)
        && park_give_up(&fixture, &images, 16u * 1024u)
        && park_give_up(&fixture, &images, 32u * 1024u);
    bool loaded = ok && park_load(&fixture, &images, 24u * 1024u);
    if (ok && !loaded)
        fprintf(stderr, "re-parked bound: image not loaded (failed=%zu)\n",
                images.stats.failed);
    return park_fixture_end(&fixture, &images, 1) && ok && loaded;
}

/* A news header carries twenty-odd inline-SVG glyphs before its first
   photograph. Icon-sized rasters (and short data: placeholders) must not
   spend the per-page image count meant for network images; a large inline
   SVG still counts, and once the count is spent only icons are admitted. */
static bool test_icon_images_do_not_spend_image_count(void)
{
#define ICON(colour) "<svg width='16' height='16' viewBox='0 0 16 16'>" \
    "<rect width='16' height='16' fill='" colour "'/></svg>"
#define PANEL(colour) "<svg width='200' height='100'>" \
    "<rect width='200' height='100' fill='" colour "'/></svg>"
    static const char html[] =
        "<!doctype html><body>"
        ICON("#100000") ICON("#200000") ICON("#300000") ICON("#400000")
        ICON("#500000") ICON("#600000")
        "<img id=placeholder src=\"data:image/svg+xml,%3Csvg "
        "xmlns='http://www.w3.org/2000/svg' width='1' height='1'%3E%3C/svg%3E\">"
        "<img id=photo src='photo.png'>"
        PANEL("#010000") PANEL("#020000")
        ICON("#700000")
        "</body>";
#undef ICON
#undef PANEL
    static const char document_url[] = "https://news.example/page";
    static const char photo_url[] = "https://news.example/photo.png";
    static const char svg[] =
        "<svg xmlns='http://www.w3.org/2000/svg' width='4' height='3'>"
        "<rect width='4' height='3' fill='#123456'/></svg>";
    static const char image_accept[] =
#if defined(TILEFINCH_DISABLE_GIF)
        "image/png,image/jpeg,image/webp,image/svg+xml,image/*;q=0.8,"
        "*/*;q=0.5";
#else
        "image/png,image/jpeg,image/gif,image/webp,image/svg+xml,"
        "image/*;q=0.8,*/*;q=0.5";
#endif
    static const StylesheetReplayRecord replay[] = {{
        .url = photo_url,
        .body = svg,
        .effective_url = photo_url,
        .content_type = "image/svg+xml",
        .request_accept = image_accept,
        .request_sec_fetch_dest = "image",
        .request_sec_fetch_mode = "no-cors",
        .request_referer = document_url,
        .request_sec_fetch_site = "same-origin",
        .request_credential_origin = document_url,
        .request_initiator_url = document_url,
        .request_referrer_source = document_url,
        .request_referrer_policy = "strict-origin-when-cross-origin",
        .status = 200,
        .request_send_low_client_hints = true
    }};
    char replay_directory[128] = {0};
    bool replay_written = write_stylesheet_replay(
        replay_directory, replay, sizeof(replay) / sizeof(replay[0]));
    Budget budget;
    budget_init(&budget, 8u * MIB);
    bool installed = budget_install_lexbor(&budget);
    PocDocument document = {0};
    Stylesheet stylesheet = {0};
    ImageResources images = {0};
    FetchTraceReplayStats replay_stats = {0};
    char replay_error[256] = {0};
    bool replaying = false;
    bool ok = replay_written && installed
        && document_parse(&document, &budget, html, sizeof(html) - 1u, 17)
        && stylesheet_build(&stylesheet, &budget, &document, 480);
    if (ok) {
        replaying = fetch_trace_replay_begin(
            replay_directory, replay_error, sizeof(replay_error));
        /* Two counted images: the photograph and the first panel. */
        ok = replaying && images_load_external(
            &document, &stylesheet, &images, &budget,
            document_url, document_url, "strict-origin-when-cross-origin",
            2, 4096, 2048, 1024 * 1024, 1000, NULL, NULL)
            && fetch_trace_replay_stats(&replay_stats);
    }
    lxb_dom_node_t *photo = ok ? find_element_id(
        lxb_dom_interface_node(document.html), "photo") : NULL;
    const ImageResource *photo_image = photo == NULL
        ? NULL : images_find_node(&images, photo);
    size_t panels = 0, icons = 0;
    for (size_t i = 0; i < images.count; i++) {
        if (images.items[i].width == 200) panels++;
        if (images.items[i].width == 16) icons++;
    }
    ok = ok && photo_image != NULL && photo_image->width == 4
        && replay_stats.matched_request_count == 1
        && icons == 7 && panels == 1
        && images.stats.count_exempt == 9
        && images.stats.attempted == 11
        && images.stats.skipped_limit == 1;
    if (!ok) {
        fprintf(stderr,
                "icon count replay='%s' photo=%d icons=%zu panels=%zu "
                "attempted=%zu exempt=%zu skipped=%zu requests=%zu\n",
                replay_error, photo_image != NULL, icons, panels,
                images.stats.attempted, images.stats.count_exempt,
                images.stats.skipped_limit,
                replay_stats.matched_request_count);
    }
    if (replaying) fetch_trace_end();
    images_destroy(&images);
    stylesheet_destroy(&stylesheet);
    document_destroy(&document);
    bool clean = budget.current == 0;
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    if (replay_written) remove_stylesheet_replay(
        replay_directory, sizeof(replay) / sizeof(replay[0]));
    return ok && clean;
}

/* A request's referrer source keeps a page's and its stylesheet's use of one URL
   in separate entries. On a page the session has seen, each takes its surface
   from the decoded cache: both then own a lease on the same pixels. Removing
   one must return that entry's own lease and bytes while the other keeps
   showing the surface. */
#define TWO_OWNERS_URL "https://owners.example/shared.svg"
#define TWO_OWNERS_SHEET "https://owners.example/theme.css"
#define TWO_OWNERS_PAGE "https://owners.example/page"
#define TWO_OWNERS_SVG \
    "<svg xmlns='http://www.w3.org/2000/svg' width='64' height='64'>" \
    "<rect width='64' height='64' fill='#123456'/></svg>"

typedef struct {
    char directory[128];
    Budget budget;
    bool installed, written, replaying;
    BrowserSession session;
    PocDocument document;
    Stylesheet stylesheet;
    StylesheetDocumentResources resources;
    ImageResources images;
    size_t page_entry;
} TwoOwnersFixture;

static bool two_owners_open(TwoOwnersFixture *f, bool fresh_first)
{
    static const char html[] =
        "<!doctype html><link rel=stylesheet href=theme.css>"
        "<body><img id=page src=shared.svg><div class=bg></div></body>";
    static const char image_accept[] =
#if defined(TILEFINCH_DISABLE_GIF)
        "image/png,image/jpeg,image/webp,image/svg+xml,image/*;q=0.8,"
        "*/*;q=0.5";
#else
        "image/png,image/jpeg,image/gif,image/webp,image/svg+xml,"
        "image/*;q=0.8,*/*;q=0.5";
#endif
    static const StylesheetReplayRecord replay[] = {
        {
            .url = TWO_OWNERS_SHEET,
            .body = ".bg{width:64px;height:64px;"
                    "background-image:url(shared.svg)}",
            .effective_url = TWO_OWNERS_SHEET,
            .request_referer = TWO_OWNERS_PAGE,
            .request_sec_fetch_site = "same-origin",
            .request_credential_origin = TWO_OWNERS_PAGE,
            .request_initiator_url = TWO_OWNERS_PAGE,
            .request_referrer_source = TWO_OWNERS_PAGE,
            .request_referrer_policy = "unsafe-url",
            .status = 200
        },
        {
            .url = TWO_OWNERS_URL,
            .body = TWO_OWNERS_SVG,
            .effective_url = TWO_OWNERS_URL,
            .content_type = "image/svg+xml",
            .request_accept = image_accept,
            .request_sec_fetch_dest = "image",
            .request_sec_fetch_mode = "no-cors",
            .request_referer = TWO_OWNERS_PAGE,
            .request_sec_fetch_site = "same-origin",
            .request_credential_origin = TWO_OWNERS_PAGE,
            .request_initiator_url = TWO_OWNERS_PAGE,
            .request_referrer_source = TWO_OWNERS_PAGE,
            .request_referrer_policy = "unsafe-url",
            .response_cache_control = "max-age=3600",
            .status = 200,
            .request_send_low_client_hints = true
        },
        {
            .url = TWO_OWNERS_URL,
            .body = TWO_OWNERS_SVG,
            .effective_url = TWO_OWNERS_URL,
            .content_type = "image/svg+xml",
            .request_accept = image_accept,
            .request_sec_fetch_dest = "image",
            .request_sec_fetch_mode = "no-cors",
            .request_referer = TWO_OWNERS_SHEET,
            .request_sec_fetch_site = "same-origin",
            .request_credential_origin = TWO_OWNERS_PAGE,
            .request_initiator_url = TWO_OWNERS_PAGE,
            .request_referrer_source = TWO_OWNERS_SHEET,
            .request_referrer_policy = "unsafe-url",
            .response_cache_control = "max-age=3600",
            .status = 200,
            .request_send_low_client_hints = true
        }
    };
    memset(f, 0, sizeof(*f));
    f->written = write_stylesheet_replay(f->directory, replay, 3);
    budget_init(&f->budget, 8u * MIB);
    f->installed = budget_install_lexbor(&f->budget);
    char error[256] = {0};
    ExternalStylesheetStats sheets = {0};
    bool ok = f->written && f->installed
        && browser_session_init(&f->session, &f->budget, 512u * 1024u)
        && document_parse(&f->document, &f->budget, html, sizeof(html) - 1u,
                          17)
        && stylesheet_build(&f->stylesheet, &f->budget, &f->document, 480);
    f->replaying = ok && fetch_trace_replay_begin(
        f->directory, error, sizeof(error));
    ok = f->replaying && stylesheets_load_external_tracked_with_context(
            &f->document, &f->stylesheet, &f->budget, TWO_OWNERS_PAGE,
            TWO_OWNERS_PAGE, "unsafe-url", 4, 4096, 4096, 1000, NULL,
            &f->session, &f->resources, &sheets);
    /* A seen page, or one whose image alone has loaded when the sheet's use
       turns up: the first owner then holds the response it fetched. */
    ImageResources visited = {0};
    lxb_dom_node_t *image = ok ? find_element_id(
        lxb_dom_interface_node(f->document.html), "page") : NULL;
    ok = ok && (fresh_first
        ? images_load_external_priority_nodes(
              &f->document, &f->stylesheet, &f->images, &image, 1u, &f->budget,
              TWO_OWNERS_PAGE, TWO_OWNERS_PAGE, "unsafe-url", 8, 64u * 1024u,
              32u * 1024u, 1024u * 1024u, 1000, NULL, &f->session)
        : images_load_external(
              &f->document, &f->stylesheet, &visited, &f->budget,
              TWO_OWNERS_PAGE, TWO_OWNERS_PAGE, "unsafe-url", 8, 64u * 1024u,
              32u * 1024u, 1024u * 1024u, 1000, NULL, &f->session))
        && images_load_external(
              &f->document, &f->stylesheet, &f->images, &f->budget,
              TWO_OWNERS_PAGE, TWO_OWNERS_PAGE, "unsafe-url", 8, 64u * 1024u,
              32u * 1024u, 1024u * 1024u, 1000, NULL, &f->session);
    images_destroy(&visited);
    bool shared = ok && f->images.count == 2
        && f->images.items[0].pixels != NULL
        && f->images.items[0].pixels == f->images.items[1].pixels
        && f->images.items[0].owns_pixels && f->images.items[1].owns_pixels
        && f->images.stats.decoded_cache_hits >= 1u;
    f->page_entry = shared && f->images.items[1].is_background ? 0u : 1u;
    if (!shared) {
        FetchTraceReplayStats stats = {0};
        (void) fetch_trace_replay_stats(&stats);
        fprintf(stderr, "two owners sheets=%zu count=%zu hits=%zu failed=%zu "
                "duplicate=%zu replay='%s' requests=%zu served=%zu "
                "unmatched=%zu mismatch=%zu\n", sheets.loaded, f->images.count,
                f->images.stats.decoded_cache_hits, f->images.stats.failed,
                f->images.stats.duplicate, error, stats.request_count,
                stats.served_request_count, stats.unmatched_request_count,
                stats.request_shape_mismatch_count);
        for (size_t i = 0; i < f->images.count; i++)
            fprintf(stderr, " entry %zu pixels=%p owns=%d/%d encoded=%p bg=%d\n",
                    i, (void *) f->images.items[i].pixels,
                    f->images.items[i].owns_pixels,
                    f->images.items[i].owns_encoded,
                    (void *) f->images.items[i].encoded,
                    f->images.items[i].is_background);
    }
    return shared;
}

static bool two_owners_close(TwoOwnersFixture *f)
{
    if (f->replaying) fetch_trace_end();
    images_destroy(&f->images);
    stylesheet_document_resources_destroy(&f->resources);
    stylesheet_destroy(&f->stylesheet);
    document_destroy(&f->document);
    browser_session_destroy(&f->session);
    bool clean = f->budget.current == 0;
    if (!clean)
        fprintf(stderr, "two owners left %zu bytes\n", f->budget.current);
    if (f->installed) clean = budget_uninstall_lexbor(&f->budget) && clean;
    if (f->written) remove_stylesheet_replay(f->directory, 3);
    return clean;
}

static bool two_owners_evict(bool fresh_first)
{
    TwoOwnersFixture f;
    bool ok = two_owners_open(&f, fresh_first);
    size_t decoded = f.images.stats.decoded_bytes;
    if (ok) {
        uint32_t distances[2] = {0u, 0u};
        uint8_t remap[2] = {0};
        bool released = false;
        distances[f.page_entry] = 1u;
        ok = images_evict_farthest(&f.images, distances, 1u, SIZE_MAX,
                                   SIZE_MAX, remap, &released) == 1u
            && f.images.count == 1u && f.images.items[0].is_background
            && f.images.items[0].owns_pixels
            && f.images.items[0].pixels != NULL
            && f.images.stats.decoded_bytes == decoded - 64u * 64u * 4u;
        if (!ok) fprintf(stderr, "evicted decoded=%zu from %zu\n",
                         f.images.stats.decoded_bytes, decoded);
    }
    return two_owners_close(&f) && ok;
}

static bool test_evicting_one_of_two_lease_owners(void)
{
    return two_owners_evict(false);
}

static bool test_evicting_owner_of_a_fetched_response(void)
{
    return two_owners_evict(true);
}

/* An owner of pixels and markup, an alias of both, and a second lease on the
   pixels with no markup: a raster's fetched entry beside a decoded-cache one.
   Each removal must leave every retained pointer owned or held, and removing
   them all but the lease must release the markup. */
static bool test_evicted_markup_follows_its_own_alias(void)
{
    Budget budget;
    budget_init(&budget, MIB);
    ImageResources images = {.budget = &budget};
    unsigned char *pixels = budget_malloc(&budget, 16u);
    unsigned char *markup = budget_malloc(&budget, 8u);
    BrowserSharedBody *body = pixels == NULL ? NULL
        : browser_shared_body_take(&budget, pixels, 16u);
    bool ok = body != NULL && markup != NULL
        && images_reserve_capacity(&images, &budget, 3u);
    if (!ok) {
        browser_shared_body_release(body);
        budget_free(&budget, markup);
        images_destroy(&images);
        return false;
    }
    ImageResource owner = {
        .pixels = pixels, .pixel_body = body, .encoded = markup,
        .encoded_length = 8u, .width = 2, .height = 2,
        .source_width = 2, .source_height = 2,
        .owns_pixels = true, .owns_encoded = true
    };
    ImageResource alias = owner;
    alias.owns_pixels = alias.owns_encoded = false;
    ImageResource lease = owner;
    lease.encoded = NULL;
    lease.encoded_length = 0u;
    lease.owns_encoded = false;
    lease.pixel_body = browser_shared_body_retain(body);
    /* The lease comes first, so a search for any one sharer finds it. */
    images.items[0] = lease;
    images.items[1] = owner;
    images.items[2] = alias;
    images.count = 3u;
    images.stats.decoded_bytes = 32u;
    images.stats.encoded_bytes = 8u;
    uint32_t distances[3] = {0u, 1u, 0u};
    uint8_t remap[3] = {0};
    bool released = false;
    ok = images_evict_farthest(&images, distances, 1u, SIZE_MAX, SIZE_MAX,
                               remap, &released) == 1u
        && images.count == 2u
        && images.items[1].owns_encoded && images.items[1].encoded == markup
        && images.items[1].encoded[0] == markup[0]
        && images.stats.encoded_bytes == 8u;
    distances[0] = 0u;
    distances[1] = 1u;
    ok = ok && images_evict_farthest(&images, distances, 1u, SIZE_MAX,
                                     SIZE_MAX, remap, &released) == 1u
        && images.count == 1u && images.items[0].pixels == pixels
        && images.items[0].owns_pixels && images.stats.encoded_bytes == 0u;
    images_destroy(&images);
    return ok && budget.current == 0;
}

/* One owner of a 2 x 2 surface and an alias of it, in either order. */
static bool add_shared_surface(ImageResources *images, Budget *budget,
                               size_t at, bool owner_first)
{
    unsigned char *pixels = budget_malloc(budget, 16u);
    BrowserSharedBody *body = pixels == NULL ? NULL
        : browser_shared_body_take(budget, pixels, 16u);
    if (body == NULL) return false;
    ImageResource owner = {
        .pixels = pixels, .pixel_body = body, .width = 2, .height = 2,
        .source_width = 2, .source_height = 2, .owns_pixels = true
    };
    ImageResource alias = owner;
    alias.owns_pixels = false;
    alias.pixel_body = NULL;
    images->items[at] = owner_first ? owner : alias;
    images->items[at + 1u] = owner_first ? alias : owner;
    images->stats.decoded_bytes += 16u;
    return true;
}

/* A pixel-only alias must inherit the lease, not just the free bit. */
static bool test_refresh_pixel_lease(void)
{
    Budget budget;
    budget_init(&budget, MIB);
    ImageResources images = {.budget = &budget};
    if (!images_reserve_capacity(&images, &budget, 2u)) return false;
    lxb_dom_node_t owner = {0}, alias = {0};
    bool ok = true;
    for (unsigned i = 0; i < 2 && ok; ++i) {
        if (!add_shared_surface(&images, &budget, 0, i == 0)) return false;
        images.count = 2;
        images.items[i].node = &owner;
        images.items[1 - i].node = &alias;
        BrowserSharedBody *body = images.items[i].pixel_body;
        lxb_dom_node_t *removed = &owner;
        images_discard_nodes(&images, &removed, 1, 0);
        ok = images.count == 1 && images.items[0].owns_pixels
            && images.items[0].pixel_body == body && body->references == 1
            && images.stats.decoded_bytes == 16;
        if (!ok && images.count == 1) images.items[0].pixel_body = body;
        removed = &alias;
        images_discard_nodes(&images, &removed, 1, 0);
        ok = ok && !images.count && !images.stats.decoded_bytes;
    }
    images_destroy(&images);
    return ok && budget.current == 0;
}

/* Neither entry of a shared surface frees it alone, and none is needed for
   slots here: the surface goes whole, as far away as its nearest entry, and
   stays while anything must keep showing it. */
static bool test_eviction_takes_whole_surfaces(void)
{
    Budget budget;
    budget_init(&budget, MIB);
    ImageResources images = {.budget = &budget};
    bool ok = images_reserve_capacity(&images, &budget, 8u);
    for (size_t at = 0; ok && at < 8u; at += 2u)
        ok = add_shared_surface(&images, &budget, at, at != 2u);
    images.count = ok ? 8u : 0u;
    /* Its alias's position keeps the first surface; the fourth's alias cannot
       come back from its element at all. */
    images.items[7].is_background = true;
    /* A far owner, a near alias, then an evenly placed pair, then two kept. */
    uint32_t distances[8] = {100u, 10u, 50u, 50u, 200u, 0u, 300u, 300u};
    uint8_t remap[8] = {0};
    bool released = false;
    /* One surface meets the limit: the pair, not the far owner's. */
    ok = ok && images_evict_farthest(&images, distances, 0u, SIZE_MAX, 64u,
                                     remap, &released) == 2u
        && released && images.count == 6u && images.stats.decoded_bytes == 48u
        && remap[0] == 0u && remap[1] == 1u && remap[2] == IMAGE_EVICTED
        && remap[3] == IMAGE_EVICTED && remap[4] == 2u && remap[7] == 5u;
    uint32_t next[6] = {100u, 10u, 200u, 0u, 300u, 300u};
    ok = ok && images_evict_farthest(&images, next, 0u, SIZE_MAX, 40u,
                                     remap, &released) == 2u
        && released && images.count == 4u && images.stats.decoded_bytes == 32u;
    /* The rest may not go, whatever the limit. */
    uint32_t last[4] = {200u, 0u, 300u, 300u};
    ok = ok && images_evict_farthest(&images, last, 0u, SIZE_MAX, 1u,
                                     remap, &released) == 0u
        && !released && images.count == 4u && images.stats.decoded_bytes == 32u
        && images.items[0].owns_pixels && images.items[0].pixels != NULL
        && images.items[1].pixels == images.items[0].pixels
        && images.items[2].owns_pixels && images.items[2].pixels != NULL;
    images_destroy(&images);
    return ok && budget.current == 0;
}

/* Two lease owners return their own charges and all of the memory. Markup a
   retained entry shows goes to that entry and frees nothing, so it does not
   count toward the limit. */
static bool test_eviction_counts_leases_and_retained_markup(void)
{
    Budget budget;
    budget_init(&budget, MIB);
    ImageResources images = {.budget = &budget};
    unsigned char *pixels = budget_malloc(&budget, 16u);
    unsigned char *markup = budget_malloc(&budget, 8u);
    BrowserSharedBody *body = pixels == NULL ? NULL
        : browser_shared_body_take(&budget, pixels, 16u);
    bool ok = body != NULL && markup != NULL
        && images_reserve_capacity(&images, &budget, 3u);
    if (!ok) {
        browser_shared_body_release(body);
        budget_free(&budget, markup);
        images_destroy(&images);
        return false;
    }
    memset(markup, 'm', 8u);
    ImageResource owner = {
        .pixels = pixels, .pixel_body = body, .encoded = markup,
        .encoded_length = 8u, .width = 2, .height = 2,
        .source_width = 2, .source_height = 2,
        .owns_pixels = true, .owns_encoded = true
    };
    ImageResource lease = owner;
    lease.encoded = NULL;
    lease.encoded_length = 0u;
    lease.owns_encoded = false;
    lease.pixel_body = browser_shared_body_retain(body);
    /* Shows the markup and no pixels, so its surface is the markup. */
    ImageResource holder = {
        .encoded = markup, .encoded_length = 8u,
        .source_width = 2, .source_height = 2
    };
    images.items[0] = holder;
    images.items[1] = owner;
    images.items[2] = lease;
    images.count = 3u;
    images.stats.decoded_bytes = 32u;
    images.stats.encoded_bytes = 8u;
    uint32_t distances[3] = {0u, 5u, 5u};
    uint8_t remap[3] = {0};
    bool released = false;
    /* The markup is over its limit too, and the surface leaves regardless:
       only the markup stays behind, with its new owner. */
    ok = images_evict_farthest(&images, distances, 0u, 1u, 1u,
                               remap, &released) == 2u
        && released && images.count == 1u
        && images.stats.decoded_bytes == 0u && images.stats.encoded_bytes == 8u
        && images.items[0].owns_encoded && images.items[0].encoded == markup
        && images.items[0].encoded[0] == 'm';
    /* With no holder left at a distance of zero, it goes too. */
    uint32_t away[1] = {5u};
    ok = ok && images_evict_farthest(&images, away, 0u, 1u, 1u,
                                     remap, &released) == 1u
        && released && images.count == 0u && images.stats.encoded_bytes == 0u;
    images_destroy(&images);
    return ok && budget.current == 0;
}

/* The image's own surface is replaced, and the sheet's use keeps the old one. */
static bool test_replacing_one_of_two_lease_owners(void)
{
    TwoOwnersFixture f;
    bool ok = two_owners_open(&f, false);
    unsigned char *rgba = NULL;
    if (ok) {
        rgba = budget_malloc(&f.budget, 4u);
        ok = rgba != NULL && images_replace_with_decoded_surface(
            &f.images, &f.budget, f.images.items[f.page_entry].node,
            rgba, 1, 1);
        if (!ok) budget_free(&f.budget, rgba);
        ok = ok && f.images.items[1u - f.page_entry].owns_pixels;
    }
    return two_owners_close(&f) && ok;
}

/* A refresh of the image's node rebuilds its entry while the sheet's stays. */
static bool test_refreshing_one_of_two_lease_owners(void)
{
    TwoOwnersFixture f;
    bool ok = two_owners_open(&f, false);
    if (ok) {
        lxb_dom_node_t *image = f.images.items[f.page_entry].node;
        ok = images_refresh_external_nodes(
            &f.document, &f.stylesheet, &f.images, &image, 1u, &f.budget,
            TWO_OWNERS_PAGE, TWO_OWNERS_PAGE, "unsafe-url", 8, 64u * 1024u,
            32u * 1024u, 1024u * 1024u, 1000, NULL, &f.session);
    }
    return two_owners_close(&f) && ok;
}

static bool test_css_paint_layers_keep_distinct_resources(void)
{
    static const char html[] =
        "<!doctype html><style>#layers{display:block;width:20px;height:20px;"
        "background-image:"
        "url(\"data:image/svg+xml,%3Csvg xmlns='http://www.w3.org/2000/svg' width='1' height='1'%3E%3Crect width='1' height='1' fill='%23112233'/%3E%3C/svg%3E\"),"
        "url(\"data:image/svg+xml,%3Csvg xmlns='http://www.w3.org/2000/svg' width='2' height='1'%3E%3Crect width='2' height='1' fill='%23445566'/%3E%3C/svg%3E\");"
        "mask-image:"
        "url(\"data:image/svg+xml,%3Csvg xmlns='http://www.w3.org/2000/svg' width='3' height='1'%3E%3Crect width='3' height='1'/%3E%3C/svg%3E\"),"
        "url(\"data:image/svg+xml,%3Csvg xmlns='http://www.w3.org/2000/svg' width='4' height='1'%3E%3Crect width='4' height='1'/%3E%3C/svg%3E\")"
        "}</style><body><div id=layers></div></body>";
    Budget budget;
    budget_init(&budget, 8u * MIB);
    bool installed = budget_install_lexbor(&budget);
    PocDocument document = {0};
    Stylesheet stylesheet = {0};
    ImageResources images = {0};
    bool ok = installed
        && document_parse(&document, &budget, html, sizeof(html) - 1u, 17)
        && stylesheet_build(&stylesheet, &budget, &document, 480)
        && images_load_external(
            &document, &stylesheet, &images, &budget,
            "https://fixture.test/page", "https://fixture.test/page",
            "strict-origin-when-cross-origin", 8, 16384, 4096, 16384,
            1000, NULL, NULL);
    lxb_dom_node_t *node = ok ? find_element_id(
        lxb_dom_interface_node(document.html), "layers") : NULL;
    ComputedStyle style = node == NULL ? (ComputedStyle) {0}
        : style_for_node(&stylesheet, node, NULL);
    const StylePaintStack *paint = stylesheet_paint_stack(
        &stylesheet, computed_style_paint_stack_id(&style));
    ok = ok && paint != NULL && paint->backgrounds.count == 2
        && paint->masks.count == 2 && images.count == 4
        && images.stats.backgrounds_loaded == 2
        && images.stats.masks_loaded == 2;
    if (ok) {
        const ImageResource *bg0 = images_find_background_source(
            &images, node, style_paint_layer(&paint->backgrounds, 0)->image, PSEUDO_NONE);
        const ImageResource *bg1 = images_find_background_source(
            &images, node, style_paint_layer(&paint->backgrounds, 1)->image, PSEUDO_NONE);
        const ImageResource *mask0 = images_find_mask_source(
            &images, node, style_paint_layer(&paint->masks, 0)->image, PSEUDO_NONE);
        const ImageResource *mask1 = images_find_mask_source(
            &images, node, style_paint_layer(&paint->masks, 1)->image, PSEUDO_NONE);
        ok = bg0 != NULL && bg1 != NULL && mask0 != NULL && mask1 != NULL
            && bg0 != bg1 && mask0 != mask1
            && bg0->source_width == 1 && bg1->source_width == 2
            && mask0->source_width == 3 && mask1->source_width == 4;
    }
    if (!ok) {
        fprintf(stderr,
                "paint layers paint=%p bg=%u mask=%u count=%zu "
                "loaded=%zu backgrounds=%zu masks=%zu failed=%zu "
                "unsupported=%zu\n",
                (void *) paint,
                paint == NULL ? 0u : (unsigned) paint->backgrounds.count,
                paint == NULL ? 0u : (unsigned) paint->masks.count,
                images.count, images.stats.loaded,
                images.stats.backgrounds_loaded, images.stats.masks_loaded,
                images.stats.failed, images.stats.unsupported);
    }
    images_destroy(&images);
    stylesheet_destroy(&stylesheet);
    document_destroy(&document);
    bool clean = budget.current == 0;
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

static bool test_http_error_is_terminal(void)
{
    static const char html[] =
        "<!doctype html><link rel=stylesheet "
        "href='https://fixture.test/missing.css'><body>missing</body>";
    char replay_directory[256] = {0};
    bool replay_written = write_http_error_replay(
        replay_directory, sizeof(replay_directory));
    Budget budget;
    budget_init(&budget, 8u * MIB);
    bool installed = budget_install_lexbor(&budget);
    PocDocument document = {0};
    Stylesheet stylesheet = {0};
    StylesheetDocumentResources resources = {0};
    ExternalStylesheetStats stats = {0};
    bool replaying = false;
    bool ok = replay_written && installed
        && document_parse(&document, &budget, html, sizeof(html) - 1u, 17)
        && stylesheet_build(&stylesheet, &budget, &document, 480);
    size_t rules_before = stylesheet.count;
    if (ok) {
        char error[256] = {0};
        replaying = fetch_trace_replay_begin(
            replay_directory, error, sizeof(error));
        ok = replaying && stylesheets_load_external_tracked(
            &document, &stylesheet, &budget, "https://fixture.test/page",
            4, 4096, 4096, 1000, NULL, NULL, &resources, &stats);
    }
    ok = ok && stats.attempted == 1 && stats.loaded == 0
        && stats.failed == 1 && stats.terminal_failures == 1
        && stylesheet.count == rules_before && resources.count == 1
        && resources.items[0].state
               == STYLESHEET_DOCUMENT_RESOURCE_TERMINAL_FAILURE
        && stylesheet_document_resources_link_state(
               &resources, "https://fixture.test/page",
               "https://fixture.test/missing.css",
               strlen("https://fixture.test/missing.css"))
               == STYLESHEET_DOCUMENT_RESOURCE_TERMINAL_FAILURE;
    if (replaying) fetch_trace_end();
    stylesheet_document_resources_destroy(&resources);
    stylesheet_destroy(&stylesheet);
    document_destroy(&document);
    bool clean = budget.current == 0;
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    if (replay_written) remove_http_error_replay(replay_directory);
    return ok && clean;
}

static bool test_invalid_href_has_terminal_state(void)
{
    static const char html[] =
        "<!doctype html><link rel=stylesheet "
        "href='javascript:alert(1)'><body>invalid</body>";
    Budget budget;
    budget_init(&budget, 8u * MIB);
    bool installed = budget_install_lexbor(&budget);
    PocDocument document = {0};
    Stylesheet stylesheet = {0};
    StylesheetDocumentResources resources = {0};
    ExternalStylesheetStats stats = {0};
    bool ok = installed
        && document_parse(&document, &budget, html, sizeof(html) - 1u, 17)
        && stylesheet_build(&stylesheet, &budget, &document, 480)
        && stylesheets_load_external_tracked(
            &document, &stylesheet, &budget, "https://fixture.test/page",
            4, 4096, 4096, 1000, NULL, NULL, &resources, &stats)
        && stats.discovered == 1 && stats.attempted == 0
        && stats.failed == 1 && resources.count == 0
        && stylesheet_document_resources_link_state(
               &resources, "https://fixture.test/page",
               "javascript:alert(1)", strlen("javascript:alert(1)"))
               == STYLESHEET_DOCUMENT_RESOURCE_TERMINAL_FAILURE
        && stylesheet_document_resources_link_state(
               &resources, "https://fixture.test/page", NULL, 0)
               == STYLESHEET_DOCUMENT_RESOURCE_EMPTY;
    stylesheet_document_resources_destroy(&resources);
    stylesheet_destroy(&stylesheet);
    document_destroy(&document);
    bool clean = budget.current == 0;
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

static bool test_blocker_bypasses_fresh_cached_stylesheet(void)
{
    static const char html[] =
        "<!doctype html><link rel=stylesheet "
        "href='https://doubleclick.net/ad.css'><body>blocked</body>";
    static const char document_url[] = "https://publisher.example/page";
    static const char stylesheet_url[] = "https://doubleclick.net/ad.css";
    static const unsigned char cached_css[] = "body{display:none}";
    Budget budget;
    budget_init(&budget, 8u * MIB);
    bool installed = budget_install_lexbor(&budget);
    BrowserSession session = {0};
    ContentBlocker *blocker = NULL;
    PocDocument document = {0};
    Stylesheet stylesheet = {0};
    ExternalStylesheetStats stats = {0};
    bool ok = installed
        && browser_session_init(&session, &budget, 512u * 1024u)
        && (blocker = content_blocker_create(&budget)) != NULL
        && content_blocker_configure(
               blocker, CONTENT_BLOCKER_BASIC, NULL);
    if (ok) session.content_blocker = blocker;
    ok = ok && browser_session_cache_put_http(
            &session, stylesheet_url, cached_css, sizeof(cached_css) - 1u,
            NULL, NULL, "text/css", "max-age=3600", NULL,
            tilefinch_platform_monotonic_time_ns())
        && browser_session_cache_set_response_provenance(
            &session, stylesheet_url, stylesheet_url, "")
        && document_parse(&document, &budget, html, sizeof(html) - 1u, 17)
        && stylesheet_build(&stylesheet, &budget, &document, 480)
        && stylesheets_load_external_with_context(
            &document, &stylesheet, &budget, document_url, document_url,
            "", 4, 4096, 4096, 50, NULL, &session, &stats)
        && stats.cache_hits == 0 && stats.loaded == 0 && stats.failed == 1;
    stylesheet_destroy(&stylesheet);
    document_destroy(&document);
    session.content_blocker = NULL;
    content_blocker_destroy(blocker);
    browser_session_destroy(&session);
    bool clean = budget.current == 0;
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

/* A CORS-authorized response is scoped to the requesting origin and
   credentials mode. It must not become a generic URL-only cache entry. */
static bool test_cors_stylesheet_uses_partitioned_resource_cache(void)
{
    static const char document_url[] = "https://publisher.example/page";
    static const char document_origin[] = "https://publisher.example";
    static const char stylesheet_url[] = "https://cdn.example/private.css";
    static const char css[] = "body{color:#123456}";
    static const char html[] =
        "<!doctype html><link rel=stylesheet crossorigin=use-credentials "
        "href='https://cdn.example/private.css'><body>private</body>";
    char directory[128] = "/tmp/tilefinch-cors-cache-XXXXXX";
    bool fixture = mkdtemp(directory) != NULL;
    char body_path[192] = {0}, meta_path[192] = {0}, clock_path[192] = {0};
    if (fixture) {
        fixture = snprintf(body_path, sizeof(body_path), "%s/0000.body",
                           directory) > 0
            && snprintf(meta_path, sizeof(meta_path), "%s/0000.meta",
                        directory) > 0
            && snprintf(clock_path, sizeof(clock_path), "%s/trace.meta",
                        directory) > 0;
    }
    FILE *body = fixture ? fopen(body_path, "wb") : NULL;
    fixture = body != NULL
        && fwrite(css, 1, sizeof(css) - 1u, body) == sizeof(css) - 1u
        && fclose(body) == 0;
    FILE *meta = fixture ? fopen(meta_path, "wb") : NULL;
    fixture = meta != NULL && fprintf(
        meta,
        "psp-http-trace=10\n"
        "cookie-values=redacted\n"
        "method=GET\nurl=%s\nlogical-request-url=%s\nsuccess=1\n"
        "async-delay-pumps=0\nexternal-cancel=0\n"
        "transport-timeout=0\nredirect-origin-tainted=0\nerror=\n"
        "request-body-length=0\n"
        "request-body-hash=cbf29ce484222325\n"
        "request-content-type=\nrequest-cookie-bytes=10\n"
        "request-has-cf-clearance=0\nrequest-extra-header-bytes=0\n"
        "request-extra-header-shape=\nrequest-allow-http-errors=0\n"
        "request-enforce-cors=1\n"
        "request-redirect-same-origin-only=0\n"
        "request-cors-cached-response-validated=0\n"
        "request-if-none-match=\nrequest-if-modified-since=\n"
        "request-referer=%s\nrequest-origin=%s\n"
        "request-accept=text/css,*/*;q=0.1\n"
        "request-sec-fetch-dest=style\nrequest-sec-fetch-mode=cors\n"
        "request-sec-fetch-site=cross-site\n"
        "request-send-client-hints=0\nrequest-client-hint-tokens=\n"
        "request-client-hint-origin=\nrequest-send-low-client-hints=0\n"
        "request-sec-fetch-user=0\nrequest-upgrade-insecure=0\n"
        "request-user-agent=" TILEFINCH_BROWSER_USER_AGENT "\n"
        "request-diagnostic-mobile-safari=0\nrequest-credentials=0\n"
        "request-credential-origin=%s\nrequest-initiator-url=%s\n"
        "request-referrer-source=%s\nrequest-referrer-policy=unsafe-url\n"
        "status=200\nlength=%zu\nresponse-body-hash=%016llx\n"
        "effective-url=%s\ncontent-type=text/css\netag=\n"
        "last-modified=\ncf-mitigated=\naccept-ch=\ncritical-ch=\n"
        "server=fixture\ncf-ray=\n"
        "response-referrer-policy-metadata-valid=1\n"
        "response-referrer-policy-present=0\n"
        "response-referrer-policy=\n"
        "response-security-headers-truncated=0\n"
        "response-header-count=4\n"
        "set-cookie-count=0\nresponse-header-0=content-type: text/css\n"
        "response-header-1=cache-control: max-age=3600\n"
        "response-header-2=access-control-allow-origin: %s\n"
        "response-header-3=access-control-allow-credentials: true\n",
        stylesheet_url, stylesheet_url, document_url, document_origin,
        document_url, document_url, document_url,
        sizeof(css) - 1u,
        (unsigned long long) stylesheet_replay_body_hash(
            css, sizeof(css) - 1u),
        stylesheet_url, document_origin) > 0
        && fclose(meta) == 0;
    FILE *clock = fixture ? fopen(clock_path, "wb") : NULL;
    fixture = clock != NULL
        && fprintf(clock,
                   "psp-http-trace-clock=1\norigin-ms=1000\n"
                   "capture-complete=yes\nrecord-count=1\n") > 0
        && fclose(clock) == 0;

    Budget budget;
    budget_init(&budget, 8u * MIB);
    bool installed = budget_install_lexbor(&budget);
    BrowserSession session = {0};
    PocDocument document = {0};
    Stylesheet stylesheet = {0};
    ExternalStylesheetStats stats = {0};
    bool replaying = false;
    bool ok = fixture && installed
        && browser_session_init(&session, &budget, 512u * 1024u)
        /* This test exercises the resource-cache partition, not the default
           third-party-cookie block. Opt into its compatibility exception so
           the credentialed replay keeps the pre-existing request shape. */
        && browser_session_set_third_party_cookie_site_allowed(
               &session, document_url, true)
        && browser_session_cookie_set_http(
               &session, stylesheet_url,
               "sid=secret; Secure; SameSite=None")
        && document_parse(&document, &budget, html, sizeof(html) - 1u, 17)
        && stylesheet_build(&stylesheet, &budget, &document, 480);
    if (ok) {
        char error[256] = {0};
        replaying = fetch_trace_replay_begin(directory, error, sizeof(error));
        ok = replaying && stylesheets_load_external_with_context(
            &document, &stylesheet, &budget, document_url, document_url,
            "unsafe-url", 4, 4096, 4096, 1000, NULL, &session, &stats);
    }
    TilefinchRequestContext resource_context = {
        .target_url = stylesheet_url,
        .initiator_url = document_url,
        .top_level_url = document_url,
        .method = "GET",
        .mode = TILEFINCH_REQUEST_MODE_CORS,
        .credentials = TILEFINCH_CREDENTIALS_INCLUDE,
        .destination = TILEFINCH_DESTINATION_STYLE
    };
    const BrowserCacheEntry *cached = NULL;
    ok = ok && stats.loaded == 1
        && browser_session_cache_lookup(&session, stylesheet_url) == NULL
        && browser_session_cache_match_resource(
               &session, stylesheet_url, &resource_context,
               tilefinch_platform_monotonic_time_ns(), &cached)
               == BROWSER_CACHE_FRESH
        && cached != NULL && cached->resource_grant_valid
        && cached->resource_grant.cors_validated;
    if (replaying) fetch_trace_end();
    stylesheet_destroy(&stylesheet);
    document_destroy(&document);
    browser_session_destroy(&session);
    bool clean = budget.current == 0;
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    (void) unlink(body_path);
    (void) unlink(meta_path);
    (void) unlink(clock_path);
    if (fixture) (void) rmdir(directory);
    return ok && clean;
}

/* The raw preload scanner and the ordered loader must agree on CORS mode.
   Otherwise a successful speculative response is thrown away and fetched a
   second time at the parser's first stylesheet checkpoint. */
static bool test_cors_stylesheet_reuses_document_preload(void)
{
    static const char page[] = "https://publisher.example/page";
    static const char url[] = "https://cdn.example/theme.css";
    static const char css[] = "#probe{display:flex;color:#123456}";
    static const char html[] =
        "<!doctype html><link rel=stylesheet crossorigin=anonymous "
        "href='https://cdn.example/theme.css'>"
        "<body id=probe>preloaded</body>";
    Budget budget;
    budget_init(&budget, 8u * MIB);
    bool installed = budget_install_lexbor(&budget);
    PocDocument document = {0};
    Stylesheet stylesheet = {0};
    StylesheetDocumentResources resources = {.budget = &budget};
    ExternalStylesheetStats stats = {0};
    unsigned char *bytes = budget_malloc(
        &budget, sizeof(css) - 1u);
    if (bytes != NULL) memcpy(bytes, css, sizeof(css) - 1u);
    BrowserSharedBody *body = browser_shared_body_take(
        &budget, bytes, sizeof(css) - 1u);
    if (body == NULL) budget_free(&budget, bytes);
    bool ok = installed && body != NULL
        && stylesheet_document_resources_retain(
               &resources, url, url, "", body, sizeof(css) - 1u, true,
               TILEFINCH_CREDENTIALS_SAME_ORIGIN, NULL)
        && document_parse(&document, &budget, html, sizeof(html) - 1u, 17)
        && stylesheet_build(&stylesheet, &budget, &document, 480)
        && stylesheets_load_external_tracked_with_context(
               &document, &stylesheet, &budget, page, page, "", 4, 4096,
               4096, 1000, NULL, NULL, &resources, &stats);
    lxb_dom_node_t *probe = ok ? find_element_id(
        lxb_dom_interface_node(document.html), "probe") : NULL;
    ComputedStyle style = probe == NULL ? (ComputedStyle) {0}
        : style_for_node(&stylesheet, probe, NULL);
    ok = ok && stats.attempted == 1 && stats.loaded == 1
        && stats.failed == 0 && stats.cache_hits == 1
        && stats.retained_body_hits == 1 && style.display == DISPLAY_FLEX
        && style.color == 0x123456;
    browser_shared_body_release(body);
    stylesheet_document_resources_destroy(&resources);
    stylesheet_destroy(&stylesheet);
    document_destroy(&document);
    bool clean = budget.current == 0;
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

/* A sandboxed direct child keeps its nominal URL for resolving and
   referrers, but that URL must not become request or canvas authority. The
   same-host style and image therefore emit cross-site metadata, bypass the
   tuple-origin resource cache, and leave network pixels origin-unclean. */
static bool test_opaque_origin_resource_authority(void)
{
    static const char document_url[] = "https://opaque.example/frame";
    static const char top_level_url[] = "https://top.example/page";
    static const char stylesheet_url[] = "https://opaque.example/frame.css";
    static const char image_url[] = "https://opaque.example/private.svg";
    static const char css[] = "#target{color:#123456}";
    static const char svg[] =
        "<svg xmlns='http://www.w3.org/2000/svg' width='1' height='1'>"
        "<rect width='1' height='1' fill='#123456'/></svg>";
    static const char html[] =
        "<!doctype html><link rel=stylesheet href=/frame.css>"
        "<body id=target><img src=/private.svg></body>";
    static const char image_accept[] =
#if defined(TILEFINCH_DISABLE_GIF)
        "image/png,image/jpeg,image/webp,image/svg+xml,image/*;q=0.8,"
        "*/*;q=0.5";
#else
        "image/png,image/jpeg,image/gif,image/webp,image/svg+xml,"
        "image/*;q=0.8,*/*;q=0.5";
#endif
    static const StylesheetReplayRecord replay[] = {
        {
            .url = stylesheet_url,
            .body = css,
            .effective_url = stylesheet_url,
            .request_referer = document_url,
            .request_sec_fetch_site = "cross-site",
            .request_credential_origin = document_url,
            .request_initiator_url = document_url,
            .request_referrer_source = document_url,
            .request_referrer_policy = "unsafe-url",
            .response_cache_control = "max-age=3600",
            .status = 200
        },
        {
            .url = image_url,
            .body = svg,
            .effective_url = image_url,
            .content_type = "image/svg+xml",
            .request_accept = image_accept,
            .request_sec_fetch_dest = "image",
            .request_sec_fetch_mode = "no-cors",
            .request_referer = document_url,
            .request_sec_fetch_site = "cross-site",
            .request_credential_origin = document_url,
            .request_initiator_url = document_url,
            .request_referrer_source = document_url,
            .request_referrer_policy = "unsafe-url",
            .response_cache_control = "max-age=3600",
            .status = 200,
            .request_send_low_client_hints = true
        }
    };
    char replay_directory[128] = {0};
    bool replay_written = write_stylesheet_replay(
        replay_directory, replay, sizeof(replay) / sizeof(replay[0]));
    Budget budget;
    budget_init(&budget, 8u * MIB);
    bool installed = budget_install_lexbor(&budget);
    BrowserSession session = {0};
    PocDocument document = {0};
    Stylesheet stylesheet = {0};
    StylesheetDocumentResources resources = {
        .top_level_url = top_level_url
    };
    ImageResources images = {.top_level_url = top_level_url};
    ExternalStylesheetStats stylesheet_stats = {0};
    FetchTraceReplayStats replay_stats = {0};
    bool replaying = false;
    char replay_error[256] = {0};
    bool ok = replay_written && installed
        && browser_session_init(&session, &budget, 512u * 1024u)
        && document_parse(&document, &budget, html, sizeof(html) - 1u, 17)
        && stylesheet_build(&stylesheet, &budget, &document, 480);
    if (ok) {
        replaying = fetch_trace_replay_begin(
            replay_directory, replay_error, sizeof(replay_error));
        ok = replaying
            && stylesheets_load_external_tracked_with_origin_context(
                &document, &stylesheet, &budget, document_url, document_url,
                "unsafe-url", true, 4, 4096, 4096, 1000, NULL, &session,
                &resources, &stylesheet_stats)
            && images_load_external_with_origin_context(
                &document, &stylesheet, &images, &budget, document_url,
                document_url, "unsafe-url", true, 4, 4096, 4096, 4096,
                1000, NULL, &session)
            && fetch_trace_replay_stats(&replay_stats);
    }
    lxb_dom_node_t *target = document.html == NULL ? NULL : find_element_id(
        lxb_dom_interface_node(document.html), "target");
    ComputedStyle style = target == NULL ? (ComputedStyle) {0}
        : style_for_node(&stylesheet, target, NULL);
    TilefinchRequestContext nominal_style = {
        .target_url = stylesheet_url,
        .initiator_url = document_url,
        .top_level_url = top_level_url,
        .method = "GET",
        .mode = TILEFINCH_REQUEST_MODE_NO_CORS,
        .credentials = TILEFINCH_CREDENTIALS_INCLUDE,
        .destination = TILEFINCH_DESTINATION_STYLE
    };
    TilefinchRequestContext nominal_image = nominal_style;
    nominal_image.target_url = image_url;
    nominal_image.destination = TILEFINCH_DESTINATION_IMAGE;
    const BrowserCacheEntry *cached = NULL;
    bool no_nominal_cache = ok
        && browser_session_cache_match_resource(
               &session, stylesheet_url, &nominal_style,
               tilefinch_platform_monotonic_time_ns(), &cached)
               == BROWSER_CACHE_MISS
        && cached == NULL
        && browser_session_cache_match_resource(
               &session, image_url, &nominal_image,
               tilefinch_platform_monotonic_time_ns(), &cached)
               == BROWSER_CACHE_MISS
        && cached == NULL;
    ok = no_nominal_cache
        && resources.request_authority_bound && resources.initiator_opaque
        && images.request_authority_bound && images.initiator_opaque
        && stylesheet_stats.loaded == 1 && style.color == 0x123456
        && images.stats.loaded == 1 && images.count == 1
        && images.items[0].cross_origin
        && replay_stats.request_count == 2
        && replay_stats.matched_request_count == 2
        && replay_stats.served_request_count == 2
        && replay_stats.request_shape_mismatch_count == 0;
    if (!ok) {
        fprintf(stderr,
                "opaque resources replay='%s' style=%zu/%06x image=%zu/%zu/"
                "%d authority=%d/%d cache=%d requests=%zu/%zu mismatch=%zu\n",
                replay_error, stylesheet_stats.loaded, (unsigned) style.color,
                images.stats.loaded, images.count,
                images.count == 0 ? 0 : images.items[0].cross_origin,
                resources.initiator_opaque, images.initiator_opaque,
                no_nominal_cache, replay_stats.request_count,
                replay_stats.matched_request_count,
                replay_stats.request_shape_mismatch_count);
    }
    if (replaying) fetch_trace_end();
    images_destroy(&images);
    stylesheet_document_resources_destroy(&resources);
    stylesheet_destroy(&stylesheet);
    document_destroy(&document);
    browser_session_destroy(&session);
    bool clean = budget.current == 0;
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    if (replay_written) remove_stylesheet_replay(
        replay_directory, sizeof(replay) / sizeof(replay[0]));
    return ok && clean;
}

static bool test_stylesheet_pressure_omits_optional_sheet(void)
{
    static const char html[] =
        "<!doctype html><link rel=stylesheet "
        "href='https://fixture.test/layout.css'>"
        "<body id=probe class=external-flex>readable fallback</body>";
    Budget budget;
    budget_init(&budget, 8u * MIB);
    bool installed = budget_install_lexbor(&budget);
    PocDocument document = {0};
    Stylesheet stylesheet = {0};
    StylesheetDocumentResources resources = {0};
    ExternalStylesheetStats stats = {0};
    bool replaying = false;
    bool ok = installed
        && document_parse(&document, &budget, html, sizeof(html) - 1u, 17)
        && stylesheet_build(&stylesheet, &budget, &document, 480);
    size_t original_limit = budget.limit;
    if (ok) {
        /* Less than the parse reserve remains, but enough space is present
           for the bounded loader itself and a usable default cascade. */
        budget.limit = budget.current + 2u * MIB;
        replaying = begin_layout_css_replay();
        ok = replaying && stylesheets_load_external_tracked(
            &document, &stylesheet, &budget, "https://fixture.test/page",
            4, 4096, 4096, 1000, NULL, NULL, &resources, &stats);
        budget.limit = original_limit;
    }
    lxb_dom_node_t *probe = ok ? find_element_id(
        lxb_dom_interface_node(document.html), "probe") : NULL;
    ComputedStyle style = probe == NULL ? (ComputedStyle) {0}
        : style_for_node(&stylesheet, probe, NULL);
    ok = ok && stats.skipped_pressure == 1 && stats.failed == 0
        && style.display != DISPLAY_FLEX
        && budget.pressure[BUDGET_PRESSURE_STYLESHEET].decisions >= 1;
    if (!ok) {
        fprintf(stderr,
                "stylesheet pressure fallback skipped=%zu failed=%zu "
                "display=%d decisions=%zu current=%zu limit=%zu\n",
                stats.skipped_pressure, stats.failed, style.display,
                budget.pressure[BUDGET_PRESSURE_STYLESHEET].decisions,
                budget.current, budget.limit);
    }
    if (replaying) fetch_trace_end();
    stylesheet_document_resources_destroy(&resources);
    stylesheet_destroy(&stylesheet);
    document_destroy(&document);
    bool clean = budget.current == 0;
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

static bool resource_publication_attempt(size_t refusal_after,
                                         size_t *attempts)
{
    static const char html[] =
        "<!doctype html><link rel=stylesheet "
        "href='https://fixture.test/layout.css'>"
        "<body id=probe class=external-flex>readable</body>";
    Budget budget;
    budget_init(&budget, 8u * MIB);
    bool installed = budget_install_lexbor(&budget);
    PocDocument document = {0};
    Stylesheet stylesheet = {0};
    StylesheetDocumentResources resources = {0};
    ExternalStylesheetStats stats = {0};
    bool replaying = false;
    bool ok = installed
        && document_parse(&document, &budget, html, sizeof(html) - 1u, 17)
        && stylesheet_build(&stylesheet, &budget, &document, 480);
    if (ok) replaying = begin_layout_css_replay();
    ok = ok && replaying;
    if (ok) {
        budget_inject_failure_after(&budget, refusal_after);
        bool loaded = stylesheets_load_external_tracked(
            &document, &stylesheet, &budget, "https://fixture.test/page",
            4, 4096, 4096, 1000, NULL, NULL, &resources, &stats);
        size_t counted = SIZE_MAX - budget.failure_injection_countdown;
        size_t refusals = budget.injected_failure_count;
        budget_clear_failure_injection(&budget);
        lxb_dom_node_t *probe = document.html == NULL ? NULL
            : find_element_id(lxb_dom_interface_node(document.html), "probe");
        ok = probe != NULL;
        if (loaded && ok) {
            ComputedStyle style = style_for_node(&stylesheet, probe, NULL);
            ok = style.display != DISPLAY_NONE;
        }
        if (refusal_after == SIZE_MAX) {
            *attempts = counted;
            ok = ok && loaded && stats.loaded == 1u && *attempts > 0u
                && *attempts < 128u;
        } else {
            /* Optional resource refusal may report a usable, unstyled page
               or fail the transaction; both must release all ownership. */
            ok = ok && refusals == 1u;
        }
    }
    if (replaying) fetch_trace_end();
    stylesheet_document_resources_destroy(&resources);
    stylesheet_destroy(&stylesheet);
    document_destroy(&document);
    ok = ok && budget.current == 0u;
    if (installed) ok = budget_uninstall_lexbor(&budget) && ok;
    return ok;
}

static bool test_fetched_stylesheet_publication_refusal_sweep(void)
{
    size_t attempts = 0u;
    if (!resource_publication_attempt(SIZE_MAX, &attempts)) return false;
    for (size_t point = 0u; point < attempts; point++) {
        size_t ignored = 0u;
        if (!resource_publication_attempt(point, &ignored)) {
            fprintf(stderr, "resource publication refusal %zu/%zu failed\n",
                    point, attempts);
            return false;
        }
    }
    /* A fresh publication after the entire refusal sweep must still work. */
    size_t ignored = 0u;
    return resource_publication_attempt(SIZE_MAX, &ignored);
}

static bool redirected_publication_attempt(const char *replay_directory,
                                           size_t refusal_after,
                                           size_t *attempts)
{
    static const char html[] =
        "<!doctype html><link rel=stylesheet "
        "href='https://fixture.test/start.css'><body>retained</body>";
    static const char page[] = "https://document.example/page";
    static const char requested[] = "https://fixture.test/start.css";
    static const char final[] = "https://cdn.example/final.css";
    Budget budget;
    budget_init(&budget, 8u * MIB);
    bool installed = budget_install_lexbor(&budget);
    PocDocument document = {0};
    Stylesheet sheet = {0};
    StylesheetDocumentResources resources = {0};
    ExternalStylesheetStats stats = {0};
    bool replaying = false;
    bool ok = installed
        && document_parse(&document, &budget, html, sizeof(html) - 1u, 17)
        && stylesheet_build(&sheet, &budget, &document, 480);
    if (ok) {
        char error[256] = {0};
        replaying = fetch_trace_replay_begin(
            replay_directory, error, sizeof(error));
        ok = replaying;
    }
    if (ok) {
        budget_inject_failure_after(&budget, refusal_after);
        bool loaded = stylesheets_load_external_tracked_with_context(
            &document, &sheet, &budget, page, page, "unsafe-url",
            4u, 4096u, 4096u, 1000, NULL, NULL, &resources, &stats);
        size_t counted = SIZE_MAX - budget.failure_injection_countdown;
        size_t refusals = budget.injected_failure_count;
        budget_clear_failure_injection(&budget);
        if (refusal_after == SIZE_MAX) {
            *attempts = counted;
            ok = loaded && stats.loaded == 1u
                && *attempts > 0u && *attempts < 128u;
        } else {
            ok = refusals == 1u;
        }
        for (size_t i = 0u; i < resources.count; i++) {
            const StylesheetDocumentResource *entry = &resources.items[i];
            if (entry->url == NULL || strcmp(entry->url, requested) != 0)
                continue;
            ok = ok && (entry->response_provenance_known
                ? entry->response_url != NULL
                  && strcmp(entry->response_url, final) == 0
                  && strcmp(entry->response_referrer_policy,
                            "no-referrer") == 0
                : entry->response_url == NULL
                  && entry->response_referrer_policy[0] == '\0');
            if (refusal_after == SIZE_MAX)
                ok = ok && entry->response_provenance_known;
        }
    }
    if (replaying) fetch_trace_end();
    stylesheet_document_resources_destroy(&resources);
    stylesheet_destroy(&sheet);
    document_destroy(&document);
    ok = ok && budget.current == 0u;
    if (installed) ok = budget_uninstall_lexbor(&budget) && ok;
    return ok;
}

static bool test_redirected_publication_refusal_sweep(void)
{
    static const char page[] = "https://document.example/page";
    static const StylesheetReplayRecord replay[] = {{
        .url = "https://fixture.test/start.css",
        .body = "body{color:#123456}",
        .effective_url = "https://cdn.example/final.css",
        .request_referer = page,
        .request_sec_fetch_site = "cross-site",
        .request_credential_origin = page,
        .request_initiator_url = page,
        .request_referrer_source = page,
        .request_referrer_policy = "unsafe-url",
        .response_referrer_policy = "no-referrer",
        .response_cache_control = "max-age=3600",
        .status = 200
    }};
    char replay_directory[128] = {0};
    if (!write_stylesheet_replay(replay_directory, replay, 1u)) return false;
    size_t attempts = 0u;
    bool ok = redirected_publication_attempt(
        replay_directory, SIZE_MAX, &attempts);
    for (size_t point = 0u; ok && point < attempts; point++) {
        size_t ignored = 0u;
        ok = redirected_publication_attempt(replay_directory, point, &ignored);
        if (!ok) fprintf(stderr, "redirected publication refusal %zu failed\n",
                         point);
    }
    size_t ignored = 0u;
    if (ok) ok = redirected_publication_attempt(
        replay_directory, SIZE_MAX, &ignored);
    remove_stylesheet_replay(replay_directory, 1u);
    return ok;
}

static bool test_resource_ledger_url_and_provenance_refusals(void)
{
    static const char requested[] = "https://fixture.test/start.css";
    static const char redirected[] = "https://cdn.example/final.css";
    Budget budget;
    budget_init(&budget, 8u * MIB);
    StylesheetDocumentResources resources = {.budget = &budget};
    budget_inject_failure_after(&budget, 0u);
    bool retained = stylesheet_document_resources_retain(
        &resources, requested, requested, "no-referrer", NULL, 0u,
        false, TILEFINCH_CREDENTIALS_INCLUDE, NULL);
    bool ok = !retained && budget.injected_failure_count == 1u
        && resources.count == 0u && budget.current == 0u;
    budget_clear_failure_injection(&budget);
    ok = ok && stylesheet_document_resources_retain(
        &resources, requested, requested, "no-referrer", NULL, 0u,
        false, TILEFINCH_CREDENTIALS_INCLUDE, NULL)
        && resources.count == 1u
        && resources.items[0].response_provenance_known;
    budget_inject_failure_after(&budget, 0u);
    retained = stylesheet_document_resources_retain(
        &resources, requested, redirected, "no-referrer", NULL, 0u,
        false, TILEFINCH_CREDENTIALS_INCLUDE, NULL);
    ok = ok && !retained && budget.injected_failure_count == 2u
        && resources.count == 1u
        && !resources.items[0].response_provenance_known
        && resources.items[0].response_url == NULL
        && resources.items[0].response_referrer_policy[0] == '\0';
    budget_clear_failure_injection(&budget);
    ok = ok && stylesheet_document_resources_retain(
        &resources, requested, redirected, "no-referrer", NULL, 0u,
        false, TILEFINCH_CREDENTIALS_INCLUDE, NULL)
        && resources.items[0].response_provenance_known
        && resources.items[0].response_url != NULL
        && strcmp(resources.items[0].response_url, redirected) == 0;
    stylesheet_document_resources_destroy(&resources);
    return ok && budget.current == 0u;
}

/* Synthetic sheet shapes: many short rules, long selector lists sharing a
   declaration block, a :root block of custom properties (unused ones are
   dropped at parse), rules nested in matching @media blocks, and rules whose
   declarations are all distinct. */
enum {
    SHEET_SHORT_RULES,
    SHEET_LONG_RULES,
    SHEET_CUSTOM_PROPERTIES,
    SHEET_MEDIA_RULES,
    SHEET_UNIQUE_DECLARATIONS,
    SHEET_SHAPE_COUNT
};

static char *synthetic_sheet_page(int shape, size_t count, size_t *length,
                                  size_t *css_offset, size_t *css_length)
{
    static const char head[] = "<!doctype html><style>";
    static const char tail[] =
        "</style><body><div class=card-1><span id=probe "
        "class='container__title-text r1 m1'>probe</span></div></body>";
    size_t capacity = sizeof(head) + sizeof(tail) + count * 400u + 64u;
    char *html = malloc(capacity);
    if (html == NULL) return NULL;
    size_t at = (size_t) snprintf(html, capacity, "%s", head);
    *css_offset = at;
    if (shape == SHEET_CUSTOM_PROPERTIES) {
        at += (size_t) snprintf(html + at, capacity - at, ":root{");
    }
    for (size_t i = 0; i < count && at < capacity; i++) {
        int written = 0;
        switch (shape) {
        case SHEET_SHORT_RULES:
            written = snprintf(html + at, capacity - at,
                               ".r%zu{color:#123456}\n", i + 1u);
            break;
        case SHEET_LONG_RULES:
            written = snprintf(
                html + at, capacity - at,
                ".card-%zu .container__headline-text--emphasis>a:hover,"
                ".card-%zu .container__title-text,"
                ".card-%zu .container__item--type-section .link{"
                "color:#123456;font-weight:700;text-decoration:underline;"
                "letter-spacing:.01em;margin:0 0 4px;padding:2px 4px;"
                "line-height:1.25;display:block;"
                "border-bottom:1px solid #ccc;font-size:15px}\n",
                i + 1u, i + 1u, i + 1u);
            break;
        case SHEET_CUSTOM_PROPERTIES:
            written = snprintf(html + at, capacity - at,
                               "--token-color-%zu:#%06zx;", i, i & 0xffffffu);
            break;
        case SHEET_MEDIA_RULES:
            written = snprintf(html + at, capacity - at,
                               "@media (max-width:600px){.m%zu{display:flex;"
                               "gap:4px}}\n", i + 1u);
            break;
        default:
            written = snprintf(
                html + at, capacity - at,
                ".u%zu a,.u%zu b{color:#%06zx;margin:%zupx %zupx;"
                "padding:%zupx;width:%zupx;height:%zupx;font-size:%zupx;"
                "line-height:%zupx;border:%zupx solid #%06zx;z-index:%zu}\n",
                i, i, i & 0xffffffu, i % 97u, i % 89u, i % 83u, i % 79u,
                i % 73u, i % 71u + 8u, i % 67u + 9u, i % 7u,
                (i * 7u) & 0xffffffu, i);
            break;
        }
        if (written < 0) {
            free(html);
            return NULL;
        }
        at += (size_t) written;
    }
    if (shape == SHEET_CUSTOM_PROPERTIES && at < capacity) {
        at += (size_t) snprintf(html + at, capacity - at, "}");
    }
    *css_length = at - *css_offset;
    if (at < capacity) {
        at += (size_t) snprintf(html + at, capacity - at, "%s", tail);
    }
    if (at >= capacity) {
        free(html);
        return NULL;
    }
    *length = at;
    return html;
}

/* Style bytes that loading the page's author CSS retains once the rule
   index exists, the cost admission must bound. */
static bool synthetic_sheet_style_bytes(const char *html, size_t length,
                                        size_t *style_bytes)
{
    Budget budget;
    budget_init(&budget, 64u * MIB);
    bool installed = budget_install_lexbor(&budget);
    PocDocument document = {0};
    Stylesheet stylesheet = {0};
    StylesheetDocumentResources resources = {0};
    ExternalStylesheetStats stats = {0};
    bool ok = installed
        && document_parse(&document, &budget, html, length, 4096)
        && stylesheet_build(&stylesheet, &budget, &document, 480);
    size_t before = budget.categories[BUDGET_CATEGORY_STYLE].current;
    ok = ok && stylesheets_load_external_tracked(
        &document, &stylesheet, &budget, "https://fixture.test/page",
        4, 4096, 4096, 1000, NULL, NULL, &resources, &stats);
    lxb_dom_node_t *probe = ok ? find_element_id(
        lxb_dom_interface_node(document.html), "probe") : NULL;
    if (probe != NULL) (void) style_for_node(&stylesheet, probe, NULL);
    size_t after = budget.categories[BUDGET_CATEGORY_STYLE].current;
    ok = ok && probe != NULL && stats.skipped_pressure == 0
        && budget.failure_count == 0;
    *style_bytes = after > before ? after - before : 0;
    stylesheet_document_resources_destroy(&resources);
    stylesheet_destroy(&stylesheet);
    document_destroy(&document);
    bool clean = budget.current == 0;
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

static bool test_stylesheet_cost_estimate_bounds_parsed_cost(void)
{
    static const size_t counts[] = {300u, 3000u, 12000u};
    bool ok = true;
    for (int shape = 0; ok && shape < SHEET_SHAPE_COUNT; shape++) {
        for (size_t c = 0; ok && c < sizeof(counts) / sizeof(counts[0]);
             c++) {
            size_t length = 0, css_offset = 0, css_length = 0;
            char *html = synthetic_sheet_page(shape, counts[c], &length,
                                              &css_offset, &css_length);
            size_t retained = 0;
            ok = html != NULL
                && synthetic_sheet_style_bytes(html, length, &retained);
            size_t estimate = html == NULL ? 0
                : stylesheet_source_cost_estimate(html + css_offset,
                                                  css_length);
            /* An upper bound for every shape. Long real-world rules are
               not over-reserved the way the former 3x-of-source guess was
               (it refused cnn.com's 2 MiB sheet with 6 MiB to spare). */
            ok = ok && retained <= estimate
                && (shape != SHEET_LONG_RULES || counts[c] < 3000u
                    || estimate < 3u * css_length);
            if (!ok) {
                fprintf(stderr,
                        "stylesheet estimate shape=%d count=%zu source=%zu "
                        "retained=%zu estimate=%zu\n",
                        shape, counts[c], css_length, retained, estimate);
            }
            free(html);
        }
    }
    return ok;
}

/* A sheet whose parsed cost fits beside the layout reserve is admitted
   even when three times its source would not fit. */
static bool test_stylesheet_admission_uses_parsed_cost(void)
{
    size_t length = 0, css_offset = 0, css_length = 0;
    char *html = synthetic_sheet_page(SHEET_LONG_RULES, 3000u, &length,
                                      &css_offset, &css_length);
    if (html == NULL) return false;
    size_t estimate = stylesheet_source_cost_estimate(
        html + css_offset, css_length);
    Budget budget;
    budget_init(&budget, 64u * MIB);
    bool installed = budget_install_lexbor(&budget);
    PocDocument document = {0};
    Stylesheet stylesheet = {0};
    StylesheetDocumentResources resources = {0};
    ExternalStylesheetStats stats = {0};
    bool ok = installed && estimate < 3u * css_length
        && document_parse(&document, &budget, html, length, 4096)
        && stylesheet_build(&stylesheet, &budget, &document, 480);
    size_t original_limit = budget.limit;
    if (ok) {
        budget.limit = budget.current + 2u * MIB + estimate
            + (3u * css_length - estimate) / 2u;
        ok = stylesheets_load_external_tracked(
            &document, &stylesheet, &budget, "https://fixture.test/page",
            4, 4096, 4096, 1000, NULL, NULL, &resources, &stats);
    }
    lxb_dom_node_t *probe = ok ? find_element_id(
        lxb_dom_interface_node(document.html), "probe") : NULL;
    ComputedStyle style = probe == NULL ? (ComputedStyle) {0}
        : style_for_node(&stylesheet, probe, NULL);
    budget.limit = original_limit;
    ok = ok && stats.skipped_pressure == 0 && budget.failure_count == 0
        && style.color == 0x123456 && style.display == DISPLAY_BLOCK;
    if (!ok) {
        fprintf(stderr,
                "stylesheet parsed-cost admission source=%zu estimate=%zu "
                "skipped=%zu failures=%zu color=%06x\n",
                css_length, estimate, stats.skipped_pressure,
                budget.failure_count, (unsigned) style.color);
    }
    stylesheet_document_resources_destroy(&resources);
    stylesheet_destroy(&stylesheet);
    document_destroy(&document);
    free(html);
    bool clean = budget.current == 0;
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

static bool cancel_pressure_prefix(void *opaque, const char *phase,
                                   size_t work)
{
    bool *cancelled = opaque;
    if (strcmp(phase, "resource") == 0 && work >= 32u) {
        *cancelled = true;
        return false;
    }
    return true;
}

/* The parser keeps nothing of an @media block for another screen, so under
   pressure one costs nothing: the rules after it still arrive. */
static bool test_pressure_ignores_unmatched_media(void)
{
    static const char page[] = "https://fixture.test/page";
    static const char url[] = "https://fixture.test/large.css";
    static const char html[] =
        "<!doctype html><link rel=stylesheet href='https://fixture.test/large.css'>"
        "<body><div id=late>x</div></body>";
    static const char tail[] = "}#late{display:flex}";
    enum { BYTES = 20000 };
    bool passed = true;
    for (unsigned matched = 0; matched < 2 && passed; matched++) {
        Budget budget;
        budget_init(&budget, 8u * MIB);
        bool installed = budget_install_lexbor(&budget);
        PocDocument document = {0};
        Stylesheet stylesheet = {0};
        StylesheetDocumentResources resources = {.budget = &budget};
        ExternalStylesheetStats stats = {0};
        unsigned char *bytes = budget_malloc(&budget, BYTES);
        for (size_t i = 0; bytes != NULL && i < BYTES; i++)
            bytes[i] = (unsigned char) ".a{}"[i % 4u];
        const char *head = matched ? "@media (min-width:1px)    {"
                                   : "@media (min-width:9999px) {";
        if (bytes != NULL) {
            memset(bytes, ' ', 32);
            memcpy(bytes, head, strlen(head));
            memset(bytes + BYTES - 32, ' ', 32);
            memcpy(bytes + BYTES - (sizeof(tail) - 1u), tail,
                   sizeof(tail) - 1u);
        }
        BrowserSharedBody *body =
            browser_shared_body_take(&budget, bytes, BYTES);
        if (body == NULL) budget_free(&budget, bytes);
        bool ok = installed && body != NULL
            && stylesheet_document_resources_retain(
                   &resources, url, url, "", body, BYTES, false,
                   TILEFINCH_CREDENTIALS_INCLUDE, NULL)
            && document_parse(&document, &budget, html, sizeof(html) - 1u, 17)
            && stylesheet_build(&stylesheet, &budget, &document, 480);
        browser_shared_body_release(body);
        size_t original_limit = budget.limit;
        if (ok) {
            budget.limit = budget.current + 3u * MIB + 256u * 1024u;
            ok = stylesheets_load_external_tracked(
                &document, &stylesheet, &budget, page, 4, BYTES, BYTES, 1000,
                NULL, NULL, &resources, &stats);
            budget.limit = original_limit;
        }
        lxb_dom_node_t *late = ok ? find_element_id(
            lxb_dom_interface_node(document.html), "late") : NULL;
        bool styled = late != NULL
            && style_for_node(&stylesheet, late, NULL).display == DISPLAY_FLEX;
        /* The control case: the same block, kept, does not fit. */
        passed = ok && styled == !matched
            && (stats.truncated + stats.skipped_pressure == 0) == !matched;
        if (!passed)
            fprintf(stderr, "unmatched media matched=%u styled=%d truncated=%zu "
                    "skipped=%zu\n", matched, (int) styled, stats.truncated,
                    stats.skipped_pressure);
        stylesheet_document_resources_destroy(&resources);
        stylesheet_destroy(&stylesheet);
        document_destroy(&document);
        passed = budget.current == 0 && passed;
        if (installed) passed = budget_uninstall_lexbor(&budget) && passed;
    }
    return passed;
}

/* A large sheet that does not fit keeps the rules this page uses from all of
   it. Its beginning alone would be other components' rules. */
static bool test_pressure_large_sheet_keeps_relevant_rules(void)
{
    static const char page[] = "https://fixture.test/page";
    static const char url[] = "https://fixture.test/large.css";
    static const char html[] =
        "<!doctype html><link rel=stylesheet href='https://fixture.test/large.css'>"
        "<body><div id=wanted class=wanted>x</div></body>";
    static const char wanted[] = ".wanted{display:flex}          \n";
    /* 32 bytes a rule; the page's own sits two thirds in, before the tail
       that is always kept. */
    enum { ROW = 32, ROWS = 17408, WANTED_ROW = 11600, BYTES = ROW * ROWS };
    _Static_assert(sizeof(wanted) - 1u == ROW, "one row");
    Budget budget;
    budget_init(&budget, 16u * MIB);
    bool installed = budget_install_lexbor(&budget);
    PocDocument document = {0};
    Stylesheet stylesheet = {0};
    StylesheetDocumentResources resources = {.budget = &budget};
    ExternalStylesheetStats stats = {0};
    unsigned char *bytes = budget_malloc(&budget, BYTES);
    for (int row = 0; bytes != NULL && row < ROWS; row++) {
        char text[ROW + 1];
        snprintf(text, sizeof(text), ".other-%05d{color:#123456}    \n", row);
        memcpy(bytes + row * ROW, row == WANTED_ROW ? wanted : text, ROW);
    }
    BrowserSharedBody *body = browser_shared_body_take(&budget, bytes, BYTES);
    if (body == NULL) budget_free(&budget, bytes);
    bool passed = installed && body != NULL
        && stylesheet_document_resources_retain(
               &resources, url, url, "", body, BYTES, false,
               TILEFINCH_CREDENTIALS_INCLUDE, NULL)
        && document_parse(&document, &budget, html, sizeof(html) - 1u, 17)
        && stylesheet_build(&stylesheet, &budget, &document, 480);
    browser_shared_body_release(body);
    size_t original_limit = budget.limit;
    if (passed) {
        /* Beside the loader's own megabyte and the layout reserve, room for
           about 1,000 rules: short of the ordinary large-sheet allowance. */
        budget.limit = budget.current + 3u * MIB + 816u * 1024u;
        passed = stylesheets_load_external_tracked(
            &document, &stylesheet, &budget, page, 4, BYTES, BYTES, 1000,
            NULL, NULL, &resources, &stats);
        budget.limit = original_limit;
    }
    lxb_dom_node_t *node = passed ? find_element_id(
        lxb_dom_interface_node(document.html), "wanted") : NULL;
    passed = node != NULL
        && style_for_node(&stylesheet, node, NULL).display == DISPLAY_FLEX
        && stats.loaded == 1 && stats.skipped_pressure == 0
        && stylesheet.count <= 1100u;
    if (!passed)
        fprintf(stderr, "large pressure sheet rules=%zu truncated=%zu "
                "skipped=%zu\n", stylesheet.count, stats.truncated,
                stats.skipped_pressure);
    stylesheet_document_resources_destroy(&resources);
    stylesheet_destroy(&stylesheet);
    document_destroy(&document);
    passed = budget.current == 0 && passed;
    if (installed) passed = budget_uninstall_lexbor(&budget) && passed;
    return passed;
}

static bool test_pressure_partial_sheet_preserves_later_byte_quota(void)
{
    static const char page[] = "https://fixture.test/page";
    static const char large_url[] = "https://fixture.test/large.css";
    static const char late_url[] = "https://fixture.test/late.css";
    static const char late_css[] = "#late{display:flex}";
    static const char html[] =
        "<!doctype html>"
        "<link rel=stylesheet href='https://fixture.test/large.css'>"
        "<style></style>"
        "<link rel=stylesheet href='https://fixture.test/late.css'>"
        "<body><div id=early>early rules survive</div>"
        "<div id=late>late rules remain eligible</div></body>";
    enum { LARGE_BYTES = 20000 };
    Budget budget;
    budget_init(&budget, 8u * MIB);
    bool installed = budget_install_lexbor(&budget);
    PocDocument document = {0};
    Stylesheet stylesheet = {0};
    StylesheetDocumentResources resources = {.budget = &budget};
    ExternalStylesheetStats stats = {0};
    /* 5,000 rule blocks: parsing them would cost megabytes. */
    unsigned char *large_bytes = budget_malloc(&budget, LARGE_BYTES);
    for (size_t i = 0; large_bytes != NULL && i < LARGE_BYTES; i++) {
        large_bytes[i] = (unsigned char) ".a{}"[i % 4u];
    }
    static const char early_css[] = "#early{display:flex}";
    if (large_bytes != NULL)
        memcpy(large_bytes, early_css, sizeof(early_css) - 1u);
    static const char tail_css[] = "#early{display:block}";
    if (large_bytes != NULL) {
        memset(large_bytes + LARGE_BYTES - 32u, ' ', 32u);
        memcpy(large_bytes + LARGE_BYTES - 32u,
               tail_css, sizeof(tail_css) - 1u);
    }
    unsigned char *late_bytes = budget_malloc(&budget, sizeof(late_css) - 1u);
    if (late_bytes != NULL) {
        memcpy(late_bytes, late_css, sizeof(late_css) - 1u);
    }
    BrowserSharedBody *large_body = browser_shared_body_take(
        &budget, large_bytes, LARGE_BYTES);
    if (large_body == NULL) budget_free(&budget, large_bytes);
    BrowserSharedBody *late_body = browser_shared_body_take(
        &budget, late_bytes, sizeof(late_css) - 1u);
    if (late_body == NULL) budget_free(&budget, late_bytes);
    bool ok = installed && large_body != NULL && late_body != NULL
        && stylesheet_document_resources_retain(
               &resources, large_url, large_url, "", large_body,
               LARGE_BYTES, false, TILEFINCH_CREDENTIALS_INCLUDE, NULL)
        && stylesheet_document_resources_retain(
               &resources, late_url, late_url, "", late_body,
               sizeof(late_css) - 1u, false,
               TILEFINCH_CREDENTIALS_INCLUDE, NULL)
        && document_parse(&document, &budget, html, sizeof(html) - 1u, 17)
        && stylesheet_build(&stylesheet, &budget, &document, 480);
    browser_shared_body_release(large_body);
    browser_shared_body_release(late_body);
    size_t original_limit = budget.limit;
    size_t pressure_limit = budget.current + 3u * MIB + 55u * 1024u;
    if (ok) {
        /* The complete dense source cannot fit its parse allowance. A
           complete-rule prefix must survive beside the unchanged layout
           reserve, without spending the later sheet's byte quota. */
        budget.limit = pressure_limit;
        ok = stylesheets_load_external_tracked(
            &document, &stylesheet, &budget, page, 4, LARGE_BYTES,
            LARGE_BYTES, 1000, NULL, NULL, &resources, &stats);
        budget.limit = original_limit;
    }
    lxb_dom_node_t *late = ok ? find_element_id(
        lxb_dom_interface_node(document.html), "late") : NULL;
    ComputedStyle style = late == NULL ? (ComputedStyle) {0}
        : style_for_node(&stylesheet, late, NULL);
    lxb_dom_node_t *early = ok ? find_element_id(
        lxb_dom_interface_node(document.html), "early") : NULL;
    ComputedStyle early_style = early == NULL ? (ComputedStyle) {0}
        : style_for_node(&stylesheet, early, NULL);
    ok = ok && stats.skipped_pressure == 0 && stats.truncated == 1
        && stats.loaded == 2 && stats.bytes < LARGE_BYTES
        && stats.bytes > sizeof(late_css) - 1u
        && early_style.display == DISPLAY_FLEX
        && style.display == DISPLAY_FLEX;
    if (!ok) {
        fprintf(stderr,
                "stylesheet pressure quota discovered=%zu attempted=%zu "
                "loaded=%zu failed=%zu retained=%zu limit-skip=%zu "
                "pressure-skip=%zu bytes=%zu display=%d current=%zu "
                "limit=%zu\n",
                stats.discovered, stats.attempted, stats.loaded, stats.failed,
                stats.retained_body_hits, stats.skipped_limit,
                stats.skipped_pressure, stats.bytes, style.display,
                budget.current, budget.limit);
    }
    /* The ledger must retain the full source, not freeze the pressure
       prefix into future rebuilds after headroom returns. */
    ok = ok && stylesheets_load_external_tracked(
        &document, &stylesheet, &budget, page, 4,
        LARGE_BYTES + sizeof(late_css), LARGE_BYTES,
        1000, NULL, NULL, &resources, &stats);
    if (ok) early_style = style_for_node(&stylesheet, early, NULL);
    ok = ok && stats.loaded == 2 && stats.skipped_pressure == 0
        && stats.bytes == LARGE_BYTES + sizeof(late_css) - 1u
        && early_style.display == DISPLAY_BLOCK;
    if (!ok) fprintf(stderr, "pressure restore loaded=%zu bytes=%zu display=%d\n",
                     stats.loaded, stats.bytes, early_style.display);
    bool cancelled = false;
    TilefinchPlatformServices services = {
        .context = &cancelled, .cooperate = cancel_pressure_prefix
    };
    if (ok) {
        budget.limit = pressure_limit;
        tilefinch_platform_set_services(&services);
        bool completed = stylesheets_load_external_tracked(
            &document, &stylesheet, &budget, page, 4, LARGE_BYTES,
            LARGE_BYTES, 1000, NULL, NULL, &resources, &stats);
        tilefinch_platform_set_services(NULL);
        budget.limit = original_limit;
        ok = !completed && cancelled;
        if (!ok) fprintf(stderr, "pressure cancel completed=%d cancelled=%d work=%zu\n",
                         completed, cancelled, stats.work_units);
    }
    stylesheet_document_resources_destroy(&resources);
    stylesheet_destroy(&stylesheet);
    document_destroy(&document);
    bool clean = budget.current == 0;
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

static bool test_compiled_fragment_reuses_external_css_with_new_inline_css(void)
{
    static const char document_url[] = "https://fixture.test/second";
    static const char stylesheet_url[] = "https://fixture.test/shared.css";
    static const unsigned char css[] =
        "/* This deliberately compressible prefix keeps the structural "
        "artifact smaller than its source, as required by the RAM cache. */"
        ".shared{display:flex;color:#123456}"
        ".shared>span{padding-left:7px}";
    static const char first_html[] =
        "<!doctype html><link rel=stylesheet href='/shared.css'>"
        "<style>.shared{color:#abcdef}</style>"
        "<div id=target class=shared><span>one</span></div>";
    static const char second_html[] =
        "<!doctype html><link rel=stylesheet href='/shared.css'>"
        "<style>.shared{color:#fedcba}</style>"
        "<div id=target class=shared><span>two</span></div>";
    Budget budget;
    budget_init(&budget, 8u * MIB);
    bool installed = budget_install_lexbor(&budget);
    BrowserSession session = {0};
    PocDocument first_document = {0}, second_document = {0};
    Stylesheet first_sheet = {0}, second_sheet = {0};
    ExternalStylesheetStats first_stats = {0}, second_stats = {0};
    unsigned char *copy = budget_malloc(&budget, sizeof(css) - 1u);
    if (copy != NULL) memcpy(copy, css, sizeof(css) - 1u);
    BrowserSharedBody *body = browser_shared_body_take(
        &budget, copy, sizeof(css) - 1u);
    if (body == NULL) budget_free(&budget, copy);
    TilefinchRequestContext request = {
        .target_url = stylesheet_url,
        .initiator_url = document_url,
        .top_level_url = document_url,
        .method = "GET",
        .mode = TILEFINCH_REQUEST_MODE_NO_CORS,
        .credentials = TILEFINCH_CREDENTIALS_INCLUDE,
        .destination = TILEFINCH_DESTINATION_STYLE
    };
    TilefinchResourceGrant grant = {
        .destination = TILEFINCH_DESTINATION_STYLE,
        .mode = TILEFINCH_REQUEST_MODE_NO_CORS,
        .credentials = TILEFINCH_CREDENTIALS_INCLUDE,
        .final_same_origin = true,
        .final_same_site = true,
        .cors_validated = true
    };
    bool ok = installed && body != NULL
        && browser_session_init(&session, &budget, 1024u * 1024u)
        && browser_session_cache_put_http_shared_resource(
               &session, stylesheet_url, body, NULL, NULL, "text/css",
               "max-age=3600", NULL,
               tilefinch_platform_monotonic_time_ns(), &request, &grant)
        && browser_session_cache_set_resource_response_provenance(
               &session, stylesheet_url, &request, stylesheet_url, "")
        && document_parse(&first_document, &budget, first_html,
                          sizeof(first_html) - 1u, 17)
        && stylesheet_build(&first_sheet, &budget, &first_document, 480)
        && stylesheets_load_external_with_context(
               &first_document, &first_sheet, &budget, document_url,
               document_url, "", 4, 4096, 4096, 1000, NULL, &session,
               &first_stats);
    browser_shared_body_release(body);
    lxb_dom_node_t *first_target = ok ? find_element_id(
        lxb_dom_interface_node(first_document.html), "target") : NULL;
    ComputedStyle first_style = first_target == NULL
        ? (ComputedStyle) {0} : style_for_node(&first_sheet, first_target, NULL);
    ok = ok && first_style.display == DISPLAY_FLEX
        && first_style.color == 0xabcdef
        && first_stats.compiled_fragment_hits == 0
        && first_stats.compiled_fragment_misses == 1
        && first_stats.compiled_fragment_stores == 1
        && first_stats.parsed_ir_hits == 0
        && first_stats.parsed_ir_misses == 1
        && first_stats.parsed_ir_stores == 1;
    stylesheet_destroy(&first_sheet);
    document_destroy(&first_document);
    if (ok) {
        ok = document_parse(&second_document, &budget, second_html,
                            sizeof(second_html) - 1u, 17)
            && stylesheet_build(
                   &second_sheet, &budget, &second_document, 480)
            && stylesheets_load_external_with_context(
                   &second_document, &second_sheet, &budget, document_url,
                   document_url, "", 4, 4096, 4096, 1000, NULL, &session,
                   &second_stats);
    }
    lxb_dom_node_t *second_target = ok ? find_element_id(
        lxb_dom_interface_node(second_document.html), "target") : NULL;
    ComputedStyle second_style = second_target == NULL
        ? (ComputedStyle) {0}
        : style_for_node(&second_sheet, second_target, NULL);
    ok = ok && second_style.display == DISPLAY_FLEX
        && second_style.color == 0xfedcba
        && second_stats.compiled_fragment_hits == 1
        && second_stats.compiled_fragment_misses == 0
        && second_stats.compiled_fragment_rules_reused >= 2
        && second_stats.parsed_ir_hits == 1
        && second_stats.parsed_ir_misses == 0
        && second_stats.parsed_ir_operations_reused >= 2;
    if (!ok) {
        fprintf(stderr,
                "compiled fragment first=%zu/%zu/%zu second=%zu/%zu "
                "rules=%zu ir=%zu/%zu/%zu:%zu/%zu/%zu/%zu "
                "colors=%06x/%06x display=%d/%d\n",
                first_stats.compiled_fragment_hits,
                first_stats.compiled_fragment_misses,
                first_stats.compiled_fragment_stores,
                second_stats.compiled_fragment_hits,
                second_stats.compiled_fragment_misses,
                second_stats.compiled_fragment_rules_reused,
                first_stats.parsed_ir_hits,
                first_stats.parsed_ir_misses,
                first_stats.parsed_ir_stores,
                second_stats.parsed_ir_hits,
                second_stats.parsed_ir_misses,
                second_stats.parsed_ir_stores,
                second_stats.parsed_ir_operations_reused,
                first_style.color, second_style.color,
                first_style.display, second_style.display);
    }
    stylesheet_destroy(&second_sheet);
    document_destroy(&second_document);
    browser_session_destroy(&session);
    bool clean = budget.current == 0;
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

static bool test_parsed_ir_is_viewport_bound_and_fails_closed(void)
{
    static const char html[] =
        "<!doctype html><div id=target class=wide>probe</div>";
    static const char css[] =
        "/* A retained comment makes this fixture representative of a "
        "source whose structural form is smaller than its source text. */"
        "@media (min-width:400px){.wide{display:flex}}";
    static const char layered_css[] =
        "@layer base{.wide{display:flex}}";
    static const char compact_css[] = ".wide{display:flex}";
    Budget budget;
    budget_init(&budget, 8u * MIB);
    bool installed = budget_install_lexbor(&budget);
    PocDocument document = {0};
    Stylesheet wide = {0}, narrow = {0}, layered = {0};
    unsigned char *ir = NULL, *layered_ir = NULL, *compact_ir = NULL;
    size_t ir_length = 0, layered_ir_length = 0, compact_ir_length = 0;
    bool ok = installed
        && document_parse(&document, &budget, html, sizeof(html) - 1u, 17)
        && stylesheet_build(&wide, &budget, &document, 480)
        && stylesheet_add_css_from_context_capture_ir(
               &wide, css, sizeof(css) - 1u, "https://fixture.test/a.css",
               "", NULL, &ir, &ir_length)
        && ir != NULL && ir_length != 0
        && stylesheet_parsed_ir_matches(&wide, ir, ir_length)
        && stylesheet_build(&narrow, &budget, &document, 320)
        && !stylesheet_parsed_ir_matches(&narrow, ir, ir_length);
    if (ok) {
        unsigned char saved = ir[0];
        ir[0] ^= 0xffu;
        ok = !stylesheet_parsed_ir_matches(&wide, ir, ir_length);
        ir[0] = saved;
    }
    ok = ok && stylesheet_build(&layered, &budget, &document, 480)
        && stylesheet_add_css_from_context_capture_ir(
               &layered, layered_css, sizeof(layered_css) - 1u,
               "https://fixture.test/layered.css", "", NULL, &layered_ir,
               &layered_ir_length)
        && layered_ir == NULL && layered_ir_length == 0
        && stylesheet_add_css_from_context_capture_ir(
               &wide, compact_css, sizeof(compact_css) - 1u,
               "https://fixture.test/compact.css", "", NULL, &compact_ir,
               &compact_ir_length)
        && compact_ir == NULL && compact_ir_length == 0;
    budget_free(&budget, compact_ir);
    budget_free(&budget, layered_ir);
    budget_free(&budget, ir);
    stylesheet_destroy(&layered);
    stylesheet_destroy(&narrow);
    stylesheet_destroy(&wide);
    document_destroy(&document);
    bool clean = budget.current == 0;
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

static bool measure_ir_capture(const char *css, bool capture,
                               size_t *allocations, size_t *peak)
{
    static const char html[] = "<!doctype html><div class=wide>probe</div>";
    Budget budget;
    budget_init(&budget, 8u * MIB);
    bool installed = budget_install_lexbor(&budget);
    PocDocument document = {0};
    Stylesheet sheet = {0};
    unsigned char *ir = NULL;
    size_t ir_length = 0;
    bool ok = installed
        && document_parse(&document, &budget, html, sizeof(html) - 1u, 17)
        && stylesheet_build(&sheet, &budget, &document, 480);
    size_t before = budget.allocation_count;
    budget.peak = budget.current;
    if (ok) {
        ok = capture ? stylesheet_add_css_from_context_capture_ir(
            &sheet, css, strlen(css), "https://fixture.test/a.css", "", NULL,
            &ir, &ir_length) : stylesheet_add_css_from_context(
            &sheet, css, strlen(css), "https://fixture.test/a.css", "", NULL);
    }
    *allocations = budget.allocation_count - before;
    *peak = budget.peak;
    budget_free(&budget, ir);
    stylesheet_destroy(&sheet);
    document_destroy(&document);
    bool clean = budget.current == 0;
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

static bool test_ir_capture_bounds_transient_storage(void)
{
    static const char compact[] = ".wide{color:red}";
    static const char eligible[] =
        "/* Enough source padding to make this small structural artifact "
        "worth retaining, but not worth a 4096-byte scratch allocation. */"
        ".wide{display:flex;color:red}";
    size_t plain_allocations = 0, captured_allocations = 0;
    size_t plain_peak = 0, captured_peak = 0;
    bool ok = measure_ir_capture(compact, false, &plain_allocations, &plain_peak)
        && measure_ir_capture(compact, true, &captured_allocations, &captured_peak);
    printf("ir-compact allocations=%zu/%zu peak=%zu/%zu\n",
        plain_allocations, captured_allocations, plain_peak, captured_peak);
    ok = ok && plain_allocations == captured_allocations
        && plain_peak == captured_peak;
    bool measured = measure_ir_capture(eligible, false, &plain_allocations, &plain_peak)
        && measure_ir_capture(eligible, true, &captured_allocations, &captured_peak);
    printf("ir-eligible allocations=%zu/%zu peak=%zu/%zu\n",
        plain_allocations, captured_allocations, plain_peak, captured_peak);
    return ok && measured && captured_peak <= plain_peak + sizeof(eligible) + 128u;
}

static bool test_uncacheable_retained_css_skips_ir_capture(void)
{
    static const char page[] = "https://fixture.test/page";
    static const char url[] = "https://fixture.test/theme.css";
    static const char html[] = "<!doctype html><link rel=stylesheet href='/theme.css'>"
        "<div id=target class=wide>probe</div>";
    /* One simple rule with a large inert declaration makes IR copying
       observable independently of the compiled selector fragment. */
    char css[12000];
    const char *prefix = "/* compressible source padding */.wide{unknown:";
    size_t at = strlen(prefix);
    memcpy(css, prefix, at);
    memset(css + at, 'a', 10000);
    at += 10000;
    strcpy(css + at, ";display:flex;color:#123456}");
    size_t peaks[2] = {0};
    bool ok = true;
    for (unsigned with_session = 0; with_session < 2; with_session++) {
        Budget budget;
        budget_init(&budget, 8u * MIB);
        bool installed = budget_install_lexbor(&budget);
        BrowserSession session = {0};
        PocDocument document = {0};
        Stylesheet sheet = {0};
        StylesheetDocumentResources resources = {.budget = &budget};
        ExternalStylesheetStats stats = {0};
        unsigned char *bytes = budget_malloc(&budget, strlen(css));
        if (bytes != NULL) memcpy(bytes, css, strlen(css));
        BrowserSharedBody *body = browser_shared_body_take(&budget, bytes, strlen(css));
        if (body == NULL) budget_free(&budget, bytes);
        bool ready = installed && body != NULL
            && browser_session_init(&session, &budget, MIB)
            && stylesheet_document_resources_retain(&resources, url, url, "", body,
                strlen(css), false, TILEFINCH_CREDENTIALS_INCLUDE, NULL)
            && document_parse(&document, &budget, html, sizeof(html) - 1u, 17)
            && stylesheet_build(&sheet, &budget, &document, 480);
        size_t before = budget.current;
        budget.peak = before;
        ready = ready && stylesheets_load_external_tracked_with_context(
            &document, &sheet, &budget, page, page, "", 4, sizeof(css),
            sizeof(css), 1000, NULL, with_session ? &session : NULL,
            &resources, &stats);
        peaks[with_session] = budget.peak - before;
        lxb_dom_node_t *target = ready ? find_element_id(
            lxb_dom_interface_node(document.html), "target") : NULL;
        ComputedStyle style = target ? style_for_node(&sheet, target, NULL)
            : (ComputedStyle) {0};
        ok = ok && ready && stats.loaded == 1 && stats.retained_body_hits == 1
            && stats.parsed_ir_stores == 0 && style.display == DISPLAY_FLEX
            && style.color == 0x123456;
        browser_shared_body_release(body);
        stylesheet_document_resources_destroy(&resources);
        stylesheet_destroy(&sheet);
        document_destroy(&document);
        browser_session_destroy(&session);
        ok = budget.current == 0 && ok;
        if (installed) ok = budget_uninstall_lexbor(&budget) && ok;
    }
    printf("uncacheable-css peak-overhead=%zu/%zu\n", peaks[0], peaks[1]);
    /* A small first-parse selector fragment remains useful without storage;
       an additional source-sized IR buffer does not. */
    return ok && peaks[1] <= peaks[0] + 2048u;
}

static bool test_complete_selector_census_reopens_retained_sources_once(void)
{
    BrowserSharedBody retained = {0};
    StylesheetDocumentResources resources = {0};
    resources.count = 2;
    resources.final_resample_required = true;
    resources.items[0].state = STYLESHEET_DOCUMENT_RESOURCE_LOADED;
    resources.items[0].body = &retained;
    resources.items[0].response_provenance_known = true;
    resources.items[0].rules_applied = true;
    resources.items[1].state = STYLESHEET_DOCUMENT_RESOURCE_LOADED;
    resources.items[1].body = &retained;
    resources.items[1].response_provenance_known = false;
    resources.items[1].rules_applied = true;
    bool rebuild = stylesheet_document_resources_prepare_complete_census(
        &resources);
    bool second = stylesheet_document_resources_prepare_complete_census(
        &resources);
    return rebuild && !second && resources.selector_census_complete
        && resources.final_resample_completed
        && !resources.final_resample_required
        && resources.items[0].rules_applied
        && resources.items[1].rules_applied;
}

static bool test_dynamic_selector_census_is_bounded_and_retained(void)
{
    static const char html[] =
        "<!doctype html><body><div id=late class='late-score-name'>x</div>";
    Budget budget;
    budget_init(&budget, 4u * MIB);
    bool installed = budget_install_lexbor(&budget);
    PocDocument document = {0};
    StylesheetDocumentResources resources = {0};
    bool okay = installed && document_parse(&document, &budget, html,
                                            sizeof(html) - 1u, 17);
    lxb_dom_node_t *root = okay ? find_element_id(
        lxb_dom_interface_node(document.html), "late") : NULL;
    size_t owned = budget.current;
    okay = okay && root != NULL
        && !stylesheet_document_resources_note_dynamic_tokens(&resources, root, true);
    resources.sampled_large_source = true;
    okay = okay && stylesheet_document_resources_note_dynamic_tokens(
        &resources, root, true)
        && resources.dynamic_selector_resamples == 1u
        && !stylesheet_document_resources_note_dynamic_tokens(&resources, root, true)
        && budget.current == owned;
    for (unsigned i = 1; okay && i < 8u; i++) {
        memset(resources.sampled_selector_tokens, 0,
               sizeof(resources.sampled_selector_tokens));
        okay = stylesheet_document_resources_note_dynamic_tokens(&resources, root, true)
            && resources.dynamic_selector_resamples == i + 1u;
    }
    memset(resources.sampled_selector_tokens, 0,
           sizeof(resources.sampled_selector_tokens));
    okay = okay && !stylesheet_document_resources_note_dynamic_tokens(
        &resources, root, true) && budget.current == owned;
    StylesheetDocumentResources copy = {0};
    okay = okay && stylesheet_document_resources_copy_for_rebuild(&copy, &resources)
        && copy.sampled_large_source && copy.dynamic_selector_resamples == 8u;
    stylesheet_document_resources_destroy(&copy);
    document_destroy(&document);
    okay = okay && budget.current == 0u;
    if (installed) okay = budget_uninstall_lexbor(&budget) && okay;
    return okay;
}

/* A utility sheet leaves out rules for thousands of classes. A class none of
   them names must not have it read again. */
static bool test_left_out_filter_tells_classes_apart(void)
{
    Budget budget;
    budget_init(&budget, 4u * MIB);
    bool installed = budget_install_lexbor(&budget);
    PocDocument document = {0};
    static StylesheetDocumentResources resources;
    memset(&resources, 0, sizeof(resources));
    char html[4096];
    int used = snprintf(html, sizeof(html), "<!doctype html><body>"
                        "<i id=known class=utility-77></i><p id=new>");
    for (int i = 0; i < 100; i++)
        used += snprintf(html + used, sizeof(html) - (size_t) used,
                         "<b class=bait-%d></b>", i);
    bool okay = installed && document_parse(&document, &budget, html,
                                            (size_t) used, 17);
    /* Filled as the rule parser fills it. */
    uint32_t *dropped = resources.dropped_large_source_tokens;
    size_t bits = sizeof(resources.dropped_large_source_tokens) * 8u;
    for (int i = 0; okay && i < 2500; i++) {
        char token[32];
        int length = snprintf(token, sizeof(token), "utility-%d", i);
        uint32_t hash = UINT32_C(2166136261) ^ '.';
        for (int c = 0; c < length; c++)
            hash = (hash ^ (unsigned char) token[c]) * UINT32_C(16777619);
        uint32_t turned = ((hash << 13) | (hash >> 19)) ^ UINT32_C(0x9e3779b9);
        dropped[(hash & (bits - 1u)) / 32u] |= UINT32_C(1) << (hash & 31u);
        dropped[(turned & (bits - 1u)) / 32u] |= UINT32_C(1) << (turned & 31u);
    }
    resources.sampled_large_source = true;
    resources.dropped_large_source_tracked = true;
    unsigned wrong = 0;
    lxb_dom_node_t *fresh = okay ? find_element_id(
        lxb_dom_interface_node(document.html), "new") : NULL;
    for (lxb_dom_node_t *node = fresh == NULL ? NULL : fresh->first_child;
         node != NULL; node = node->next) {
        wrong += stylesheet_document_resources_note_dynamic_tokens(
            &resources, node, false);
        resources.dynamic_selector_resamples = 0;
    }
    okay = okay && fresh != NULL && wrong < 20u
        && stylesheet_document_resources_note_dynamic_tokens(
               &resources, find_element_id(
                   lxb_dom_interface_node(document.html), "known"), false);
    if (!okay) fprintf(stderr, "left-out filter: %u of 100 wrong\n", wrong);
    document_destroy(&document);
    okay = okay && budget.current == 0u;
    if (installed) okay = budget_uninstall_lexbor(&budget) && okay;
    return okay;
}

/* The per-mutation sample stops after a fixed number of nodes, whitespace
   text included, so a script appending many times to a long parent does a
   bounded walk for each record. */
static bool test_dynamic_selector_sample_counts_nodes(void)
{
    static const char item[] = "<p class=item>x</p>\n";
    static const char head[] = "<!doctype html><body><div id=list>\n";
    static const char tail[] =
        "<p class='late-sample-name'>x</p></div>";
    /* 200 items: about 600 nodes but only 200 elements before the late one. */
    const size_t count = 200u;
    size_t capacity = sizeof(head) + count * (sizeof(item) - 1u)
        + sizeof(tail);
    char *html = malloc(capacity);
    if (html == NULL) return false;
    size_t length = 0;
    memcpy(html, head, sizeof(head) - 1u);
    length += sizeof(head) - 1u;
    for (size_t i = 0; i < count; i++) {
        memcpy(html + length, item, sizeof(item) - 1u);
        length += sizeof(item) - 1u;
    }
    memcpy(html + length, tail, sizeof(tail));
    length += sizeof(tail) - 1u;
    static const char near_html[] =
        "<!doctype html><body><div id=list>"
        "<p class='late-sample-name'>x</p></div>";
    Budget budget;
    budget_init(&budget, 4u * MIB);
    bool installed = budget_install_lexbor(&budget);
    PocDocument far_document = {0}, near_document = {0};
    StylesheetDocumentResources far = {0}, near = {0};
    far.sampled_large_source = true;
    near.sampled_large_source = true;
    bool okay = installed
        && document_parse(&far_document, &budget, html, length, 17)
        && document_parse(&near_document, &budget, near_html,
                          sizeof(near_html) - 1u, 17);
    lxb_dom_node_t *far_list = okay ? find_element_id(
        lxb_dom_interface_node(far_document.html), "list") : NULL;
    lxb_dom_node_t *near_list = okay ? find_element_id(
        lxb_dom_interface_node(near_document.html), "list") : NULL;
    okay = okay && far_list != NULL && near_list != NULL
        && stylesheet_document_resources_note_dynamic_tokens(
            &far, far_list, true)
        && stylesheet_document_resources_note_dynamic_tokens(
            &near, near_list, true);
    /* The late class sets bits in the near sample; the far sample, which
       stopped before it, must lack at least one of them. */
    bool far_missed = false;
    size_t words = sizeof(near.sampled_selector_tokens)
        / sizeof(near.sampled_selector_tokens[0]);
    for (size_t i = 0; okay && i < words; i++) {
        far_missed |= (near.sampled_selector_tokens[i]
                       & ~far.sampled_selector_tokens[i]) != 0;
    }
    okay = okay && far_missed;
    document_destroy(&far_document);
    document_destroy(&near_document);
    okay = okay && budget.current == 0u;
    if (installed) okay = budget_uninstall_lexbor(&budget) && okay;
    free(html);
    return okay;
}

/* A capture records a response that stopped at its byte cap as a failed
   transfer holding the bytes received. Only the complete rules of that
   prefix may apply: never the rule, declaration, string, comment or @media
   block the cap cut through. */
static bool test_truncated_sheet_applies_only_complete_rules(void)
{
    static const char document_url[] = "https://document.example/page.html";
    static const char stylesheet_url[] = "https://document.example/big.css";
    static const char html[] =
        "<!doctype html><link rel=stylesheet href=big.css>"
        "<body><div id=a>a</div><div id=b>b</div><div id=c>c</div>"
        "<div id=d>d</div><div id=z>z</div></body>";
    static const struct {
        const char *name;
        const char *body;
        size_t rules;
        uint32_t colors[4];
    } cases[] = {
        { "mid-rule",
          "#a{color:#010101}#b{color:#020202}#c{col",
          2, { 0x010101, 0x020202, 0, 0 } },
        { "mid-declaration",
          "#a{color:#010101}#b{color:#020202;background:#0",
          1, { 0x010101, 0, 0, 0 } },
        { "inside-media",
          "#a{color:#010101}@media (min-width:1px){#b{color:#020202}"
          "#c{color:#030303}#d{co",
          1, { 0x010101, 0, 0, 0 } },
        { "inside-string",
          "#a{color:#010101}#b{color:#020202}#c{content:\"}#d{color:#040404}",
          2, { 0x010101, 0x020202, 0, 0 } },
        { "inside-comment",
          "#a{color:#010101}/* x */#b{color:#020202}/* #c{color:#030303} ",
          2, { 0x010101, 0x020202, 0, 0 } },
        { "after-complete-media",
          "@media (min-width:1px){#a{color:#010101}}#b{color:#020202}#c",
          2, { 0x010101, 0x020202, 0, 0 } },
    };
    const char *ids[4] = { "a", "b", "c", "d" };
    bool all = true;
    for (size_t index = 0; index < sizeof(cases) / sizeof(cases[0]);
         index++) {
        StylesheetReplayRecord replay[] = {{
            .url = stylesheet_url,
            .body = cases[index].body,
            .effective_url = stylesheet_url,
            .request_referer = document_url,
            .request_sec_fetch_site = "same-origin",
            .request_credential_origin = document_url,
            .request_initiator_url = document_url,
            .request_referrer_source = document_url,
            .request_referrer_policy = "unsafe-url",
            .response_cache_control = "max-age=3600",
            .status = 200,
            .error = "response quota exceeded"
        }};
        char replay_directory[128] = {0};
        bool replay_written = write_stylesheet_replay(
            replay_directory, replay, 1);
        Budget budget;
        budget_init(&budget, 8u * MIB);
        bool installed = budget_install_lexbor(&budget);
        BrowserSession session = {0};
        bool session_ready = false;
        PocDocument document = {0};
        Stylesheet stylesheet = {0};
        StylesheetDocumentResources resources = {0};
        ExternalStylesheetStats stats = {0};
        bool replaying = false;
        session_ready = installed
            && browser_session_init(&session, &budget, 512u * 1024u);
        bool ok = replay_written && session_ready
            && document_parse(&document, &budget, html, sizeof(html) - 1u,
                              17)
            && stylesheet_build(&stylesheet, &budget, &document, 480);
        size_t rules_before = stylesheet.count;
        if (ok) {
            char error[256] = {0};
            replaying = fetch_trace_replay_begin(
                replay_directory, error, sizeof(error));
            ok = replaying && stylesheets_load_external_tracked_with_context(
                &document, &stylesheet, &budget, document_url, document_url,
                "unsafe-url", 4, 4096, 4096, 1000, NULL, &session,
                &resources, &stats);
        }
        size_t kept = stylesheet_complete_rules_prefix(
            cases[index].body, strlen(cases[index].body));
        const StylesheetDocumentResource *resource =
            find_stylesheet_resource(&resources, stylesheet_url);
        ok = ok && stats.loaded == 1 && stats.terminal_failures == 0
            && stats.truncated == 1
            && stats.truncated_received_bytes == strlen(cases[index].body)
            && stats.truncated_applied_bytes == kept
            && resource != NULL && resource->truncated
            && resource->state == STYLESHEET_DOCUMENT_RESOURCE_LOADED
            && resource->length == kept
            && stylesheet.count - rules_before == cases[index].rules;
        /* 0 means "no author rule": the color of the never-styled #z. */
        lxb_dom_node_t *unstyled = ok ? find_element_id(
            lxb_dom_interface_node(document.html), "z") : NULL;
        uint32_t initial = unstyled == NULL ? 0
            : style_for_node(&stylesheet, unstyled, NULL).color;
        ok = ok && unstyled != NULL;
        for (size_t at = 0; ok && at < 4; at++) {
            lxb_dom_node_t *node = find_element_id(
                lxb_dom_interface_node(document.html), ids[at]);
            ComputedStyle computed = style_for_node(&stylesheet, node, NULL);
            uint32_t expected = cases[index].colors[at] == 0
                ? initial : cases[index].colors[at];
            ok = node != NULL && computed.color == expected;
        }
        /* The cut response is this document's, never the HTTP cache's. */
        const BrowserCacheEntry *cached = NULL;
        ok = ok && browser_session_cache_match_http(
                       &session, stylesheet_url, UINT64_C(2), &cached)
                   == BROWSER_CACHE_MISS;
        if (replaying) fetch_trace_end();
        stylesheet_document_resources_destroy(&resources);
        stylesheet_destroy(&stylesheet);
        document_destroy(&document);
        if (session_ready) browser_session_destroy(&session);
        bool clean = budget.current == 0;
        if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
        if (replay_written) remove_stylesheet_replay(replay_directory, 1);
        if (!ok || !clean) {
            fprintf(stderr, "truncated stylesheet case %s failed "
                    "(rules=%zu loaded=%zu terminal=%zu truncated=%zu "
                    "clean=%d)\n", cases[index].name,
                    stylesheet.count, stats.loaded,
                    stats.terminal_failures, stats.truncated, (int) clean);
            all = false;
        }
    }
    return all;
}

/* A stylesheet past its profile's large-sheet per-file cap is admitted by
   memory: with Budget room it arrives whole and its last rule applies; in a
   tight Budget the request keeps the cap, as before. gitlab.com's
   application.css is 1,017,243 bytes against the PSP's 768 KiB cap. */
static bool test_large_sheet_admitted_by_memory(void)
{
    Budget staging; budget_init(&staging, 32u * MIB);
    if (stylesheets_response_byte_limit(&staging, 3u * MIB / 4u, 3u * MIB, 0) != 2u * MIB
        || stylesheets_response_byte_limit(&staging, 3u * MIB / 4u, MIB / 2u, 0) != MIB / 2u
        || stylesheets_response_byte_limit(&staging, MIB / 4u, 3u * MIB, 0) != MIB / 4u
        || stylesheets_response_byte_limit(&staging, 3u * MIB / 4u, 3u * MIB, SIZE_MAX) != 3u * MIB / 4u)
        return false;
    budget_init(&staging, 5u * MIB);
    if (stylesheets_response_byte_limit(&staging, 3u * MIB / 4u, 3u * MIB, 0) != 3u * MIB / 4u)
        return false;
    static const char document_url[] = "https://document.example/page.html";
    static const char stylesheet_url[] = "https://document.example/big.css";
    static const char html[] =
        "<!doctype html><link rel=stylesheet href=big.css>"
        "<body><div id=z>z</div></body>";
    /* Hydration can exceed the old 8192-node census even when it is well
       below the document ceiling. Keep late admission from saturating and
       falling back to unrelated source-order rules. */
    char hydrated_html[33000];
    _Static_assert(4100u * 8u + sizeof(html) < 33000u,
                   "hydrated fixture fits its bounded buffer");
    size_t hydrated_length = (size_t) snprintf(
        hydrated_html, sizeof(hydrated_html), "%s", html);
    for (size_t i = 0; i < 4100u; i++) {
        memcpy(hydrated_html + hydrated_length, "<p>x</p>", 8);
        hydrated_length += 8u;
    }
    hydrated_html[hydrated_length] = '\0';
    static const char last_rule[] = "#z{color:#0a0b0c}";
    const size_t floor_bytes = 512u * 1024u;
    const size_t filler_rules = 600u * 1024u / 24u;
    static const char late_rule[] = ".score-name-long{display:none}";
    size_t body_capacity = filler_rules * 24u + sizeof(last_rule)
        + sizeof(late_rule);
    char *body = malloc(body_capacity);
    if (body == NULL) return false;
    size_t length = 0;
    for (size_t i = 0; i < filler_rules; i++) {
        if (i == filler_rules / 2u) {
            memcpy(body + length, late_rule, sizeof(late_rule) - 1u);
            length += sizeof(late_rule) - 1u;
        }
        length += (size_t) snprintf(body + length, body_capacity - length,
                                    ".f%06zu{color:#123456}", i);
    }
    memcpy(body + length, last_rule, sizeof(last_rule));
    length += sizeof(last_rule) - 1u;
    static const struct {
        const char *name;
        size_t budget_bytes;
        bool admitted;
    } cases[] = {
        { "room", 32u * MIB, true },
        /* The retained source has a rule ceiling even though its utility
           text contains 25,600 blocks. Admission must reserve that bounded
           parse, not a nonexistent full-source AST. */
        { "bounded-parse", 9u * MIB, true },
        { "tight", 5u * MIB, false },
    };
    bool all = length > floor_bytes;
    for (size_t index = 0; all && index < sizeof(cases) / sizeof(cases[0]);
         index++) {
        StylesheetReplayRecord replay[] = {{
            .url = stylesheet_url,
            .body = body,
            .effective_url = stylesheet_url,
            .request_referer = document_url,
            .request_sec_fetch_site = "same-origin",
            .request_credential_origin = document_url,
            .request_initiator_url = document_url,
            .request_referrer_source = document_url,
            .request_referrer_policy = "unsafe-url",
            .response_cache_control = "max-age=3600",
            .status = 200
        }};
        char replay_directory[128] = {0};
        bool replay_written = write_stylesheet_replay(
            replay_directory, replay, 1);
        Budget budget;
        budget_init(&budget, cases[index].budget_bytes);
        bool installed = budget_install_lexbor(&budget);
        BrowserSession session = {0};
        bool session_ready = installed
            && browser_session_init(&session, &budget, 64u * 1024u);
        PocDocument document = {0};
        Stylesheet stylesheet = {0};
        StylesheetDocumentResources resources = {0};
        ExternalStylesheetStats stats = {0};
        bool replaying = false;
        const char *markup = cases[index].admitted ? hydrated_html : html;
        size_t markup_length = cases[index].admitted
            ? hydrated_length : sizeof(html) - 1u;
        bool ok = replay_written && session_ready
            && document_parse(&document, &budget, markup, markup_length, 17)
            && stylesheet_build(&stylesheet, &budget, &document, 480);
        if (ok) {
            char error[256] = {0};
            replaying = fetch_trace_replay_begin(
                replay_directory, error, sizeof(error));
            ok = replaying && stylesheets_load_external_tracked_with_context(
                &document, &stylesheet, &budget, document_url, document_url,
                "unsafe-url", 4, 4u * MIB, floor_bytes, 5000, NULL,
                &session, &resources, &stats);
        }
        lxb_dom_node_t *target = ok ? find_element_id(
            lxb_dom_interface_node(document.html), "z") : NULL;
        bool styled = target != NULL
            && style_for_node(&stylesheet, target, NULL).color == 0x0a0b0c;
        ok = ok && target != NULL && styled == cases[index].admitted
            && stats.loaded == (cases[index].admitted ? 1u : 0u)
            && stats.truncated == 0;
        if (ok && cases[index].admitted) {
            Stylesheet next = {0};
            StylesheetDocumentResources retained = {0};
            ExternalStylesheetStats next_stats = {0};
            ok = lxb_dom_element_set_attribute(lxb_dom_interface_element(target),
                    (const lxb_char_t *) "class", 5,
                    (const lxb_char_t *) "score-name-long", 15) != NULL
                && style_for_node(&stylesheet, target, NULL).display
                    != DISPLAY_NONE
                && stylesheet_document_resources_note_dynamic_tokens(
                    &resources, target, true)
                && stylesheet_document_resources_copy_for_rebuild(
                    &retained, &resources)
                && stylesheet_build(&next, &budget, &document, 480)
                && stylesheets_load_external_tracked_with_context(
                    &document, &next, &budget, document_url, document_url,
                    "unsafe-url", 4, 4u * MIB, floor_bytes, 5000, NULL,
                    &session, &retained, &next_stats)
                && style_for_node(&next, target, NULL).display == DISPLAY_NONE
                && retained.dynamic_selector_resamples == 1u;
            stylesheet_document_resources_destroy(&retained);
            stylesheet_destroy(&next);
        }
        if (replaying) fetch_trace_end();
        stylesheet_document_resources_destroy(&resources);
        stylesheet_destroy(&stylesheet);
        document_destroy(&document);
        if (session_ready) browser_session_destroy(&session);
        bool clean = budget.current == 0;
        if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
        if (replay_written) remove_stylesheet_replay(replay_directory, 1);
        if (!ok || !clean) {
            fprintf(stderr, "large sheet case %s failed (styled=%d loaded=%zu "
                    "truncated=%zu terminal=%zu clean=%d)\n",
                    cases[index].name, (int) styled, stats.loaded,
                    stats.truncated, stats.terminal_failures, (int) clean);
            all = false;
        }
    }
    free(body);
    return all;
}

/* A large sheet past its source-order allowance keeps the rules whose tokens
   appear among the document's first elements (the first screen). That window
   counts elements: a header after a few hundred indented elements still sits
   in it although whitespace text nodes put it past the 512th node. The body
   is long enough to saturate the whole-document census, so only the priority
   window can admit the header rule from the middle of the sheet. */
/* Loads a 600 KB sheet whose header rule sits mid-sheet, past every bounded
   allowance, against indented_count copies of indented, a header, and enough
   filler to saturate the whole-document census. The header is styled only
   when the priority census reaches it. */
static bool large_sheet_priority_case(
    const char *indented, size_t indented_count, bool expect_styled)
{
    static const char document_url[] = "https://document.example/page.html";
    static const char stylesheet_url[] = "https://document.example/big.css";
    static const char head[] =
        "<!doctype html><link rel=stylesheet href=big.css><body>\n";
    static const char header[] =
        "<div class=hdr><ol class=hdr-list id=t><li>a</li></ol></div>\n";
    static const char filler[] = "<p>x</p>";
    const size_t filler_count = 8400u;
    size_t indented_length = strlen(indented);
    size_t markup_capacity = sizeof(head) + sizeof(header)
        + indented_count * indented_length
        + filler_count * (sizeof(filler) - 1u) + 1u;
    char *markup = malloc(markup_capacity);
    /* A reset beside it applies to every element: no window decides it. */
    static const char header_rule[] = ".hdr .hdr-list{color:#0a0b0c}"
        "*,*::before,*::after{word-spacing:3px}";
    const size_t filler_rules = 600u * 1024u / 24u;
    size_t body_capacity = filler_rules * 24u + sizeof(header_rule);
    char *body = malloc(body_capacity);
    if (markup == NULL || body == NULL) {
        free(markup);
        free(body);
        return false;
    }
    size_t markup_length = 0;
    memcpy(markup, head, sizeof(head) - 1u);
    markup_length += sizeof(head) - 1u;
    for (size_t i = 0; i < indented_count; i++) {
        memcpy(markup + markup_length, indented, indented_length);
        markup_length += indented_length;
    }
    memcpy(markup + markup_length, header, sizeof(header) - 1u);
    markup_length += sizeof(header) - 1u;
    for (size_t i = 0; i < filler_count; i++) {
        memcpy(markup + markup_length, filler, sizeof(filler) - 1u);
        markup_length += sizeof(filler) - 1u;
    }
    markup[markup_length] = '\0';
    size_t length = 0;
    for (size_t i = 0; i < filler_rules; i++) {
        if (i == filler_rules / 2u) {
            memcpy(body + length, header_rule, sizeof(header_rule) - 1u);
            length += sizeof(header_rule) - 1u;
        }
        length += (size_t) snprintf(body + length, body_capacity - length,
                                    ".f%06zu{color:#123456}", i);
    }
    body[length] = '\0';
    StylesheetReplayRecord replay[] = {{
        .url = stylesheet_url,
        .body = body,
        .effective_url = stylesheet_url,
        .request_referer = document_url,
        .request_sec_fetch_site = "same-origin",
        .request_credential_origin = document_url,
        .request_initiator_url = document_url,
        .request_referrer_source = document_url,
        .request_referrer_policy = "unsafe-url",
        .response_cache_control = "max-age=3600",
        .status = 200
    }};
    char replay_directory[128] = {0};
    bool replay_written = write_stylesheet_replay(replay_directory, replay, 1);
    Budget budget;
    budget_init(&budget, 32u * MIB);
    bool installed = budget_install_lexbor(&budget);
    BrowserSession session = {0};
    bool session_ready = installed
        && browser_session_init(&session, &budget, 64u * 1024u);
    PocDocument document = {0};
    Stylesheet stylesheet = {0};
    StylesheetDocumentResources resources = {0};
    ExternalStylesheetStats stats = {0};
    bool replaying = false;
    bool ok = replay_written && session_ready && length > 512u * 1024u
        && document_parse(&document, &budget, markup, markup_length, 17)
        && stylesheet_build(&stylesheet, &budget, &document, 480);
    if (ok) {
        char error[256] = {0};
        replaying = fetch_trace_replay_begin(
            replay_directory, error, sizeof(error));
        ok = replaying && stylesheets_load_external_tracked_with_context(
            &document, &stylesheet, &budget, document_url, document_url,
            "unsafe-url", 4, 4u * MIB, 512u * 1024u, 5000, NULL,
            &session, &resources, &stats);
    }
    lxb_dom_node_t *target = ok ? find_element_id(
        lxb_dom_interface_node(document.html), "t") : NULL;
    bool styled = target != NULL
        && style_for_node(&stylesheet, target, NULL).color == 0x0a0b0c;
    bool reset = target != NULL
        && style_for_node(&stylesheet, target, NULL).word_spacing == 3 * 64;
    ok = ok && styled == expect_styled && reset && stats.loaded == 1u;
    if (replaying) fetch_trace_end();
    stylesheet_document_resources_destroy(&resources);
    stylesheet_destroy(&stylesheet);
    document_destroy(&document);
    if (session_ready) browser_session_destroy(&session);
    bool clean = budget.current == 0;
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    if (replay_written) remove_stylesheet_replay(replay_directory, 1);
    if (!ok || !clean) {
        fprintf(stderr,
                "priority window (%zu x %zu B): styled=%d expected=%d "
                "reset=%d loaded=%zu clean=%d\n", indented_count,
                indented_length, (int) styled, (int) expect_styled,
                (int) reset, stats.loaded, (int) clean);
    }
    free(markup);
    free(body);
    return ok && clean;
}

static bool test_large_sheet_priority_window_counts_elements(void)
{
    /* About element 305 and node 905: past 512 nodes, within 512 elements. */
    return large_sheet_priority_case("<p class=lead>x</p>\n", 300u, true);
}

static bool test_large_sheet_priority_window_walk_cap(void)
{
    /* Both headers fall within the first 512 elements. Five nodes per
       element puts the first near node 1,960, inside the walk cap of four
       nodes per counted element (2,048); seven puts the second near node
       2,740, past it. */
    return large_sheet_priority_case(
               "<p class=lead>x</p>\n<!---->\n", 390u, true)
        && large_sheet_priority_case(
               "<p class=lead>x</p>\n<!---->\n<!---->\n", 390u, false);
}

static bool test_complete_rules_prefix_scanner(void)
{
    static const struct {
        const char *css;
        size_t expected;
    } cases[] = {
        { "", 0 },
        { "a{}", 3 },
        { "a{} b", 3 },
        { "@import url(x.css);a{", 19 },
        { "@import url(x.css) screen", 0 },
        { "@import url(x;y.css);b{}", 24 },
        { "@import \"x;y.css\";", 18 },
        { "a{background:url(x}y.png)}b{", 26 },
        { "a{background:url(x}y.png", 0 },
        { "a{content:'\\'}'}b{}c", 19 },
        { "a\\{b{}c{", 6 },
        { "a{x:1}\\", 6 },
        { "@media x{a{}b{}}c{d{}", 16 },
        { "@supports (x:y){a{}", 0 },
        { "a{}/*}*/b{}/*", 11 },
        { "a{}\"unterminated\nb{}", 20 },
        /* A stray top-level brace is part of the next rule's prelude. */
        { "a{} } b{}c", 9 },
        { "a{} }", 3 },
        /* Parentheses hide a top-level ';'. */
        { "@media (x;y){a{}}b", 17 },
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        size_t got = stylesheet_complete_rules_prefix(
            cases[i].css, strlen(cases[i].css));
        if (got != cases[i].expected) {
            fprintf(stderr, "complete-rules prefix case %zu (%s): got %zu "
                    "expected %zu\n", i, cases[i].css, got,
                    cases[i].expected);
            return false;
        }
    }
    return stylesheet_complete_rules_prefix(NULL, 4) == 0;
}

static bool test_response_ledger_copy_is_transactional(void)
{
    Budget budget;
    budget_init(&budget, 1u * MIB);
    static const char css[] = "body{color:#123456}";
    unsigned char *bytes = budget_malloc(&budget, sizeof(css) - 1u);
    if (bytes == NULL) return false;
    memcpy(bytes, css, sizeof(css) - 1u);
    BrowserSharedBody *body = browser_shared_body_take(
        &budget, bytes, sizeof(css) - 1u);
    StylesheetDocumentResources original = {.budget = &budget};
    bool okay = body != NULL
        && stylesheet_document_resources_retain(
            &original, "https://ledger.test/style.css",
            "https://ledger.test/cdn/style.css", "no-referrer", body,
            sizeof(css) - 1u, true, TILEFINCH_CREDENTIALS_OMIT, NULL)
        && stylesheet_document_resources_retain(
            &original, "https://ledger.test/second.css",
            "https://ledger.test/second.css", "strict-origin", body,
            sizeof(css) - 1u, false, TILEFINCH_CREDENTIALS_INCLUDE, NULL);
    browser_shared_body_release(body);
    if (okay) {
        original.items[0].rules_applied = true;
        original.items[0].truncated = true;
        original.items[1].state = STYLESHEET_DOCUMENT_RESOURCE_TERMINAL_FAILURE;
        original.items[1].attempts = 3u;
        size_t owned = budget.current;
        /* Every URL-copy refusal rolls back without modifying the incumbent. */
        for (size_t failure = 0u; failure < 3u && okay; failure++) {
            StylesheetDocumentResources refused = {0};
            budget_inject_failure_after(&budget, failure);
            okay = !stylesheet_document_resources_copy_for_rebuild(
                &refused, &original);
            budget_clear_failure_injection(&budget);
            okay = okay && refused.count == 0u && refused.budget == NULL
                && budget.current == owned && original.items[0].rules_applied;
        }
        StylesheetDocumentResources copied = {0};
        okay = okay && stylesheet_document_resources_copy_for_rebuild(
            &copied, &original);
        if (okay) {
            okay = copied.count == 2u
                && copied.items[0].url != original.items[0].url
                && copied.items[0].response_url != original.items[0].response_url
                && copied.items[0].body == original.items[0].body
                && copied.items[0].rules_applied
                && copied.items[0].truncated && copied.items[0].cors_validated
                && copied.items[0].credentials == TILEFINCH_CREDENTIALS_OMIT
                && strcmp(copied.items[0].response_url,
                          "https://ledger.test/cdn/style.css") == 0
                && strcmp(copied.items[0].response_referrer_policy,
                          "no-referrer") == 0
                && copied.items[1].state
                    == STYLESHEET_DOCUMENT_RESOURCE_TERMINAL_FAILURE
                && copied.items[1].attempts == 3u;
            stylesheet_document_resources_destroy(&original);
            okay = okay && copied.items[0].body != NULL
                && memcmp(copied.items[0].body->data, css, sizeof(css) - 1u) == 0;
        }
        stylesheet_document_resources_destroy(&copied);
    }
    stylesheet_document_resources_destroy(&original);
    return okay && budget.current == 0u;
}

static bool test_rebuild_preserves_admitted_links(void)
{
    static const char page[] = "https://admission.test/page";
    static const char html[] = "<!doctype html><html><head>"
        "<link rel=stylesheet href=a.css></head><body>"
        "<link rel=stylesheet href=b.css><div id=target>x</div></body></html>";
    static const char next_html[] = "<!doctype html><html><head>"
        "<style>@import 'new.css';</style>"
        "<link rel=stylesheet href=a.css><link rel=stylesheet href=a.css>"
        "<link rel=stylesheet href=new.css>"
        "<style>#target{color:#334455}</style></head><body>"
        "<link rel=stylesheet href=b.css><div id=target>x</div></body></html>";
    static const char removed_html[] = "<!doctype html><html><head>"
        "<link rel=stylesheet href=a.css><link rel=stylesheet href=new.css>"
        "</head><body><link rel=stylesheet disabled href=b.css>"
        "<div id=target>x</div></body></html>";
    static const char absent_html[] = "<!doctype html><html><head>"
        "<link rel=stylesheet href=a.css><link rel=stylesheet href=new.css>"
        "</head><body><div id=target>x</div></body></html>";
    static const char nonce_html[] = "<!doctype html><html><head>"
        "<link rel=stylesheet href=a.css nonce=wrong>"
        "<link rel=stylesheet href=new.css nonce=allowed></head><body>"
        "<link rel=stylesheet href=b.css nonce=allowed>"
        "<div id=target>x</div></body></html>";
    static const char forbidden_html[] = "<!doctype html><html><head>"
        "<link rel=stylesheet href=new.css nonce=allowed></head><body>"
        "<link rel=stylesheet href=b.css nonce=wrong>"
        "<div id=target>x</div></body></html>";
    Budget budget;
    budget_init(&budget, 8u * MIB);
    bool installed = budget_install_lexbor(&budget);
    StylesheetDocumentResources resources = {.budget = &budget};
    const char *names[] = {"a.css", "b.css", "new.css"};
    const char *css[] = {"#target{color:#112233}",
        "#target{color:#556677}", "#target{color:#778899}"};
    bool ok = installed;
    for (size_t i = 0; i < 3u && ok; i++) {
        size_t length = strlen(css[i]);
        unsigned char *bytes = budget_malloc(&budget, length);
        if (bytes == NULL) { ok = false; break; }
        memcpy(bytes, css[i], length);
        BrowserSharedBody *body = browser_shared_body_take(&budget, bytes, length);
        char url[128];
        snprintf(url, sizeof(url), "https://admission.test/%s", names[i]);
        ok = body != NULL && stylesheet_document_resources_retain(
            &resources, url, url, "no-referrer", body, length, false,
            TILEFINCH_CREDENTIALS_INCLUDE, NULL);
        browser_shared_body_release(body);
    }
    /* Later irrelevant markup must not extend the reservation walk after
       both previously admitted links have been found. */
    char large_next[65536];
    size_t large_length = strlen(next_html);
    memcpy(large_next, next_html, large_length);
    for (size_t i = 0; i < 3000u; i++) {
        static const char extra[] = "<div>x</div>";
        memcpy(large_next + large_length, extra, sizeof(extra) - 1u);
        large_length += sizeof(extra) - 1u;
    }
    large_next[large_length] = '\0';
    const char *inputs[] = {html, large_next, removed_html, absent_html,
        nonce_html, forbidden_html};
    const uint32_t colors[] = {0x556677, 0x556677, 0x778899, 0x778899,
        0x556677, 0x778899};
    const bool applied[][3] = {{true,true,false}, {true,true,false},
        {true,false,true}, {true,false,true}, {false,true,false}, {false,false,true}};
    for (size_t pass = 0; pass < 6u && ok; pass++) {
        PocDocument document = {0};
        Stylesheet sheet = {0};
        ExternalStylesheetStats stats = {0};
        StylesheetDocumentResources staged = {0};
        if (pass >= 4u) {
            resources.items[0].rules_applied = true;
            resources.items[1].rules_applied = true;
            resources.items[2].rules_applied = false;
        }
        ok = document_parse(&document, &budget, inputs[pass], strlen(inputs[pass]), 17);
        if (ok && pass >= 4u) {
            static const char headers[] = "content-security-policy: style-src 'nonce-allowed'\n";
            ok = tilefinch_csp_parse_response_headers(&document.content_security_policy,
                page, headers, sizeof(headers) - 1u, false)
                && document_nonce_hiding_enable(&document);
        }
        ok = ok
            && stylesheet_build(&sheet, &budget, &document, 480)
            && stylesheet_document_resources_copy_for_rebuild(&staged, &resources);
        if (ok && pass == 1u) {
            size_t owned = budget.current;
            Stylesheet refused = {0};
            budget_inject_failure_after(&budget, 0u);
            ok = !stylesheet_build(&refused, &budget, &document, 480);
            budget_clear_failure_injection(&budget);
            stylesheet_destroy(&refused);
            ok = ok && budget.current == owned
                && resources.items[0].rules_applied && resources.items[1].rules_applied
                && staged.items[0].rules_applied && staged.items[1].rules_applied;
            budget_inject_failure_after(&budget, 0u);
            bool refused_load = !stylesheets_load_external_tracked_with_context(
                &document, &sheet, &budget, page, page, "no-referrer", 2u,
                4096u, 4096u, 1000, NULL, NULL, &staged, &stats);
            budget_clear_failure_injection(&budget);
            ok = ok && refused_load && budget.current == owned
                && resources.items[0].rules_applied && resources.items[1].rules_applied
                && staged.items[0].rules_applied && staged.items[1].rules_applied;
        }
        if (ok) ok = stylesheets_load_external_tracked_with_context(
            &document, &sheet, &budget, page, page, "no-referrer", pass >= 4u ? 1u : 2u,
            4096u, 4096u, 1000, NULL, NULL, &staged, &stats);
        lxb_dom_node_t *target = document.html == NULL ? NULL : find_element_id(
            lxb_dom_interface_node(document.html), "target");
        uint32_t color = target == NULL ? 0u : style_for_node(&sheet, target, NULL).color;
        ok = ok && color == colors[pass] && stats.attempted == (pass >= 4u ? 1u : 2u)
            && staged.items[0].rules_applied == applied[pass][0]
            && staged.items[1].rules_applied == applied[pass][1]
            && staged.items[2].rules_applied == applied[pass][2];
        if (pass == 1u) ok = ok && stats.duplicate >= 1u;
        if (!ok) fprintf(stderr, "admission pass=%zu color=%06x attempted=%zu flags=%d/%d/%d\n",
            pass, color, stats.attempted, staged.items[0].rules_applied,
            staged.items[1].rules_applied, staged.items[2].rules_applied);
        if (ok) {
            stylesheet_document_resources_destroy(&resources);
            resources = staged;
            memset(&staged, 0, sizeof(staged));
        }
        stylesheet_document_resources_destroy(&staged);
        stylesheet_destroy(&sheet);
        document_destroy(&document);
    }
    stylesheet_document_resources_destroy(&resources);
    ok = ok && budget.current == 0u;
    if (installed) ok = budget_uninstall_lexbor(&budget) && ok;
    return ok;
}

/* A rebuild whose previous pass applied an @import (never a <link>) must not
   treat a DOM beyond the reservation walk's node bound as cancelled, and
   must not walk the whole document a second time looking for the import.
   Parsing and document refresh cap a document at 65,536 nodes, so the
   extra nodes are attached directly, as the paths that tolerate a failed
   refresh leave a live DOM. */
static bool test_rebuild_with_import_survives_large_document(void)
{
    static const char page[] = "https://admission.test/page";
    static const char html[] = "<!doctype html><html><head>"
        "<link rel=stylesheet href=a.css>"
        "<style>@import 'imp.css';</style></head><body>"
        "<div id=target>x</div></body></html>";
    const size_t extra_nodes = 70000u;
    Budget budget;
    budget_init(&budget, 96u * MIB);
    bool installed = budget_install_lexbor(&budget);
    StylesheetDocumentResources resources = {.budget = &budget};
    const char *names[] = {"a.css", "imp.css"};
    const char *css[] = {"#target{color:#112233}",
        "#target{background-color:#445566}"};
    bool ok = installed;
    for (size_t i = 0; i < 2u && ok; i++) {
        size_t length = strlen(css[i]);
        unsigned char *bytes = budget_malloc(&budget, length);
        if (bytes == NULL) { ok = false; break; }
        memcpy(bytes, css[i], length);
        BrowserSharedBody *body = browser_shared_body_take(&budget, bytes, length);
        char url[128];
        snprintf(url, sizeof(url), "https://admission.test/%s", names[i]);
        ok = body != NULL && stylesheet_document_resources_retain(
            &resources, url, url, "no-referrer", body, length, false,
            TILEFINCH_CREDENTIALS_INCLUDE, NULL);
        browser_shared_body_release(body);
    }
    PocDocument document = {0};
    Stylesheet sheet = {0};
    ExternalStylesheetStats stats = {0};
    StylesheetDocumentResources staged = {0};
    if (ok) {
        /* The previous pass applied both: a.css by link, imp.css by import. */
        resources.items[0].rules_applied = true;
        resources.items[1].rules_applied = true;
        resources.items[0].link_originated = true;
    }
    ok = ok && document_parse(&document, &budget, html, sizeof(html) - 1u, 17);
    lxb_dom_node_t *target = !ok ? NULL : find_element_id(
        lxb_dom_interface_node(document.html), "target");
    lxb_dom_node_t *body = target == NULL ? NULL : target->parent;
    ok = ok && body != NULL;
    for (size_t i = 0; i < extra_nodes && ok; i++) {
        lxb_dom_element_t *element = lxb_dom_document_create_element(
            body->owner_document, (const lxb_char_t *) "b", 1, NULL);
        ok = element != NULL;
        if (ok) lxb_dom_node_insert_child(body, lxb_dom_interface_node(element));
    }
    ok = ok && stylesheet_build(&sheet, &budget, &document, 480)
        && stylesheet_document_resources_copy_for_rebuild(&staged, &resources);
    bool loaded = ok && stylesheets_load_external_tracked_with_context(
        &document, &sheet, &budget, page, page, "no-referrer", 4u,
        4096u, 4096u, 60000, NULL, NULL, &staged, &stats);
    ComputedStyle style = {0};
    if (target != NULL) style = style_for_node(&sheet, target, NULL);
    /* One document walk (plus a few nodes of reservation) is the cost; a
       second full walk would double it. */
    bool single_walk = stats.work_units < extra_nodes + extra_nodes / 2u;
    if (!loaded || style.color != 0x112233u || style.background != 0x445566u
        || !single_walk)
        fprintf(stderr, "large import rebuild ok=%d loaded=%d color=%06x "
                "background=%06x work=%zu\n", ok, loaded,
                (unsigned) style.color, (unsigned) style.background,
                stats.work_units);
    ok = ok && loaded && style.color == 0x112233u
        && style.background == 0x445566u && single_walk
        && staged.items[0].rules_applied;
    stylesheet_document_resources_destroy(&staged);
    stylesheet_destroy(&sheet);
    document_destroy(&document);
    stylesheet_document_resources_destroy(&resources);
    ok = ok && budget.current == 0u;
    if (installed) ok = budget_uninstall_lexbor(&budget) && ok;
    return ok;
}

/* An @import replayed from the ledger's retained body is applied by the
   rebuild like a fetched one, so the pass must record it as applied: the
   suffix loader seeds its URL deduplication from that bit, and a later
   link to the imported URL is a duplicate, not a second application. */
static bool test_rebuild_records_retained_import_as_applied(void)
{
    static const char page[] = "https://admission.test/page";
    static const char html[] = "<!doctype html><html><head>"
        "<link rel=stylesheet href=main.css></head><body>"
        "<div id=target>x</div></body></html>";
    static const char imported[] = "https://admission.test/imp.css";
    Budget budget;
    budget_init(&budget, 8u * MIB);
    bool installed = budget_install_lexbor(&budget);
    StylesheetDocumentResources resources = {.budget = &budget};
    const char *names[] = {"main.css", "imp.css"};
    const char *css[] = {"@import 'imp.css';#target{color:#112233}",
        "#target{background-color:#445566}"};
    bool ok = installed;
    for (size_t i = 0; i < 2u && ok; i++) {
        size_t length = strlen(css[i]);
        unsigned char *bytes = budget_malloc(&budget, length);
        if (bytes == NULL) { ok = false; break; }
        memcpy(bytes, css[i], length);
        BrowserSharedBody *body = browser_shared_body_take(&budget, bytes, length);
        char url[128];
        snprintf(url, sizeof(url), "https://admission.test/%s", names[i]);
        ok = body != NULL && stylesheet_document_resources_retain(
            &resources, url, url, "no-referrer", body, length, false,
            TILEFINCH_CREDENTIALS_INCLUDE, NULL);
        browser_shared_body_release(body);
    }
    PocDocument document = {0};
    Stylesheet sheet = {0};
    ExternalStylesheetStats stats = {0};
    StylesheetDocumentResources staged = {0};
    ok = ok && document_parse(&document, &budget, html, sizeof(html) - 1u, 17)
        && stylesheet_build(&sheet, &budget, &document, 480)
        && stylesheet_document_resources_copy_for_rebuild(&staged, &resources)
        && stylesheets_load_external_tracked_with_context(
            &document, &sheet, &budget, page, page, "no-referrer", 4u,
            4096u, 4096u, 1000, NULL, NULL, &staged, &stats);
    lxb_dom_node_t *target = !ok ? NULL : find_element_id(
        lxb_dom_interface_node(document.html), "target");
    ComputedStyle style = target == NULL ? (ComputedStyle) {0}
        : style_for_node(&sheet, target, NULL);
    bool import_applied = stylesheet_document_resources_link_applied(
        &staged, page, imported, sizeof(imported) - 1u);
    ok = ok && target != NULL && stats.retained_body_hits == 2u
        && stats.imports_loaded == 1u
        && style.color == 0x112233u && style.background == 0x445566u
        && staged.items[0].rules_applied && import_applied;
    /* A link appended later to the imported URL is the same sheet. */
    lxb_dom_element_t *link = !ok ? NULL : lxb_dom_document_create_element(
        target->owner_document, (const lxb_char_t *) "link", 4, NULL);
    ok = ok && link != NULL
        && lxb_dom_element_set_attribute(link, (const lxb_char_t *) "rel", 3,
               (const lxb_char_t *) "stylesheet", 10) != NULL
        && lxb_dom_element_set_attribute(link, (const lxb_char_t *) "href", 4,
               (const lxb_char_t *) imported, sizeof(imported) - 1u) != NULL;
    if (ok) lxb_dom_node_insert_child(target->parent,
                                      lxb_dom_interface_node(link));
    ExternalStylesheetStats suffix_stats = {0};
    lxb_dom_node_t *suffix[1] = {link == NULL ? NULL
                                 : lxb_dom_interface_node(link)};
    FetchScheduler *scheduler = ok
        ? fetch_scheduler_create(&budget, 1, 4096) : NULL;
    ok = ok && scheduler != NULL
        && stylesheets_append_ordered_suffix_with_context(
            &sheet, &budget, suffix, 1, page, page, "no-referrer",
            &document.content_security_policy, 4u, 4096u, 4096u, 1000,
            scheduler, NULL, &staged, &suffix_stats)
        && suffix_stats.duplicate == 1u && suffix_stats.attempted == 0u;
    fetch_scheduler_destroy(scheduler);
    if (!ok) fprintf(stderr, "retained import hits=%zu imports=%zu "
        "color=%06x background=%06x applied=%d suffix dup=%zu attempted=%zu\n",
        stats.retained_body_hits, stats.imports_loaded,
        (unsigned) style.color, (unsigned) style.background,
        (int) import_applied, suffix_stats.duplicate,
        suffix_stats.attempted);
    stylesheet_document_resources_destroy(&staged);
    stylesheet_destroy(&sheet);
    document_destroy(&document);
    stylesheet_document_resources_destroy(&resources);
    ok = ok && budget.current == 0u;
    if (installed) ok = budget_uninstall_lexbor(&budget) && ok;
    return ok;
}

/* A retained @import the rebuild skips (here past the byte budget; the
   memory-pressure skip takes the same return) put no rule in the sheet, so
   the pass must not record it as applied: a link appended later to the
   imported URL then applies its rules instead of being a duplicate. */
static bool test_rebuild_skipped_retained_import_is_not_applied(void)
{
    static const char page[] = "https://admission.test/page";
    static const char html[] = "<!doctype html><html><head>"
        "<link rel=stylesheet href=main.css></head><body>"
        "<div id=target>x</div></body></html>";
    static const char imported[] = "https://admission.test/imp.css";
    Budget budget;
    budget_init(&budget, 8u * MIB);
    bool installed = budget_install_lexbor(&budget);
    StylesheetDocumentResources resources = {.budget = &budget};
    const char *names[] = {"main.css", "imp.css"};
    /* main.css (about 1.5 KiB) is charged before its import; imp.css
       (3 KiB) then no longer fits the 4 KiB total. */
    char main_css[1600], imported_css[3100];
    int main_length = snprintf(main_css, sizeof(main_css),
        "@import 'imp.css';#target{color:#112233}/*%01400d*/", 0);
    int imported_length = snprintf(imported_css, sizeof(imported_css),
        "#target{background-color:#445566}/*%03000d*/", 0);
    const char *css[] = {main_css, imported_css};
    bool ok = installed && main_length > 1400 && imported_length > 3000;
    for (size_t i = 0; i < 2u && ok; i++) {
        size_t length = strlen(css[i]);
        unsigned char *bytes = budget_malloc(&budget, length);
        if (bytes == NULL) { ok = false; break; }
        memcpy(bytes, css[i], length);
        BrowserSharedBody *body = browser_shared_body_take(&budget, bytes, length);
        char url[128];
        snprintf(url, sizeof(url), "https://admission.test/%s", names[i]);
        ok = body != NULL && stylesheet_document_resources_retain(
            &resources, url, url, "no-referrer", body, length, false,
            TILEFINCH_CREDENTIALS_INCLUDE, NULL);
        browser_shared_body_release(body);
    }
    PocDocument document = {0};
    Stylesheet sheet = {0};
    ExternalStylesheetStats stats = {0};
    StylesheetDocumentResources staged = {0};
    ok = ok && document_parse(&document, &budget, html, sizeof(html) - 1u, 17)
        && stylesheet_build(&sheet, &budget, &document, 480)
        && stylesheet_document_resources_copy_for_rebuild(&staged, &resources)
        && stylesheets_load_external_tracked_with_context(
            &document, &sheet, &budget, page, page, "no-referrer", 4u,
            4096u, 4096u, 1000, NULL, NULL, &staged, &stats);
    lxb_dom_node_t *target = !ok ? NULL : find_element_id(
        lxb_dom_interface_node(document.html), "target");
    ComputedStyle style = target == NULL ? (ComputedStyle) {0}
        : style_for_node(&sheet, target, NULL);
    bool import_applied = stylesheet_document_resources_link_applied(
        &staged, page, imported, sizeof(imported) - 1u);
    bool skipped = ok && target != NULL && stats.skipped_limit == 1u
        && style.color == 0x112233u && style.background != 0x445566u
        && staged.items[0].rules_applied && !import_applied;
    /* A link appended later to the imported URL applies it. */
    lxb_dom_element_t *link = !skipped ? NULL : lxb_dom_document_create_element(
        target->owner_document, (const lxb_char_t *) "link", 4, NULL);
    ok = skipped && link != NULL
        && lxb_dom_element_set_attribute(link, (const lxb_char_t *) "rel", 3,
               (const lxb_char_t *) "stylesheet", 10) != NULL
        && lxb_dom_element_set_attribute(link, (const lxb_char_t *) "href", 4,
               (const lxb_char_t *) imported, sizeof(imported) - 1u) != NULL;
    if (ok) lxb_dom_node_insert_child(target->parent,
                                      lxb_dom_interface_node(link));
    ExternalStylesheetStats suffix_stats = {0};
    lxb_dom_node_t *suffix[1] = {link == NULL ? NULL
                                 : lxb_dom_interface_node(link)};
    FetchScheduler *scheduler = ok
        ? fetch_scheduler_create(&budget, 1, 4096) : NULL;
    ok = ok && scheduler != NULL
        && stylesheets_append_ordered_suffix_with_context(
            &sheet, &budget, suffix, 1, page, page, "no-referrer",
            &document.content_security_policy, 4u, 4096u, 4096u, 1000,
            scheduler, NULL, &staged, &suffix_stats);
    fetch_scheduler_destroy(scheduler);
    ComputedStyle after = target == NULL ? (ComputedStyle) {0}
        : style_for_node(&sheet, target, NULL);
    ok = ok && suffix_stats.attempted == 1u
        && after.background == 0x445566u
        && stylesheet_document_resources_link_applied(
               &staged, page, imported, sizeof(imported) - 1u);
    if (!ok) fprintf(stderr, "skipped retained import skipped=%d limit=%zu "
        "color=%06x background=%06x applied=%d suffix dup=%zu "
        "attempted=%zu after=%06x\n", (int) skipped, stats.skipped_limit,
        (unsigned) style.color, (unsigned) style.background,
        (int) import_applied, suffix_stats.duplicate,
        suffix_stats.attempted, (unsigned) after.background);
    stylesheet_document_resources_destroy(&staged);
    stylesheet_destroy(&sheet);
    document_destroy(&document);
    stylesheet_document_resources_destroy(&resources);
    ok = ok && budget.current == 0u;
    if (installed) ok = budget_uninstall_lexbor(&budget) && ok;
    return ok;
}

/* A sheet parsed in slices (stopping after every rule) must equal the
   same source parsed whole: rule order, layers, cascade keys, declarations
   and variables. The synthetic source nests style rules in named layers,
   media and supports blocks (which a slice may stop inside) and in an
   anonymous layer and a container query (which it parses whole). */
static uint64_t sliced_sheet_digest(const Stylesheet *sheet)
{
    uint64_t hash = UINT64_C(1469598103934665603);
#define SLICED_MIX(value) do { \
        hash ^= (uint64_t) (value); hash *= UINT64_C(1099511628211); \
    } while (0)
    for (size_t i = 0; i < sheet->count; i++) {
        const StyleRule *rule = &sheet->rules[i];
        for (size_t k = 0; k < rule->selector_length; k++)
            SLICED_MIX((unsigned char) rule->selector[k]);
        SLICED_MIX(rule->declaration_index);
        SLICED_MIX(rule->origin);
        SLICED_MIX(rule->layer);
        SLICED_MIX(rule->specificity);
        SLICED_MIX(rule->order);
        SLICED_MIX(rule->important);
        SLICED_MIX(rule->pseudo);
    }
    SLICED_MIX(sheet->count);
    SLICED_MIX(sheet->declaration_count);
    SLICED_MIX(sheet->variable_count);
    SLICED_MIX(sheet->layer_count);
    SLICED_MIX(sheet->next_order);
#undef SLICED_MIX
    return hash;
}

static char *sliced_parse_source(size_t *length)
{
    size_t capacity = 256u * 1024u;
    char *css = malloc(capacity);
    if (css == NULL) return NULL;
    size_t used = 0;
#define SLICED_APPEND(...) do { \
        int written = snprintf(css + used, capacity - used, __VA_ARGS__); \
        if (written < 0 || (size_t) written >= capacity - used) { \
            free(css); return NULL; } \
        used += (size_t) written; \
    } while (0)
    SLICED_APPEND("@layer base, components, utilities;"
                  ":root{--tone:#102030;--gap:3px}");
    SLICED_APPEND("@layer base{");
    for (int i = 0; i < 120; i++)
        SLICED_APPEND(".b%d,.b%d>i{margin-left:%dpx;color:#%06x}",
                      i, i, i % 9, i * 4099 & 0xffffff);
    SLICED_APPEND("@media (min-width:1px){");
    for (int i = 0; i < 60; i++)
        SLICED_APPEND(".m%d{padding:%dpx var(--gap)}", i, i % 5);
    SLICED_APPEND("@supports (display:flex){");
    for (int i = 0; i < 40; i++)
        SLICED_APPEND(".s%d{display:flex;--local%d:%d}", i, i, i);
    SLICED_APPEND("}}}");
    SLICED_APPEND("@layer{");
    for (int i = 0; i < 30; i++)
        SLICED_APPEND(".a%d{border-top:%dpx solid red}", i, i % 4);
    SLICED_APPEND("}");
    SLICED_APPEND("@container (min-width:100px){");
    for (int i = 0; i < 20; i++)
        SLICED_APPEND(".q%d{width:%dpx}", i, 10 + i);
    SLICED_APPEND("}");
    SLICED_APPEND("@font-face{font-family:Sliced;src:url(/f.woff2)}"
                  "@keyframes spin{to{opacity:.5}}");
    SLICED_APPEND("@layer utilities{");
    for (int i = 0; i < 150; i++)
        SLICED_APPEND(".u%d{color:var(--tone)!important;"
                      "font-family:Sliced}.u%d:hover{opacity:.%d}",
                      i, i, i % 9 + 1);
    SLICED_APPEND(".nest{color:#111;& .child{color:#222}"
                  "@media (min-width:1px){margin:1px}}");
    SLICED_APPEND("@media (max-width:1px){.never{color:red}}");
    SLICED_APPEND("@media (min-width:1px){:root{--tone:#405060}}}");
    SLICED_APPEND(".tail{color:var(--tone)}");
#undef SLICED_APPEND
    *length = used;
    return css;
}

static bool test_sliced_parse_matches_whole_parse(void)
{
    size_t length = 0;
    char *css = sliced_parse_source(&length);
    if (css == NULL) return false;
    uint64_t digests[2] = {0};
    size_t steps = 0;
    bool ok = true;
    for (int sliced = 0; sliced < 2 && ok; sliced++) {
        Budget budget;
        budget_init(&budget, 32u * MIB);
        bool installed = budget_install_lexbor(&budget);
        PocDocument document = {0};
        static const char html[] = "<p class=tail>x</p>";
        Stylesheet sheet = {0};
        ok = installed
            && document_parse(&document, &budget, html, sizeof(html) - 1u,
                              17)
            && stylesheet_build(&sheet, &budget, &document, 480);
        if (ok && !sliced) {
            ok = stylesheet_add_css_from_context(
                &sheet, css, length, "https://sliced.test/a.css", "", NULL);
        } else if (ok) {
            StyleCssSlicedParse *parse = stylesheet_sliced_parse_begin(
                &sheet, css, length, "https://sliced.test/a.css", "", NULL);
            StyleCssSliceResult result = STYLE_CSS_SLICE_FAILED;
            size_t progress = stylesheet_sliced_parse_progress(parse);
            ok = progress == 0 && stylesheet_sliced_parse_progress(NULL) == 0;
            /* A deadline already past stops after every rule. */
            do {
                result = parse == NULL ? STYLE_CSS_SLICE_FAILED
                    : stylesheet_sliced_parse_step(parse, 1u);
                size_t next = stylesheet_sliced_parse_progress(parse);
                ok = ok && next >= progress && next <= length
                    /* Reading progress must not itself advance the clock. */
                    && stylesheet_sliced_parse_progress(parse) == next;
                progress = next;
                steps++;
            } while (ok && result == STYLE_CSS_SLICE_MORE && steps < 100000u);
            ok = ok && result == STYLE_CSS_SLICE_DONE && progress == length;
            stylesheet_sliced_parse_release(parse);
        }
        if (ok) digests[sliced] = sliced_sheet_digest(&sheet);
        stylesheet_destroy(&sheet);
        document_destroy(&document);
        if (installed) ok = budget_uninstall_lexbor(&budget) && ok;
        ok = ok && budget.current == 0
            && budget_active_allocations(&budget, NULL) == 0;
    }
    free(css);
    /* Several hundred top-level and nested rules: the slices are many. */
    bool equal = ok && digests[0] == digests[1] && steps > 300u;
    if (!equal) {
        fprintf(stderr, "sliced parse ok=%d digests=%016llx/%016llx "
                        "steps=%zu\n", ok, (unsigned long long) digests[0],
                (unsigned long long) digests[1], steps);
    }
    return equal;
}

/* Abandoning a sliced parse midway leaves a sheet that can still be
   destroyed and reclaims every allocation. */
static bool test_sliced_parse_release_midway(void)
{
    size_t length = 0;
    char *css = sliced_parse_source(&length);
    if (css == NULL) return false;
    Budget budget;
    budget_init(&budget, 32u * MIB);
    bool installed = budget_install_lexbor(&budget);
    PocDocument document = {0};
    static const char html[] = "<p>x</p>";
    Stylesheet sheet = {0};
    bool ok = installed
        && document_parse(&document, &budget, html, sizeof(html) - 1u, 17)
        && stylesheet_build(&sheet, &budget, &document, 480);
    StyleCssSlicedParse *parse = ok ? stylesheet_sliced_parse_begin(
        &sheet, css, length, NULL, NULL, NULL) : NULL;
    for (int i = 0; ok && i < 25; i++)
        ok = stylesheet_sliced_parse_step(parse, 1u) == STYLE_CSS_SLICE_MORE;
    ok = ok && sheet.rule_batch_active;
    stylesheet_sliced_parse_release(parse);
    ok = ok && !sheet.rule_batch_active;
    stylesheet_destroy(&sheet);
    document_destroy(&document);
    if (installed) ok = budget_uninstall_lexbor(&budget) && ok;
    free(css);
    return ok && budget.current == 0
        && budget_active_allocations(&budget, NULL) == 0;
}

static const StyleRule *sliced_find_rule(const Stylesheet *sheet,
                                         const char *selector)
{
    size_t length = strlen(selector);
    for (size_t i = 0; i < sheet->count; i++) {
        if (sheet->rules[i].selector_length == length
            && memcmp(sheet->rules[i].selector, selector, length) == 0)
            return &sheet->rules[i];
    }
    return NULL;
}

/* A sliced pass that defers a large first sheet stops there: the second
   link and a later <style> are neither queued nor parsed until the deferred
   parse finishes, and appending them afterwards keeps document order (the
   second sheet's rule wins). Before the fix, queueing the second link
   flushed (and deferred) the first, the second link was queued anyway and
   the pass's final flush parsed it at once, ahead of the first sheet. */
static bool test_sliced_pass_stops_at_deferred_sheet(void)
{
    static const char document_url[] = "https://slice-order.test/page.html";
    static const char first_url[] = "https://slice-order.test/a.css";
    static const char second_url[] = "https://slice-order.test/b.css";
    static const char html[] =
        "<!doctype html><link rel=stylesheet href=a.css>"
        "<link rel=stylesheet href=b.css>"
        "<style>.inline-after{margin-left:7px}</style>"
        "<body><div id=target class=probe>ordered</div></body>";
    size_t first_capacity = 40u * 1024u;
    char *first_body = malloc(first_capacity);
    if (first_body == NULL) return false;
    size_t used = 0;
    for (int i = 0; used + 64u < first_capacity - 64u; i++) {
        int written = snprintf(first_body + used, first_capacity - used,
                               ".filler%d{margin-top:%dpx}", i, i % 7);
        if (written <= 0) break;
        used += (size_t) written;
    }
    snprintf(first_body + used, first_capacity - used,
             ".probe{color:#111111}");
    const StylesheetReplayRecord replay[] = {{
        .url = first_url, .body = first_body, .effective_url = first_url,
        .request_referer = document_url,
        .request_sec_fetch_site = "same-origin",
        .request_credential_origin = document_url,
        .request_initiator_url = document_url,
        .request_referrer_source = document_url,
        .request_referrer_policy = "unsafe-url",
        .response_cache_control = "max-age=3600", .status = 200
    }, {
        .url = second_url,
        .body = ".probe{color:#222222}.only-second{color:#333333}",
        .effective_url = second_url,
        .request_referer = document_url,
        .request_sec_fetch_site = "same-origin",
        .request_credential_origin = document_url,
        .request_initiator_url = document_url,
        .request_referrer_source = document_url,
        .request_referrer_policy = "unsafe-url",
        .response_cache_control = "max-age=3600", .status = 200
    }};
    char replay_directory[128] = {0};
    bool replay_written = write_stylesheet_replay(
        replay_directory, replay, sizeof(replay) / sizeof(replay[0]));
    Budget budget;
    budget_init(&budget, 16u * MIB);
    bool installed = budget_install_lexbor(&budget);
    PocDocument document = {0};
    Stylesheet stylesheet = {0};
    StylesheetDocumentResources resources = {0};
    ExternalStylesheetStats stats = {0};
    StylesheetParseDeferral deferral = { .minimum_bytes = 16u * 1024u };
    FetchScheduler *scheduler = NULL;
    bool replaying = false;
    ViewportContext viewport;
    bool ok = replay_written && installed
        && viewport_context_init(&viewport, 480, 272, 480, 272)
        && document_parse(&document, &budget, html, sizeof(html) - 1u, 17)
        && stylesheet_build_context_deferred(
               &stylesheet, &budget, &document, &viewport)
        && (scheduler = fetch_scheduler_create(
                &budget, 4, 4u * 128u * 1024u)) != NULL;
    lxb_dom_node_t *root = document.html == NULL ? NULL
        : lxb_dom_interface_node(document.html);
    lxb_dom_node_t *first_link = find_element_href(root, "a.css");
    lxb_dom_node_t *second_link = find_element_href(root, "b.css");
    lxb_dom_node_t *inline_style = NULL;
    for (lxb_dom_node_t *node = second_link; node != NULL;
         node = node->next) {
        size_t length = 0;
        const char *name = document_element_name(node, &length);
        if (name != NULL && length == 5 && memcmp(name, "style", 5) == 0) {
            inline_style = node;
            break;
        }
    }
    if (ok) {
        char error[256] = {0};
        replaying = fetch_trace_replay_begin(
            replay_directory, error, sizeof(error));
        ok = replaying && first_link != NULL && second_link != NULL
            && inline_style != NULL
            && stylesheets_load_external_sliced(
                   &document, &stylesheet, &budget, document_url,
                   document_url, "unsafe-url", 4, 256u * 1024u,
                   128u * 1024u, 1000, scheduler, NULL, &resources, &stats,
                   &deferral);
    }
    /* The pass stopped at the deferred first sheet. */
    bool stopped = ok && deferral.parse != NULL
        && deferral.element == first_link
        && sliced_find_rule(&stylesheet, ".only-second") == NULL
        && sliced_find_rule(&stylesheet, ".inline-after") == NULL;
    StyleCssSliceResult step = STYLE_CSS_SLICE_MORE;
    for (size_t i = 0; stopped && step == STYLE_CSS_SLICE_MORE
                       && i < 100000u; i++)
        step = stylesheet_parse_deferral_step(&deferral, 1u, &stats);
    stylesheet_parse_deferral_release(&deferral);
    lxb_dom_node_t *suffix[] = { second_link, inline_style };
    size_t consumed = 0;
    bool appended = stopped && step == STYLE_CSS_SLICE_DONE
        && stylesheets_append_ordered_suffix_sliced(
               &stylesheet, &budget, suffix, 2, document_url, document_url,
               "unsafe-url", &document.content_security_policy, 4,
               256u * 1024u, 128u * 1024u, 1000, scheduler, NULL,
               &resources, &stats, &deferral, &consumed)
        && deferral.parse == NULL && consumed == 2
        && (!stylesheet.rule_batch_active
            || stylesheet_end_rule_batch(&stylesheet));
    lxb_dom_node_t *target = find_element_id(root, "target");
    ComputedStyle computed = appended
        ? style_for_node(&stylesheet, target, NULL) : (ComputedStyle) {0};
    bool ordered = appended && target != NULL && computed.color == 0x222222
        && sliced_find_rule(&stylesheet, ".only-second") != NULL
        && sliced_find_rule(&stylesheet, ".inline-after") != NULL;
    if (!ordered) {
        fprintf(stderr, "sliced pass ok=%d stopped=%d step=%d appended=%d "
                        "consumed=%zu color=%06x rules=%zu second=%d\n",
                ok, stopped, (int) step, appended, consumed,
                (unsigned) computed.color, stylesheet.count,
                sliced_find_rule(&stylesheet, ".only-second") != NULL);
    }
    if (replaying) fetch_trace_end();
    stylesheet_parse_deferral_release(&deferral);
    fetch_scheduler_destroy(scheduler);
    stylesheet_document_resources_destroy(&resources);
    stylesheet_destroy(&stylesheet);
    document_destroy(&document);
    bool clean = budget.current == 0;
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    if (replay_written) remove_stylesheet_replay(
        replay_directory, sizeof(replay) / sizeof(replay[0]));
    free(first_body);
    return ordered && clean;
}

static bool test_compressed_stylesheet_replaced_by_same_length_cache_entry(void)
{
    static const char html_first[] =
        "<!doctype html><link rel=stylesheet "
        "href='https://fixture.test/same-len.css'>"
        "<body id=target class=target>hi</body>";
    static const char html_cors[] =
        "<!doctype html><link rel=stylesheet crossorigin=use-credentials "
        "href='https://fixture.test/same-len.css'>"
        "<body id=target class=target>hi</body>";
    static const char doc_url[] = "https://fixture.test/page";
    static const char css_url[] = "https://fixture.test/same-len.css";
    /* Build two distinct CSS payloads of identical length (>= 4096 B so LZ
       compression replaces entry->body with entry->compressed_body). */
    char css_a[4608];
    char css_b[4608];
    memset(css_a, ' ', sizeof(css_a));
    memset(css_b, ' ', sizeof(css_b));
    static const char rule_a[] = ".target{color:#ff0000}/*";
    static const char rule_b[] = ".target{color:#00ff00}/*";
    memcpy(css_a, rule_a, sizeof(rule_a) - 1u);
    memcpy(css_b, rule_b, sizeof(rule_b) - 1u);
    css_a[sizeof(css_a) - 3u] = '*';
    css_a[sizeof(css_a) - 2u] = '/';
    css_a[sizeof(css_a) - 1u] = '\0';
    css_b[sizeof(css_b) - 3u] = '*';
    css_b[sizeof(css_b) - 2u] = '/';
    css_b[sizeof(css_b) - 1u] = '\0';

    const StylesheetReplayRecord replay_a[] = {
        {
            .url = css_url,
            .body = css_a,
            .effective_url = css_url,
            .request_referer = doc_url,
            .request_sec_fetch_site = "same-origin",
            .request_credential_origin = doc_url,
            .request_initiator_url = doc_url,
            .request_referrer_source = doc_url,
            .request_referrer_policy = "strict-origin-when-cross-origin",
            .response_referrer_policy = "strict-origin-when-cross-origin",
            .response_cache_control = "no-store",
            .status = 200
        }
    };
    const StylesheetReplayRecord replay_b[] = {
        {
            .url = css_url,
            .body = css_b,
            .effective_url = css_url,
            .request_sec_fetch_mode = "cors",
            .request_referer = doc_url,
            .request_origin = "https://fixture.test",
            .request_sec_fetch_site = "same-origin",
            .request_credential_origin = doc_url,
            .request_initiator_url = doc_url,
            .request_referrer_source = doc_url,
            .request_referrer_policy = "strict-origin-when-cross-origin",
            .response_referrer_policy = "strict-origin-when-cross-origin",
            .response_cache_control = "max-age=3600",
            .status = 200,
            .request_enforce_cors = true
        }
    };
    char replay_dir_a[128] = {0};
    char replay_dir_b[128] = {0};
    bool written_a = write_stylesheet_replay(
        replay_dir_a, replay_a, sizeof(replay_a) / sizeof(replay_a[0]));
    bool written_b = write_stylesheet_replay(
        replay_dir_b, replay_b, sizeof(replay_b) / sizeof(replay_b[0]));
    Budget budget;
    budget_init(&budget, 8u * MIB);
    bool installed = budget_install_lexbor(&budget);
    BrowserSession session = {0};
    PocDocument doc1 = {0}, doc2 = {0};
    Stylesheet sheet1 = {0}, seed_sheet = {0}, sheet2 = {0}, sheet3 = {0};
    StylesheetDocumentResources resources = {0}, seed_resources = {0};
    ExternalStylesheetStats stats = {0};
    bool replaying = false;
    bool ok = written_a && written_b && installed
        && browser_session_init(&session, &budget, 512u * 1024u)
        && document_parse(&doc1, &budget, html_first, sizeof(html_first) - 1u, 11)
        && document_parse(&doc2, &budget, html_cors, sizeof(html_cors) - 1u, 12)
        && stylesheet_build(&sheet1, &budget, &doc1, 480);
    if (ok) {
        char error[256] = {0};
        replaying = fetch_trace_replay_begin(replay_dir_a, error, sizeof(error));
        ok = replaying && stylesheets_load_external_tracked_with_context(
            &doc1, &sheet1, &budget, doc_url, doc_url,
            "strict-origin-when-cross-origin", 4, 8192, 8192, 1000, NULL,
            &session, &resources, &stats);
    }
    if (replaying) {
        fetch_trace_end();
        replaying = false;
    }
    size_t saved = stylesheet_document_resources_compress_bodies(&resources);
    ok = ok && saved > 0 && resources.count == 1
        && resources.items[0].body == NULL
        && resources.items[0].compressed_body != NULL;

    /* A replay decodes only a temporary lease. Keep the compressed source
       for the next rebuild instead of pinning both representations. */
    if (ok) {
        const BrowserSharedBody *source = resources.items[0].compressed_body;
        size_t hits = resources.retained_body_hits;
        stylesheet_destroy(&sheet1);
        memset(&stats, 0, sizeof(stats));
        ok = stylesheet_build(&sheet1, &budget, &doc1, 480)
            && stylesheets_load_external_tracked_with_context(
                &doc1, &sheet1, &budget, doc_url, doc_url,
                "strict-origin-when-cross-origin", 4, 8192, 8192, 1000, NULL,
                &session, &resources, &stats)
            && resources.retained_body_hits == hits + 1u
            && resources.items[0].compressed_body == source
            && resources.items[0].body == NULL;
    }

    /* Seed the HTTP session cache for the same URL (CORS use-credentials) with
       css_b, which has the EXACT SAME byte length as css_a. */
    memset(&stats, 0, sizeof(stats));
    if (ok) {
        char error[256] = {0};
        replaying = fetch_trace_replay_begin(replay_dir_b, error, sizeof(error));
        ok = replaying
            && stylesheet_build(&seed_sheet, &budget, &doc2, 480)
            && stylesheets_load_external_tracked_with_context(
                   &doc2, &seed_sheet, &budget, doc_url, doc_url,
                   "strict-origin-when-cross-origin", 4, 8192, 8192, 1000, NULL,
                   &session, &seed_resources, &stats);
    }
    if (replaying) {
        fetch_trace_end();
        replaying = false;
    }
    stylesheet_document_resources_destroy(&seed_resources);
    stylesheet_destroy(&seed_sheet);

    /* Loading the CORS link into `resources` bypasses the non-CORS compressed
       document resource and hits the HTTP cache with retained_data=true and
       identical length. The ledger must replace the old compressed body with
       css_b, NOT keep compressed css_a. */
    memset(&stats, 0, sizeof(stats));
    ok = ok
        && stylesheet_build(&sheet2, &budget, &doc2, 480)
        && stylesheets_load_external_tracked_with_context(
               &doc2, &sheet2, &budget, doc_url, doc_url,
               "strict-origin-when-cross-origin", 4, 8192, 8192, 1000, NULL,
               &session, &resources, &stats);
    ok = ok && stats.cache_hits == 1 && resources.count == 1
        && resources.items[0].compressed_body == NULL
        && resources.items[0].body != NULL;

    /* Rebuild a third sheet from the updated document resource and verify
       the new color (#00ff00) applies rather than stale compressed #ff0000. */
    memset(&stats, 0, sizeof(stats));
    ok = ok && stylesheet_build(&sheet3, &budget, &doc2, 480)
        && stylesheets_load_external_tracked_with_context(
               &doc2, &sheet3, &budget, doc_url, doc_url,
               "strict-origin-when-cross-origin", 4, 8192, 8192, 1000, NULL,
               &session, &resources, &stats);
    if (ok) {
        lxb_dom_node_t *target = find_element_id(
            doc2.html == NULL ? NULL : lxb_dom_interface_node(doc2.html),
            "target");
        ComputedStyle body_style = style_for_node(&sheet3, target, NULL);
        ok = target != NULL && body_style.color == 0x00ff00;
    }
    stylesheet_document_resources_destroy(&resources);
    stylesheet_destroy(&sheet3);
    stylesheet_destroy(&sheet2);
    stylesheet_destroy(&sheet1);
    document_destroy(&doc2);
    document_destroy(&doc1);
    browser_session_destroy(&session);
    bool clean = budget.current == 0;
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    if (written_a) remove_stylesheet_replay(
        replay_dir_a, sizeof(replay_a) / sizeof(replay_a[0]));
    if (written_b) remove_stylesheet_replay(
        replay_dir_b, sizeof(replay_b) / sizeof(replay_b[0]));
    return ok && clean;
}

/* A data: URL is a stylesheet's whole text: linked or imported, however
   long, it applies without a request, and again on a rebuild. */
static bool test_data_url_stylesheets(void)
{
    enum { PADDING = 9000 };
    Budget budget;
    budget_init(&budget, 8u * MIB);
    bool installed = budget_install_lexbor(&budget);
    size_t size = 2u * PADDING + 2048u;
    char *html = malloc(size), *padding = malloc(PADDING + 1u);
    if (html == NULL || padding == NULL) return false;
    memset(padding, 'x', PADDING);
    padding[PADDING] = '\0';
    int length = snprintf(html, size,
        "<!doctype html><link rel=stylesheet "
        /* #a{color:#112233} */
        "href='data:text/css;base64,I2F7Y29sb3I6IzExMjIzM30='>"
        "<link rel=stylesheet "
        "href=' DATA:text/css;charset=utf-8,/*%s*/%%23b{color:%%23223344}'>"
        "<style>@import \"data:text/css,/*%s*/%%23c{color:%%23334455}\";"
        "</style>"
        /* Not CSS, and malformed. */
        "<link rel=stylesheet href='data:text/plain,%%23d{color:%%23ff0000}'>"
        "<link rel=stylesheet href='data:text/css;base64,%%%%%%'>"
        /* The sheet's own address is no base. */
        "<link rel=stylesheet href=\"data:text/css,@import 'x.css';\">"
        "<body><p id=a></p><p id=b></p><p id=c></p><p id=d></p>",
        padding, padding);
    PocDocument document = {0};
    StylesheetDocumentResources resources = {0};
    bool ok = installed && length > 0 && (size_t) length < size
        && document_parse(&document, &budget, html, (size_t) length, 17);
    static const char document_url[] = "https://document.example/page";
    for (unsigned pass = 0; ok && pass < 2; pass++) {
        Stylesheet sheet = {0};
        ExternalStylesheetStats stats = {0};
        ok = stylesheet_build(&sheet, &budget, &document, 480)
            && stylesheets_load_external_tracked_with_context(
                   &document, &sheet, &budget, document_url, document_url,
                   "", 16, 262144, 262144, 1000, NULL, NULL,
                   &resources, &stats);
        lxb_dom_node_t *root = lxb_dom_interface_node(document.html);
        static const struct { const char *id; uint32_t color; } expected[] = {
            {"a", 0x112233}, {"b", 0x223344}, {"c", 0x334455}, {"d", 0}
        };
        for (size_t i = 0; ok && i < 4; i++) {
            lxb_dom_node_t *node = find_element_id(root, expected[i].id);
            ComputedStyle style = style_for_node(&sheet, node, NULL);
            ok = node != NULL && style.color == expected[i].color;
            if (!ok)
                fprintf(stderr, "data: sheet pass=%u %s color=%06x\n", pass,
                        expected[i].id, (unsigned) style.color);
        }
        stylesheet_destroy(&sheet);
    }
    char link[PADDING + 128];
    snprintf(link, sizeof(link),
             " DATA:text/css;charset=utf-8,/*%s*/%%23b{color:%%23223344}",
             padding);
    static const char plain[] = "data:text/plain,%23d{color:%23ff0000}";
    ok = ok && stylesheet_document_resources_link_state(
                   &resources, document_url, link, strlen(link))
                   == STYLESHEET_DOCUMENT_RESOURCE_LOADED
        && stylesheet_document_resources_link_applied(
               &resources, document_url, link, strlen(link))
        && stylesheet_document_resources_link_state(
               &resources, document_url, plain, sizeof(plain) - 1u)
               == STYLESHEET_DOCUMENT_RESOURCE_TERMINAL_FAILURE;
    free(html);
    free(padding);
    stylesheet_document_resources_destroy(&resources);
    document_destroy(&document);
    bool clean = budget.current == 0;
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

static bool test_resource_admission(void)
{
    return resource_timeout_ms(100.0, 50.25, 100) == 49
        && resource_timeout_ms(100.0, 99.75, 100) == 1
        && resource_timeout_ms(100.0, 100.0, 100) == 0
        && resource_timeout_ms(100.0, 101.0, 100) == 0
        && resource_timeout_ms(100.0, 10.0, 20) == 20
        && resource_timeout_ms((double)LONG_MAX, 0, LONG_MAX) == LONG_MAX
        && resource_room(1024, 100, 500) == 424
        && resource_room(1024, 100, 924) == 0
        && resource_room(1024, 1025, 0) == 0
        && resource_room(SIZE_MAX, SIZE_MAX - 5, 6) == 0;
}

int main(int argc, char **argv)
{
    if (argc == 2 && strcmp(argv[1], "--lease-owners-only") == 0)
        return test_evicting_one_of_two_lease_owners()
            && test_evicting_owner_of_a_fetched_response()
            && test_evicted_markup_follows_its_own_alias()
            && test_eviction_takes_whole_surfaces()
            && test_eviction_counts_leases_and_retained_markup()
            && test_replacing_one_of_two_lease_owners()
            && test_refreshing_one_of_two_lease_owners() ? 0 : 1;
    if (argc == 2 && strcmp(argv[1], "--skipped-import-only") == 0)
        return test_rebuild_skipped_retained_import_is_not_applied() ? 0 : 1;
    if (argc == 2 && strcmp(argv[1], "--retained-admission-only") == 0)
        return test_rebuild_preserves_admitted_links() ? 0 : 1;
    if (argc == 2 && strcmp(argv[1], "--retained-import-only") == 0)
        return test_rebuild_records_retained_import_as_applied() ? 0 : 1;
    if (argc == 2 && strcmp(argv[1], "--complete-census-only") == 0)
        return test_complete_selector_census_reopens_retained_sources_once() ? 0 : 1;
#define RUN_TEST(test) do {                                                  \
    if (!(test)()) {                                                         \
        fprintf(stderr, "stylesheet resource test failed: %s\n", #test);   \
        return 1;                                                            \
    }                                                                        \
} while (0)
    RUN_TEST(test_resource_admission);
    RUN_TEST(test_data_url_stylesheets);
    RUN_TEST(test_nonmatching_media_settles_without_applying);
    RUN_TEST(test_sliced_parse_matches_whole_parse);
    RUN_TEST(test_sliced_parse_release_midway);
    RUN_TEST(test_sliced_pass_stops_at_deferred_sheet);
    RUN_TEST(test_response_ledger_copy_is_transactional);
    RUN_TEST(test_fetched_stylesheet_publication_refusal_sweep);
    RUN_TEST(test_redirected_publication_refusal_sweep);
    RUN_TEST(test_resource_ledger_url_and_provenance_refusals);
    RUN_TEST(test_rebuild_preserves_admitted_links);
    RUN_TEST(test_rebuild_with_import_survives_large_document);
    RUN_TEST(test_rebuild_records_retained_import_as_applied);
    RUN_TEST(test_rebuild_skipped_retained_import_is_not_applied);
    RUN_TEST(test_integrity_mismatch_rejects_stylesheet);
    RUN_TEST(test_integrity_is_scoped_to_each_link_element);
    RUN_TEST(test_integrity_rechecks_cross_origin_redirect);
    RUN_TEST(test_sheet_type_and_empty_address);
    if (!test_motion_origin_case(true)
        || !test_motion_origin_case(false)) {
        fprintf(stderr, "stylesheet resource test failed: motion origin\n");
        return 1;
    }
    RUN_TEST(test_matching_duplicate_promotes_queued_response);
    RUN_TEST(test_inactive_declared_themes_do_not_consume_quota);
    RUN_TEST(test_initial_link_uses_document_context_and_attribute_policy);
    RUN_TEST(test_author_rules_follow_document_input_order);
    RUN_TEST(test_inline_import_precedes_its_local_rules);
    RUN_TEST(test_http_error_is_terminal);
    RUN_TEST(test_redirected_stylesheet_base_survives_retention);
    RUN_TEST(test_absent_response_policy_uses_default_for_import);
    RUN_TEST(test_stale_304_merges_response_policy);
    RUN_TEST(test_image_admission_matches_loader_cap);
    RUN_TEST(test_unknown_cache_provenance_is_bypassed);
    RUN_TEST(test_css_images_keep_declaring_source_context);
    RUN_TEST(test_css_data_svg_mask_uses_bounded_image_pipeline);
    RUN_TEST(test_webp_url_preserves_authored_resource);
    RUN_TEST(test_icon_images_do_not_spend_image_count);
    RUN_TEST(test_image_limits_record_no_failure);
    RUN_TEST(test_image_failure_records_follow_retries);
    RUN_TEST(test_priority_rollback_keeps_adopted_surface);
    RUN_TEST(test_given_up_priority_request_is_adopted);
    RUN_TEST(test_cancelled_image_releases_slot_under_pressure);
    RUN_TEST(test_parked_request_room_counts_for_waiting);
    RUN_TEST(test_parked_request_is_not_adopted_across_documents);
    RUN_TEST(test_replayed_cancel_is_not_parked);
    RUN_TEST(test_reparked_request_keeps_its_bound);
    RUN_TEST(test_css_paint_layers_keep_distinct_resources);
    RUN_TEST(test_invalid_href_has_terminal_state);
    RUN_TEST(test_blocker_bypasses_fresh_cached_stylesheet);
    RUN_TEST(test_cors_stylesheet_uses_partitioned_resource_cache);
    RUN_TEST(test_cors_stylesheet_reuses_document_preload);
    RUN_TEST(test_opaque_origin_resource_authority);
    RUN_TEST(test_stylesheet_pressure_omits_optional_sheet);
    RUN_TEST(test_pressure_ignores_unmatched_media);
    RUN_TEST(test_pressure_large_sheet_keeps_relevant_rules);
    RUN_TEST(test_pressure_partial_sheet_preserves_later_byte_quota);
    RUN_TEST(test_stylesheet_cost_estimate_bounds_parsed_cost);
    RUN_TEST(test_stylesheet_admission_uses_parsed_cost);
    RUN_TEST(test_compiled_fragment_reuses_external_css_with_new_inline_css);
    RUN_TEST(test_parsed_ir_is_viewport_bound_and_fails_closed);
    RUN_TEST(test_ir_capture_bounds_transient_storage);
    RUN_TEST(test_uncacheable_retained_css_skips_ir_capture);
    RUN_TEST(test_complete_selector_census_reopens_retained_sources_once);
    RUN_TEST(test_dynamic_selector_census_is_bounded_and_retained);
    RUN_TEST(test_left_out_filter_tells_classes_apart);
    RUN_TEST(test_complete_rules_prefix_scanner);
    RUN_TEST(test_truncated_sheet_applies_only_complete_rules);
    RUN_TEST(test_large_sheet_admitted_by_memory);
    RUN_TEST(test_large_sheet_priority_window_counts_elements);
    RUN_TEST(test_large_sheet_priority_window_walk_cap);
    RUN_TEST(test_dynamic_selector_sample_counts_nodes);
    RUN_TEST(test_evicting_one_of_two_lease_owners);
    RUN_TEST(test_evicting_owner_of_a_fetched_response);
    RUN_TEST(test_evicted_markup_follows_its_own_alias);
    RUN_TEST(test_refresh_pixel_lease);
    RUN_TEST(test_eviction_takes_whole_surfaces);
    RUN_TEST(test_eviction_counts_leases_and_retained_markup);
    RUN_TEST(test_replacing_one_of_two_lease_owners);
    RUN_TEST(test_refreshing_one_of_two_lease_owners);
    RUN_TEST(test_compressed_stylesheet_replaced_by_same_length_cache_entry);
#undef RUN_TEST
    puts("stylesheet resource tests passed");
    return 0;
}

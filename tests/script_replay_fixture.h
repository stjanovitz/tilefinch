#ifndef TILEFINCH_TEST_SCRIPT_REPLAY_FIXTURE_H
#define TILEFINCH_TEST_SCRIPT_REPLAY_FIXTURE_H

#include "tilefinch/url.h"
#include "tilefinch/user_agent.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

typedef struct {
    const char *url;
    const char *source;
    const char *referrer_url;
    const char *referrer_policy;
    const char *response_referrer_policy;
    size_t delay_pumps;
    bool external_cancel;
    bool transport_failure;
    bool module;
    bool validate_request_context;
    bool document;
    /* A same-origin page fetch() rather than a script element. */
    bool fetch;
} ScriptReplayRecord;

static uint64_t replay_body_hash(const char *data, size_t length)
{
    uint64_t value = UINT64_C(14695981039346656037);
    for (size_t i = 0; i < length; i++) {
        value ^= (unsigned char) data[i];
        value *= UINT64_C(1099511628211);
    }
    return value;
}

static bool write_module_replay_metadata(
    FILE *meta, const ScriptReplayRecord *record, size_t length)
{
    char origin[TILEFINCH_ORIGIN_SERIALIZED_LIMIT];
    char document_url[TILEFINCH_URL_SERIALIZED_LIMIT];
    if (meta == NULL || record == NULL
        || !tilefinch_url_origin(record->url, origin, sizeof(origin))) {
        return false;
    }
    int document_length = snprintf(
        document_url, sizeof(document_url), "%s/", origin);
    if (document_length <= 0
        || (size_t) document_length >= sizeof(document_url)) return false;
    const char *referrer_source = record->referrer_url == NULL
        ? document_url : record->referrer_url;
    const char *referrer_policy = record->referrer_policy == NULL
        ? "" : record->referrer_policy;
    bool cors = record->module || record->fetch;
    bool contextual = cors || record->validate_request_context;
    char referer[TILEFINCH_URL_SERIALIZED_LIMIT];
    if (!fetch_compute_referrer(
            referrer_source, record->url, referrer_policy,
            referer, sizeof(referer))) return false;
    bool success = !record->transport_failure;
    uint64_t body_hash = replay_body_hash(
        success ? record->source : "", success ? length : 0);
    bool written = fprintf(
        meta,
        "psp-http-trace=10\n"
        "cookie-values=redacted\n"
        "method=GET\nurl=%s\nlogical-request-url=%s\nsuccess=%d\n"
        "async-delay-pumps=%zu\nexternal-cancel=%d\n"
        "transport-timeout=0\nredirect-origin-tainted=0\nerror=%s\n"
        "request-body-length=0\n"
        "request-body-hash=cbf29ce484222325\n"
        "request-content-type=\n"
        "request-cookie-bytes=0\nrequest-has-cf-clearance=0\n"
        "request-extra-header-bytes=0\nrequest-extra-header-shape=\n"
        "request-allow-http-errors=1\nrequest-enforce-cors=%d\n"
        "request-redirect-same-origin-only=%d\n"
        "request-cors-cached-response-validated=0\n"
        "request-if-none-match=\nrequest-if-modified-since=\n"
        "request-referer=%s\nrequest-origin=%s\nrequest-accept=%s\n"
        "request-sec-fetch-dest=%s\nrequest-sec-fetch-mode=%s\n"
        "request-sec-fetch-site=%s\n"
        "request-send-client-hints=0\nrequest-client-hint-tokens=\n"
        "request-client-hint-origin=\nrequest-send-low-client-hints=1\n"
        "request-sec-fetch-user=0\nrequest-upgrade-insecure=0\n"
        "request-user-agent=" TILEFINCH_BROWSER_USER_AGENT "\n"
        "request-diagnostic-mobile-safari=0\nrequest-credentials=%d\n"
        "request-credential-origin=%s\nrequest-initiator-url=%s\n"
        "request-referrer-source=%s\nrequest-referrer-policy=%s\n"
        "status=%d\nlength=%zu\nresponse-body-hash=%016llx\n"
        "effective-url=%s\ncontent-type=%s\netag=\nlast-modified=\n"
        "cf-mitigated=\naccept-ch=\ncritical-ch=\nserver=%s\ncf-ray=\n"
        "response-referrer-policy-metadata-valid=1\n"
        "response-referrer-policy-present=%d\n"
        "response-referrer-policy=%s\n"
        "response-security-headers-truncated=0\n"
        "response-header-count=%d\nset-cookie-count=0\n",
        record->url, record->url, success ? 1 : 0, record->delay_pumps,
        record->external_cancel ? 1 : 0,
        success ? "" : "fixture transport failure",
        cors ? 1 : 0, record->fetch ? 1 : 0, contextual ? referer : "",
        cors ? origin : "",
        contextual ? "*/*" : "",
        record->fetch ? "empty" : contextual ? "script" : "",
        cors ? "cors" : contextual ? "no-cors" : "",
        contextual ? "same-origin" : "",
        cors ? 2 : 0,
        contextual ? (cors ? origin : document_url) : "",
        contextual ? document_url : "",
        contextual ? referrer_source : "",
        contextual ? referrer_policy : "",
        success ? 200 : 0, length,
        (unsigned long long) body_hash, success ? record->url : "",
        success ? "text/javascript" : "", success ? "fixture" : "",
        record->response_referrer_policy == NULL ? 0 : 1,
        record->response_referrer_policy == NULL
            ? "" : record->response_referrer_policy,
        success ? (record->response_referrer_policy == NULL ? 1 : 2) : 0)
        > 0;
    if (written && success) {
        written = fprintf(
            meta, "response-header-0=content-type: text/javascript\n") > 0;
    }
    if (written && success && record->response_referrer_policy != NULL) {
        written = fprintf(
            meta, "response-header-1=referrer-policy: %s\n",
            record->response_referrer_policy) > 0;
    }
    return written;
}

static bool write_replay_fixture(
    char directory[128], const ScriptReplayRecord *records, size_t count)
{
    snprintf(directory, 128, "%s", "/tmp/tilefinch-dynamic-script-XXXXXX");
    if (mkdtemp(directory) == NULL) return false;
    bool ok = true;
    for (size_t i = 0; ok && i < count; i++) {
        char body_path[192], meta_path[192];
        ok = snprintf(body_path, sizeof(body_path), "%s/%04zu.body",
                      directory, i) > 0
            && snprintf(meta_path, sizeof(meta_path), "%s/%04zu.meta",
                        directory, i) > 0;
        FILE *body = ok ? fopen(body_path, "wb") : NULL;
        size_t length = records[i].transport_failure
            ? 0 : strlen(records[i].source);
        bool body_written = body != NULL
            && fwrite(records[i].source, 1, length, body) == length;
        bool body_closed = body != NULL && fclose(body) == 0;
        if (!body_written || !body_closed) {
            ok = false;
            break;
        }
        FILE *meta = fopen(meta_path, "wb");
        if (meta == NULL) { ok = false; break; }
        bool written = records[i].document
            ? fprintf(meta,
                "psp-http-trace=3\nmethod=GET\nurl=%s\nsuccess=1\n"
                "async-delay-pumps=0\nexternal-cancel=0\ntransport-timeout=0\n"
                "error=\nrequest-body-length=0\n"
                "request-body-hash=cbf29ce484222325\n"
                "request-cookie-bytes=0\nrequest-has-cf-clearance=0\n"
                "request-extra-header-bytes=0\nrequest-send-client-hints=0\n"
                "request-send-low-client-hints=1\nrequest-sec-fetch-user=1\n"
                "request-upgrade-insecure=1\nstatus=200\nlength=%zu\n"
                "effective-url=%s\ncontent-type=text/html; charset=utf-8\n"
                "etag=\nlast-modified=\ncf-mitigated=\naccept-ch=\n"
                "critical-ch=\nserver=fixture\ncf-ray=\n"
                "response-header-count=1\nset-cookie-count=0\n"
                "response-header-0=content-type: text/html; charset=utf-8\n",
                records[i].url, length, records[i].url) > 0
            : write_module_replay_metadata(meta, &records[i], length);
        ok = written && fclose(meta) == 0;
    }
    char clock_path[192];
    if (ok && snprintf(clock_path, sizeof(clock_path), "%s/trace.meta",
                       directory) > 0) {
        FILE *clock = fopen(clock_path, "wb");
        ok = clock != NULL
            && fprintf(clock,
                       "psp-http-trace-clock=1\norigin-ms=1000\n") > 0
            && fclose(clock) == 0;
    } else ok = false;
    return ok;
}

static void remove_replay_fixture(const char *directory, size_t count)
{
    if (directory == NULL || directory[0] == '\0') return;
    char path[192];
    for (size_t i = 0; i < count; i++) {
        if (snprintf(path, sizeof(path), "%s/%04zu.body", directory, i) > 0) {
            (void) unlink(path);
        }
        if (snprintf(path, sizeof(path), "%s/%04zu.meta", directory, i) > 0) {
            (void) unlink(path);
        }
    }
    if (snprintf(path, sizeof(path), "%s/trace.meta", directory) > 0) {
        (void) unlink(path);
    }
    (void) rmdir(directory);
}

#endif

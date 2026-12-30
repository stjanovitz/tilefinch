/* Airlock LibFuzzer target: HTTP response security metadata, URL parsers and
   normalizers, RFC 6265 cookie jar + overlays + date parser, client hints, and
   SafePath validation. Asserts zero Budget leaks after every input. */
#include "fuzz_airlock.h"

#include "tilefinch/budget.h"
#include "tilefinch/fetch.h"
#include "tilefinch/request_context.h"
#include "tilefinch/security_gate.h"
#include "tilefinch/session.h"
#include "tilefinch/url.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int tilefinch_fuzz_http_cookies_paths_one_input(const uint8_t *data,
                                                size_t size)
{
    if (size > 16u * 1024u) size = 16u * 1024u;
    Budget budget;
    budget_init(&budget, 2u * 1024u * 1024u);

    /* 1. Raw HTTP response security metadata snapshot + date parser. */
    FetchResponseSecurityMetadata metadata;
    fetch_response_security_metadata_reset(&metadata);
    (void) fetch_response_security_metadata_from_snapshot(
        &metadata, (const char *) data, size, (size > 0 && (data[0] & 1u) != 0));
    int64_t parsed_epoch = 0;
    (void) browser_cookie_parse_date((const char *) data,
                                     size < 128u ? size : 128u, &parsed_epoch);

    /* 2. URL parsers, normalizers, IPv4 classification, percent-decode, and
       SafePath across all modes. */
    char input[512];
    size_t copy = size < sizeof(input) - 1u ? size : sizeof(input) - 1u;
    if (copy != 0) memcpy(input, data, copy);
    input[copy] = '\0';

    TilefinchUrl url_view;
    if (tilefinch_url_parse(input, &url_view)) {
        (void) tilefinch_url_is_secure(&url_view);
        unsigned char ipv4[4];
        (void) tilefinch_host_ipv4(input + url_view.host_offset,
                                   url_view.host_length, ipv4);
    }
    (void) tilefinch_url_parse_long(input, &url_view);
    char out[512];
    (void) tilefinch_url_normalize(input, out, sizeof(out));
    (void) tilefinch_url_request_key(input, out, sizeof(out));
    (void) tilefinch_url_resolve("https://sub.fuzz.test/a/b/c?x=1", input,
                                 out, sizeof(out));
    (void) tilefinch_url_upgrade_to_https(input, out, sizeof(out));
    (void) tilefinch_url_site_key(input, out, sizeof(out));
    (void) tilefinch_url_origin(input, out, sizeof(out));
    (void) tilefinch_referrer_policy_code(input, copy, true);
    (void) tilefinch_security_gate_safe_path(input, TILEFINCH_SAFE_PATH_LEAF);
    (void) tilefinch_security_gate_safe_path(input, TILEFINCH_SAFE_PATH_CONFIG);
    (void) tilefinch_security_gate_safe_path(input,
                                             TILEFINCH_SAFE_PATH_STORAGE_DIR);
    char decode_buf[256];
    size_t dcopy = size < sizeof(decode_buf) - 1u ? size
                                                  : sizeof(decode_buf) - 1u;
    if (dcopy != 0) memcpy(decode_buf, data, dcopy);
    decode_buf[dcopy] = '\0';
    (void) tilefinch_url_percent_decode(decode_buf);

    /* 3. BrowserSession cookie jar, overlays, and client hints. */
    BrowserSession session = {0};
    if (browser_session_init(&session, &budget, 64u * 1024u)) {
        const char *req_url = "https://app.fuzz.test/dir/page";
        TilefinchRequestContext ctx = {0};
        ctx.target_url = req_url;
        ctx.top_level_url = "https://app.fuzz.test/";
        ctx.initiator_url = "https://app.fuzz.test/";
        ctx.destination = TILEFINCH_DESTINATION_DOCUMENT;
        ctx.credentials = TILEFINCH_CREDENTIALS_INCLUDE;

        size_t pos = 0;
        for (unsigned line = 0; line < 16u && pos < size; line++) {
            size_t end = pos;
            while (end < size && data[end] != '\n' && end - pos < 511u) end++;
            char cookie_line[512];
            size_t len = end - pos;
            if (len != 0) memcpy(cookie_line, data + pos, len);
            cookie_line[len] = '\0';
            if ((line & 1u) == 0) {
                (void) browser_session_cookie_set_http_context(
                    &session, &ctx, cookie_line);
            } else {
                (void) browser_session_cookie_set_context(
                    &session, &ctx, cookie_line);
            }
            pos = end < size ? end + 1u : size;
        }

        char header_buf[4096];
        (void) browser_session_cookie_header_context(
            &session, &ctx, header_buf, sizeof(header_buf));
        uint64_t fp = 0;
        (void) browser_session_cookie_header_fingerprint_context(
            &session, &ctx, &fp);
        char *script_copy = NULL;
        if (browser_session_cookie_get_copy(&session, &ctx, &script_copy)) {
            budget_free(&budget, script_copy);
        }

        BrowserCookieOverlay *overlay =
            browser_session_cookie_overlay_create(&budget, &session);
        if (overlay != NULL) {
            (void) browser_cookie_overlay_set_http_context(
                overlay, &ctx, input);
            char *overlay_header = NULL;
            if (browser_cookie_overlay_header_copy(
                    overlay, &ctx, &budget, &overlay_header)) {
                budget_free(&budget, overlay_header);
            }
            browser_cookie_overlay_destroy(overlay);
        }

        (void) browser_session_client_hints_put(&session, req_url, input);
        char ch_tokens[128], ch_origin[128];
        (void) browser_session_client_hints_get(
            &session, req_url, ch_tokens, sizeof(ch_tokens),
            ch_origin, sizeof(ch_origin));
        (void) browser_session_cookie_clear_domain(&session, req_url);
        browser_session_destroy(&session);
    }

    if (budget.current != 0) {
        fprintf(stderr, "fuzz_http_cookies_paths leak: budget.current=%zu\n",
                budget.current);
        abort();
    }
    return 0;
}

#ifndef TILEFINCH_FUZZ_COMBINED_SMOKE
int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    return tilefinch_fuzz_http_cookies_paths_one_input(data, size);
}
#endif

/* Airlock LibFuzzer target: CSP header parser, CORP evaluator, multi-hop
   framing gate, URL resolution, and SafePath validator. */
#include "fuzz_airlock.h"

#include "tilefinch/content_security_policy.h"
#include "tilefinch/security_gate.h"
#include "tilefinch/url.h"

#include <string.h>

int tilefinch_fuzz_csp_security_gate_one_input(const uint8_t *data, size_t size)
{
    if (size > 16u * 1024u) size = 16u * 1024u;
    const char *text = (const char *) data;

    TilefinchContentSecurityPolicy csp;
    if (tilefinch_csp_parse_response_headers(
            &csp, "https://fuzz.test/app/page.html", text, size, false)) {
        (void) tilefinch_security_gate_eval_allowed(
            &csp, TILEFINCH_SECURITY_EVAL_SCRIPT, true);
        (void) tilefinch_security_gate_eval_allowed(
            &csp, TILEFINCH_SECURITY_EVAL_WORKER_TIMER, true);
        (void) tilefinch_security_gate_eval_allowed(
            &csp, TILEFINCH_SECURITY_EVAL_WASM, false);
        (void) tilefinch_csp_allows_request(
            &csp, TILEFINCH_DESTINATION_SCRIPT, "https://cdn.fuzz.test/a.js");
        (void) tilefinch_csp_allows_worker(
            &csp, "blob:https://fuzz.test/worker-1");
        const char *ancestors[2] = {
            "https://parent.fuzz.test/",
            "https://top.fuzz.test/"
        };
        (void) tilefinch_security_gate_frame_ancestors_allowed(
            &csp, "https://fuzz.test/app/page.html", ancestors, 2u,
            text, size);
    }

    TilefinchSecurityCorpCheck corp = {
        .initiator_url = "https://app.fuzz.test/",
        .response_url = "https://cdn.other.test/img.png",
        .initiator_opaque = (size > 0 && (data[0] & 1u) != 0),
        .credentials = TILEFINCH_CREDENTIALS_OMIT,
        .response_headers = text,
        .response_headers_length = size,
        .response_headers_truncated = (size > 0 && (data[0] & 2u) != 0),
    };
    (void) tilefinch_security_gate_corp_allows(&corp);

    char input[256];
    size_t copy = size < sizeof(input) - 1u ? size : sizeof(input) - 1u;
    if (copy != 0) memcpy(input, data, copy);
    input[copy] = '\0';

    char resolved[512];
    (void) tilefinch_url_resolve("https://fuzz.test/dir/index.html", input,
                                 resolved, sizeof(resolved));
    (void) tilefinch_security_gate_is_secure_context(input, resolved);
    (void) tilefinch_security_gate_safe_path(input, TILEFINCH_SAFE_PATH_LEAF);
    (void) tilefinch_security_gate_safe_path(input, TILEFINCH_SAFE_PATH_CONFIG);
    (void) tilefinch_security_gate_safe_path(
        input, TILEFINCH_SAFE_PATH_STORAGE_DIR);
    return 0;
}

#ifndef TILEFINCH_FUZZ_COMBINED_SMOKE
int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    return tilefinch_fuzz_csp_security_gate_one_input(data, size);
}
#endif

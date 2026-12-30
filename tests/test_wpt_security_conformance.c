/* Offline WPT-derived security conformance suite exercising the central
   security policy gate and end-to-end JS runtime enforcement:
   1. Fetch §4.9 Cross-Origin-Resource-Policy (raw & structured headers)
   2. CSP3 multi-hop frame-ancestors & X-Frame-Options (including double-framing
      and sandboxed opaque-origin middle frames)
   3. W3C Secure Contexts §3.2 (document_url + top_level_url)
   4. CSP3 WebAssembly ('wasm-unsafe-eval' / 'unsafe-eval' / intersection)
      both at the policy gate and end-to-end via WebAssembly.compile()
   5. CSP3 Worker string setTimeout/setInterval enforcement end-to-end
   6. SafePath validation for leaf, config, and storage directory paths */

#include "tilefinch/binary_cursor.h"
#include "tilefinch/budget.h"
#include "tilefinch/content_security_policy.h"
#include "tilefinch/document.h"
#include "tilefinch/feed_view.h"
#include "tilefinch/fetch.h"
#include "tilefinch/integer_math.h"
#include "tilefinch/js_runtime.h"
#include "tilefinch/layout.h"
#include "tilefinch/security_gate.h"
#include "tilefinch/session.h"

#include <stdio.h>
#include <string.h>

#define CHECK(cond) do {                                                     \
    if (!(cond)) {                                                           \
        fprintf(stderr, "wpt-security CHECK failed at %s:%d: %s\n",          \
                __FILE__, __LINE__, #cond);                                  \
        return 1;                                                            \
    }                                                                        \
} while (0)

static int test_wpt_fetch_corp(void)
{
    /* Absent CORP allows cross-origin no-cors. */
    TilefinchSecurityCorpCheck check = {
        .initiator_url = "https://app.site.test/index.html",
        .response_url = "https://cdn.other.test/pic.png",
        .initiator_opaque = false,
        .credentials = TILEFINCH_CREDENTIALS_OMIT,
        .response_headers = "content-type: image/png\n",
        .response_headers_length = sizeof("content-type: image/png\n") - 1u,
    };
    CHECK(tilefinch_security_gate_corp_allows(&check));

    /* cross-origin allows any initiator, including opaque. */
    static const char corp_cross[] =
        "Content-Type: image/png\r\n"
        "Cross-Origin-Resource-Policy: cross-origin\r\n";
    check.response_headers = corp_cross;
    check.response_headers_length = sizeof(corp_cross) - 1u;
    check.initiator_opaque = true;
    CHECK(tilefinch_security_gate_corp_allows(&check));

    /* same-origin blocks cross-origin no-cors (the caller handles same-origin
       before invoking the cross-origin CORP gate). */
    static const char corp_same_origin[] =
        "Cross-Origin-Resource-Policy: same-origin\n";
    check.response_headers = corp_same_origin;
    check.response_headers_length = sizeof(corp_same_origin) - 1u;
    check.initiator_opaque = false;
    CHECK(!tilefinch_security_gate_corp_allows(&check));

    /* same-site allows same-site subdomain, rejects cross-site & opaque. */
    static const char corp_same_site[] =
        "cross-origin-resource-policy:   same-site  \r\n";
    check.response_headers = corp_same_site;
    check.response_headers_length = sizeof(corp_same_site) - 1u;
    check.response_url = "https://api.site.test/data.json";
    CHECK(tilefinch_security_gate_corp_allows(&check));
    check.initiator_opaque = true;
    CHECK(!tilefinch_security_gate_corp_allows(&check));
    check.initiator_opaque = false;
    check.response_url = "https://api.other.test/data.json";
    CHECK(!tilefinch_security_gate_corp_allows(&check));
    /* Scheme downgrade (https -> http) is cross-site under schemeful same-site. */
    check.response_url = "http://api.site.test/data.json";
    CHECK(!tilefinch_security_gate_corp_allows(&check));

    /* Duplicate/conflicting headers, invalid token, and truncation fail closed. */
    static const char corp_dup[] =
        "Cross-Origin-Resource-Policy: cross-origin\n"
        "Cross-Origin-Resource-Policy: cross-origin\n";
    check.response_url = "https://cdn.other.test/pic.png";
    check.response_headers = corp_dup;
    check.response_headers_length = sizeof(corp_dup) - 1u;
    CHECK(!tilefinch_security_gate_corp_allows(&check));

    static const char corp_bad[] =
        "Cross-Origin-Resource-Policy: same-origin, cross-origin\n";
    check.response_headers = corp_bad;
    check.response_headers_length = sizeof(corp_bad) - 1u;
    CHECK(!tilefinch_security_gate_corp_allows(&check));

    check.response_headers = corp_cross;
    check.response_headers_length = sizeof(corp_cross) - 1u;
    check.response_headers_truncated = true;
    CHECK(!tilefinch_security_gate_corp_allows(&check));

    /* Structured metadata path obeys the exact same rules. */
    TilefinchSecurityCorpCheck structured = {
        .initiator_url = "https://app.site.test/",
        .response_url = "https://api.site.test/",
        .initiator_opaque = false,
        .credentials = TILEFINCH_CREDENTIALS_OMIT,
        .use_structured_corp = true,
        .structured_corp_invalid = false,
        .structured_corp = TILEFINCH_CORP_SAME_SITE,
    };
    CHECK(tilefinch_security_gate_corp_allows(&structured));
    structured.structured_corp_invalid = true;
    CHECK(!tilefinch_security_gate_corp_allows(&structured));
    structured.structured_corp_invalid = false;
    structured.structured_corp = TILEFINCH_CORP_SAME_ORIGIN;
    CHECK(!tilefinch_security_gate_corp_allows(&structured));
    return 0;
}

static int test_wpt_frame_ancestors_chain(void)
{
    TilefinchContentSecurityPolicy csp;
    static const char self_csp[] =
        "content-security-policy: frame-ancestors 'self'\n";
    CHECK(tilefinch_csp_parse_response_headers(
        &csp, "https://victim.test/embed", self_csp, sizeof(self_csp) - 1u,
        false));

    /* Same-origin single ancestor: allowed. */
    const char *same_one[] = {"https://victim.test/top"};
    CHECK(tilefinch_security_gate_frame_ancestors_allowed(
        &csp, "https://victim.test/embed", same_one, 1u, self_csp,
        sizeof(self_csp) - 1u));

    /* Double-framing attack (evil.test -> victim.test -> victim.test):
       immediate parent is same-origin, top ancestor is cross-origin -> BLOCKED. */
    const char *double_frame[] = {
        "https://victim.test/middle",
        "https://evil.test/outer"
    };
    CHECK(!tilefinch_security_gate_frame_ancestors_allowed(
        &csp, "https://victim.test/embed", double_frame, 2u, self_csp,
        sizeof(self_csp) - 1u));

    /* Sandboxed opaque-origin middle frame ("about:blank") -> BLOCKED. */
    const char *opaque_middle[] = {
        "about:blank",
        "https://victim.test/top"
    };
    CHECK(!tilefinch_security_gate_frame_ancestors_allowed(
        &csp, "https://victim.test/embed", opaque_middle, 2u, self_csp,
        sizeof(self_csp) - 1u));

    /* X-Frame-Options: SAMEORIGIN across double-framing -> BLOCKED. */
    TilefinchContentSecurityPolicy empty_csp;
    static const char xfo_sameorigin[] = "X-Frame-Options: SAMEORIGIN\n";
    CHECK(tilefinch_csp_parse_response_headers(
        &empty_csp, "https://victim.test/embed", xfo_sameorigin,
        sizeof(xfo_sameorigin) - 1u, false));
    CHECK(tilefinch_security_gate_frame_ancestors_allowed(
        &empty_csp, "https://victim.test/embed", same_one, 1u,
        xfo_sameorigin, sizeof(xfo_sameorigin) - 1u));
    CHECK(!tilefinch_security_gate_frame_ancestors_allowed(
        &empty_csp, "https://victim.test/embed", double_frame, 2u,
        xfo_sameorigin, sizeof(xfo_sameorigin) - 1u));
    CHECK(!tilefinch_security_gate_frame_ancestors_allowed(
        &empty_csp, "https://victim.test/embed", opaque_middle, 2u,
        xfo_sameorigin, sizeof(xfo_sameorigin) - 1u));

    /* Empty ancestor list must fail closed. */
    CHECK(!tilefinch_security_gate_frame_ancestors_allowed(
        &empty_csp, "https://victim.test/embed", same_one, 0u,
        xfo_sameorigin, sizeof(xfo_sameorigin) - 1u));
    return 0;
}

static int test_wpt_secure_contexts(void)
{
    CHECK(tilefinch_security_gate_is_secure_context(
        "https://app.test/", NULL));
    CHECK(tilefinch_security_gate_is_secure_context(
        "http://localhost:8080/", NULL));
    CHECK(tilefinch_security_gate_is_secure_context(
        "http://127.0.0.1/", NULL));
    CHECK(!tilefinch_security_gate_is_secure_context(
        "http://insecure.test/", NULL));
    CHECK(!tilefinch_security_gate_is_secure_context(
        "about:blank", "https://app.test/"));
    CHECK(!tilefinch_security_gate_is_secure_context(
        "data:text/html,hi", "https://app.test/"));
    /* Trustworthy iframe embedded in an insecure top-level page is NOT secure. */
    CHECK(!tilefinch_security_gate_is_secure_context(
        "https://widget.test/", "http://insecure.test/"));
    /* Trustworthy iframe inside trustworthy top-level page IS secure. */
    CHECK(tilefinch_security_gate_is_secure_context(
        "https://widget.test/", "https://parent.test/"));
    /* Full ancestor chain: https -> http -> https is NOT a secure context. */
    const char *mixed_chain[] = { "http://middle.test/", "https://top.test/" };
    CHECK(!tilefinch_security_gate_is_secure_context_chain(
        "https://leaf.test/", mixed_chain, 2u));
    const char *secure_chain[] = { "https://middle.test/", "https://top.test/" };
    CHECK(tilefinch_security_gate_is_secure_context_chain(
        "https://leaf.test/", secure_chain, 2u));
    return 0;
}

static int test_wpt_csp_eval_and_runtime(void)
{
    /* Minimal valid WebAssembly module header (\0asm\1\0\0\0). */
    static const char wasm_probe[] =
        "(()=>{globalThis.pocSummary='PENDING';"
        "const bytes=new Uint8Array([0,97,115,109,1,0,0,0]);"
        "WebAssembly.compile(bytes).then("
        "()=>{globalThis.pocSummary='ALLOWED'},"
        "e=>{globalThis.pocSummary='BLOCKED:'+(e&&e.name||typeof e)});"
        "})()";

    /* Worker string timer probe: setTimeout('postMessage("ran")', 0). */
    static const char worker_timer_probe[] =
        "(()=>{globalThis.pocSummary='PENDING';"
        "const blob=new Blob([\"let caught='';"
        "try{setTimeout('postMessage(\\\"TIMER_RAN\\\")',0);"
        "setTimeout(()=>{postMessage('TIMER_DONE:'+caught)},20)}"
        "catch(e){postMessage('TIMER_CAUGHT:'+e.name)}\"],"
        "{type:'text/javascript'});"
        "const w=new Worker(URL.createObjectURL(blob));"
        "w.onmessage=e=>{globalThis.pocSummary=String(e.data);w.terminate()};"
        "w.onerror=e=>{globalThis.pocSummary='WORKER_ERR:'+(e&&e.message);w.terminate()};"
        "})()";

    struct {
        const char *csp_header;
        const char *probe;
        const char *expected_prefix;
    } cases[] = {
        {
            "content-security-policy: script-src 'self'\n",
            wasm_probe,
            "BLOCKED:"
        },
        {
            "content-security-policy: script-src 'self' 'wasm-unsafe-eval'\n",
            wasm_probe,
            "ALLOWED"
        },
        {
            "content-security-policy: script-src 'self' 'wasm-unsafe-eval'\n"
            "content-security-policy: script-src 'self'\n",
            wasm_probe,
            "BLOCKED:"
        },
        {
            "content-security-policy: default-src 'self'; worker-src blob:\n",
            worker_timer_probe,
            "WORKER_ERR:worker string timer blocked by Content Security Policy"
        },
        {
            "content-security-policy: default-src 'self' 'unsafe-eval'; worker-src blob:\n",
            worker_timer_probe,
            "TIMER_RAN"
        },
    };

    Budget budget;
    budget_init(&budget, 16u * 1024u * 1024u);
    CHECK(budget_install_lexbor(&budget));
    static const char html[] = "<!doctype html><body>wpt</body>";
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        PocDocument document = {0};
        CHECK(document_parse(&document, &budget, html, sizeof(html) - 1u, 16));
        CHECK(tilefinch_csp_parse_response_headers(
            &document.content_security_policy, "https://wpt.test/",
            cases[i].csp_header, strlen(cases[i].csp_header), false));
        ScriptResult result = {0};
        ScriptRuntime *runtime = script_runtime_create_deferred(
            &document, &budget, 4u * 1024u * 1024u, 1000,
            "https://wpt.test/", NULL, &result);
        CHECK(runtime != NULL);
        CHECK(script_runtime_evaluate_diagnostic(
            runtime, cases[i].probe, "<wpt-security>", &result));
        for (size_t tick = 0;
             tick < 20 && strcmp(result.summary, "PENDING") == 0; tick++) {
            CHECK(script_runtime_advance(runtime, 5, 16, &result));
        }
        if (strncmp(result.summary, cases[i].expected_prefix,
                    strlen(cases[i].expected_prefix)) != 0) {
            fprintf(stderr,
                    "wpt-security case %zu mismatch: expected prefix '%s', "
                    "got '%s' (error='%s')\n",
                    i, cases[i].expected_prefix, result.summary, result.error);
            script_runtime_destroy(runtime);
            document_destroy(&document);
            (void) budget_uninstall_lexbor(&budget);
            return 1;
        }
        script_runtime_destroy(runtime);
        document_destroy(&document);
    }
    CHECK(budget_uninstall_lexbor(&budget));
    CHECK(budget.current == 0);
    return 0;
}

static int test_safe_paths(void)
{
    CHECK(tilefinch_security_gate_safe_path("", TILEFINCH_SAFE_PATH_LEAF));
    CHECK(tilefinch_security_gate_safe_path("steps.txt", TILEFINCH_SAFE_PATH_LEAF));
    CHECK(!tilefinch_security_gate_safe_path("sub/steps.txt", TILEFINCH_SAFE_PATH_LEAF));
    CHECK(!tilefinch_security_gate_safe_path("../steps.txt", TILEFINCH_SAFE_PATH_LEAF));
    CHECK(!tilefinch_security_gate_safe_path("a\\b", TILEFINCH_SAFE_PATH_LEAF));
    CHECK(!tilefinch_security_gate_safe_path("bad\x01name", TILEFINCH_SAFE_PATH_LEAF));
    CHECK(!tilefinch_security_gate_safe_path(".", TILEFINCH_SAFE_PATH_LEAF));
    CHECK(!tilefinch_security_gate_safe_path("ms0:foo", TILEFINCH_SAFE_PATH_LEAF));

    CHECK(tilefinch_security_gate_safe_path("cache/modules", TILEFINCH_SAFE_PATH_CONFIG));
    CHECK(tilefinch_security_gate_safe_path("ms0:/cache", TILEFINCH_SAFE_PATH_CONFIG));
    CHECK(!tilefinch_security_gate_safe_path("/etc/passwd", TILEFINCH_SAFE_PATH_CONFIG));
    CHECK(!tilefinch_security_gate_safe_path("flash0:/vsh/etc", TILEFINCH_SAFE_PATH_CONFIG));
    CHECK(!tilefinch_security_gate_safe_path("ms0:/a:b", TILEFINCH_SAFE_PATH_CONFIG));
    CHECK(!tilefinch_security_gate_safe_path("../escape", TILEFINCH_SAFE_PATH_CONFIG));
    CHECK(!tilefinch_security_gate_safe_path("a\\b", TILEFINCH_SAFE_PATH_CONFIG));

    /* Reserved internal origin tilefinch.local must never be fetchable over the network. */
    CHECK(fetch_origin_blocked("https://tilefinch.local/offline/app?id=1"));
    CHECK(fetch_origin_blocked("http://tilefinch.local/screenshots"));
    CHECK(fetch_origin_blocked("https://sub.tilefinch.local/x"));
    CHECK(!fetch_origin_blocked("https://tilefinch.local.example/x"));

    CHECK(!tilefinch_security_gate_safe_path("", TILEFINCH_SAFE_PATH_STORAGE_DIR));
    CHECK(!tilefinch_security_gate_safe_path("../escape", TILEFINCH_SAFE_PATH_STORAGE_DIR));
    CHECK(!tilefinch_security_gate_safe_path("ms0:/PSP/CACHE", TILEFINCH_SAFE_PATH_STORAGE_DIR));
    CHECK(tilefinch_security_gate_safe_path("/tmp/tilefinch-cache", TILEFINCH_SAFE_PATH_STORAGE_DIR));
    return 0;
}

static int test_binary_cursor_and_32bit_boundaries(void)
{
    /* Unaligned wire buffer: offset by 1 byte to verify alignment-safe reads. */
    static const uint8_t raw[21] = {
        0xff,
        0x54, 0x46, 0x4d, 0x50,
        0x34, 0x12,
        0x78, 0x56, 0x34, 0x12,
        0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08,
        0xaa, 0xbb
    };
    TfCursor c = tf_cursor_init(raw + 1u, sizeof(raw) - 1u);
    CHECK(tf_cursor_remaining(&c) == 20u);
    CHECK(tf_cursor_expect_bytes(&c, "TFMP", 4u));
    uint16_t v16 = 0u;
    uint32_t v32 = 0u;
    uint64_t v64 = 0u;
    CHECK(tf_cursor_read_u16_le(&c, &v16) && v16 == 0x1234u);
    CHECK(tf_cursor_read_u32_le(&c, &v32) && v32 == UINT32_C(0x12345678));
    CHECK(tf_cursor_read_u64_be(&c, &v64)
          && v64 == UINT64_C(0x0102030405060708));
    TfCursor sub = {0};
    CHECK(!tf_cursor_subcursor(&c, SIZE_MAX, &sub));
    CHECK(!tf_cursor_subcursor(&c, 3u, &sub));
    CHECK(tf_cursor_subcursor(&c, 2u, &sub));
    CHECK(tf_cursor_eof(&c));
    uint8_t b0 = 0u, b1 = 0u, b2 = 0u;
    CHECK(tf_cursor_read_u8(&sub, &b0) && b0 == 0xaau);
    CHECK(tf_cursor_read_u8(&sub, &b1) && b1 == 0xbbu);
    CHECK(!tf_cursor_read_u8(&sub, &b2));

    /* 32-bit / size_t overflow boundary guards (PSP 32-bit parity). */
    size_t out = 0u;
    CHECK(!tilefinch_checked_mul_size(SIZE_MAX, 2u, &out));
    CHECK(!tilefinch_checked_mul_size3(65536u, 65536u, SIZE_MAX / 65536u, &out));
    CHECK(!tilefinch_checked_add_size(SIZE_MAX, 1u, &out));
    CHECK(!tilefinch_checked_mul_add_size(SIZE_MAX / 2u + 1u, 2u, 1u, &out));
    int32_t iout = 0;
    CHECK(!tilefinch_checked_mul_i32(INT32_MAX, 2, &iout));
    CHECK(tilefinch_saturating_add_i32(INT32_MAX, 10) == INT32_MAX);
    CHECK(tilefinch_saturating_sub_i32(INT32_MIN, 10) == INT32_MIN);

    Budget budget;
    budget_init(&budget, 64u * 1024u);
    CHECK(budget_alloc_array(&budget, SIZE_MAX / 4u + 1u, 8u) == NULL);
    CHECK(budget_alloc_bytes_mul3_category(
              &budget, BUDGET_CATEGORY_RESOURCE,
              65536u, 65536u, SIZE_MAX / 65536u) == NULL);
    CHECK(budget.current == 0);
    return 0;
}

static int test_audit_security_regressions(void)
{
    /* 1. CSP 'strict-dynamic' must NOT admit Worker creation or importScripts(). */
    TilefinchContentSecurityPolicy csp = {0};
    static const char strict_csp[] =
        "Content-Security-Policy: script-src 'nonce-abc123' 'strict-dynamic'; "
        "object-src 'none'\r\n";
    CHECK(tilefinch_csp_parse_response_headers(
        &csp, "https://wpt.test/", strict_csp, sizeof(strict_csp) - 1u, false));
    CHECK(!tilefinch_csp_allows_worker(&csp, "blob:https://wpt.test/1"));
    CHECK(!tilefinch_csp_allows_worker(&csp, "https://wpt.test/worker.js"));
    CHECK(!tilefinch_csp_allows_request_granted(
        &csp, TILEFINCH_DESTINATION_SCRIPT, "https://attacker.example/evil.js",
        TILEFINCH_CSP_GRANT_PARSER_INSERTED));

    /* 2. X-Frame-Options must fail closed on ALLOW-FROM, malformed, or empty. */
    TilefinchContentSecurityPolicy empty_csp = {0};
    tilefinch_csp_init(&empty_csp);
    static const char xfo_allow_from[] =
        "X-Frame-Options: ALLOW-FROM https://trusted.example\n";
    static const char xfo_malformed[] = "X-Frame-Options: bogus-token\n";
    static const char xfo_empty[] = "X-Frame-Options:   \n";
    CHECK(!tilefinch_frame_embedding_allowed(
        &empty_csp, "https://victim.example/", "https://trusted.example/",
        xfo_allow_from, sizeof(xfo_allow_from) - 1u));
    CHECK(!tilefinch_frame_embedding_allowed(
        &empty_csp, "https://victim.example/", "https://victim.example/",
        xfo_malformed, sizeof(xfo_malformed) - 1u));
    CHECK(!tilefinch_frame_embedding_allowed(
        &empty_csp, "https://victim.example/", "https://victim.example/",
        xfo_empty, sizeof(xfo_empty) - 1u));

    /* 3. Subdomain-splitting cookie jar DoS must evict the attacker's site,
       never another site's Secure HttpOnly session cookie. */
    Budget budget;
    budget_init(&budget, 4u * 1024u * 1024u);
    BrowserSession session = {0};
    browser_session_init(&session, &budget, 256u * 1024u);
    CHECK(browser_session_cookie_set_http(
        &session, "https://accounts.victim.example/",
        "sid=keepme; Path=/; Secure; HttpOnly"));
    char url_buf[96];
    char cookie_buf[64];
    for (unsigned sub = 0; sub < 80u; sub++) {
        snprintf(url_buf, sizeof(url_buf), "https://s%u.evil.example/", sub);
        for (unsigned k = 0; k < 15u; k++) {
            snprintf(cookie_buf, sizeof(cookie_buf),
                     "c%u=v%u; Path=/; Secure", k, sub);
            (void) browser_session_cookie_set_http(&session, url_buf,
                                                   cookie_buf);
        }
    }
    char victim_hdr[128] = {0};
    CHECK(browser_session_cookie_header(
        &session, "https://accounts.victim.example/",
        victim_hdr, sizeof(victim_hdr)));
    CHECK(strstr(victim_hdr, "sid=keepme") != NULL);
    browser_session_destroy(&session);

    /* 4. Remote RSS feed must strip reserved tilefinch.local links. */
    static const char hostile_rss[] =
        "<?xml version=\"1.0\"?><rss version=\"2.0\"><channel>"
        "<title>Attacker Feed</title>"
        "<link>https://tilefinch.local/offline</link>"
        "<item><title>Trap</title>"
        "<link>https://tilefinch.local/offline</link>"
        "<description>click</description></item></channel></rss>";
    char *feed_html = feed_render(
        &budget, "https://attacker.example/feed.xml",
        (const unsigned char *) hostile_rss, sizeof(hostile_rss) - 1u,
        1700000000, true);
    if (feed_html != NULL) {
        CHECK(strstr(feed_html, "tilefinch.local") == NULL);
        budget_free(&budget, feed_html);
    }
    CHECK(budget.current == 0);

    /* 5. layout_tab_advance must not overflow 32-bit signed int. */
    extern int layout_tab_advance(const ComputedStyle *style, int space,
                                  int position);
    ComputedStyle style = {0};
    style.tab_stop = 4095u;
    style.letter_spacing_fixed = 32767;
    int tab_adv = layout_tab_advance(&style, 262144, 100);
    CHECK(tab_adv > 0);
    return 0;
}

int main(void)
{
    CHECK(test_wpt_fetch_corp() == 0);
    CHECK(test_wpt_frame_ancestors_chain() == 0);
    CHECK(test_wpt_secure_contexts() == 0);
    CHECK(test_wpt_csp_eval_and_runtime() == 0);
    CHECK(test_safe_paths() == 0);
    CHECK(test_binary_cursor_and_32bit_boundaries() == 0);
    CHECK(test_audit_security_regressions() == 0);
    puts("wpt-security-conformance-tests status=PASS");
    return 0;
}

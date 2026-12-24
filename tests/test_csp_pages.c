/* Page-level CSP3 nonce, hash and 'strict-dynamic' behavior. Each case
   loads a replayed document whose response carries the policy, so the
   policy is known before the parser runs, exactly as on a real page; the
   meta cases deliver it (or another) from <meta http-equiv> instead. The
   same replayed pages check the preload map's consumers (HTML "consume a
   preloaded resource") and the request each crossorigin state makes. */
#include "tilefinch/budget.h"
#include "tilefinch/fetch.h"
#include "tilefinch/js_runtime.h"
#include "tilefinch/navigation.h"
#include "tilefinch/session.h"
#include "tilefinch/sha256.h"
#include "tilefinch/style.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "script_test_support.h"
#include "../src/js_runtime_internal.h"

#define MIB (1024u * 1024u)
#define PAGE_URL "https://csp.test/"

typedef struct {
    const char *url;
    const char *content_type;
    const char *body;
    /* One extra response header line ("name: value"), or NULL. */
    const char *header;
    /* A transport error recorded with the (partial) body, or NULL. */
    const char *error;
    /* Scheduler pumps the replayed response takes to complete. */
    unsigned delay_pumps;
    /* The recorded response's URL when a redirect led elsewhere, or NULL. */
    const char *effective_url;
} PageRecord;

static bool write_fixture(char directory[128], const PageRecord *records,
                          size_t count)
{
    snprintf(directory, 128, "%s", "/tmp/tilefinch-csp-pages-XXXXXX");
    if (mkdtemp(directory) == NULL) return false;
    bool ok = true;
    for (size_t i = 0; ok && i < count; i++) {
        char path[192];
        size_t length = strlen(records[i].body);
        snprintf(path, sizeof(path), "%s/%04zu.body", directory, i);
        FILE *body = fopen(path, "wb");
        ok = body != NULL && fwrite(records[i].body, 1, length, body) == length;
        if (body != NULL) ok = fclose(body) == 0 && ok;
        snprintf(path, sizeof(path), "%s/%04zu.meta", directory, i);
        FILE *meta = ok ? fopen(path, "wb") : NULL;
        uint64_t hash = UINT64_C(14695981039346656037);
        for (size_t at = 0; at < length; at++) {
            hash ^= (unsigned char) records[i].body[at];
            hash *= UINT64_C(1099511628211);
        }
        ok = meta != NULL && fprintf(
            meta,
            "psp-http-trace=10\ncookie-values=redacted\n"
            "method=GET\nurl=%s\nlogical-request-url=%s\nsuccess=%d\n"
            "async-delay-pumps=%u\nexternal-cancel=0\n"
            "transport-timeout=0\nredirect-origin-tainted=0\nerror=%s\n"
            "request-body-length=0\n"
            "request-body-hash=cbf29ce484222325\nrequest-content-type=\n"
            "request-cookie-bytes=0\nrequest-has-cf-clearance=0\n"
            "request-extra-header-bytes=0\nrequest-extra-header-shape=\n"
            "request-allow-http-errors=1\nrequest-enforce-cors=0\n"
            "request-redirect-same-origin-only=0\n"
            "request-cors-cached-response-validated=0\n"
            "request-if-none-match=\nrequest-if-modified-since=\n"
            "request-referer=\nrequest-origin=\nrequest-accept=\n"
            "request-sec-fetch-dest=\nrequest-sec-fetch-mode=\n"
            "request-sec-fetch-site=\nrequest-send-client-hints=0\n"
            "request-client-hint-tokens=\nrequest-client-hint-origin=\n"
            "request-send-low-client-hints=1\nrequest-sec-fetch-user=0\n"
            "request-upgrade-insecure=0\nrequest-user-agent=\n"
            "request-diagnostic-mobile-safari=0\nrequest-credentials=0\n"
            "request-credential-origin=\nrequest-initiator-url=\n"
            "request-referrer-source=\nrequest-referrer-policy=\n"
            "status=200\nlength=%zu\nresponse-body-hash=%016llx\n"
            "effective-url=%s\ncontent-type=%s\netag=\nlast-modified=\n"
            "cf-mitigated=\naccept-ch=\ncritical-ch=\nserver=fixture\n"
            "cf-ray=\nresponse-referrer-policy-metadata-valid=1\n"
            "response-referrer-policy-present=0\n"
            "response-referrer-policy=\n"
            "response-security-headers-truncated=0\n"
            "response-header-count=%d\nset-cookie-count=0\n"
            "response-header-0=content-type: %s\n",
            records[i].url, records[i].url,
            records[i].error == NULL ? 1 : 0, records[i].delay_pumps,
            records[i].error == NULL ? "" : records[i].error, length,
            (unsigned long long) hash,
            records[i].effective_url == NULL ? records[i].url
                                             : records[i].effective_url,
            records[i].content_type, records[i].header == NULL ? 1 : 2,
            records[i].content_type) > 0;
        if (ok && records[i].header != NULL) {
            ok = fprintf(meta, "response-header-1=%s\n",
                         records[i].header) > 0;
        }
        if (meta != NULL) ok = fclose(meta) == 0 && ok;
    }
    char path[192];
    snprintf(path, sizeof(path), "%s/trace.meta", directory);
    FILE *clock = ok ? fopen(path, "wb") : NULL;
    ok = clock != NULL
        && fprintf(clock, "psp-http-trace-clock=1\norigin-ms=1000\n") > 0;
    if (clock != NULL) ok = fclose(clock) == 0 && ok;
    return ok;
}

static void remove_fixture(const char *directory, size_t count)
{
    char path[192];
    for (size_t i = 0; i < count; i++) {
        snprintf(path, sizeof(path), "%s/%04zu.body", directory, i);
        (void) unlink(path);
        snprintf(path, sizeof(path), "%s/%04zu.meta", directory, i);
        (void) unlink(path);
    }
    snprintf(path, sizeof(path), "%s/trace.meta", directory);
    (void) unlink(path);
    (void) rmdir(directory);
}

typedef struct {
    const char *name;
    const char *policy;
    const char *html;
    const PageRecord *resources;
    size_t resource_count;
    /* Sets pocSummary; evaluated after the load and after each runtime
       advance until it reports `expected`. */
    const char *probe;
    const char *expected;
    /* Optional checks on the loaded session. */
    bool (*check)(NavigationSession *navigation);
    /* External stylesheets the page may load; 0 is 4. */
    size_t maximum_stylesheets;
    /* Bytes of one script file; 0 is 64 KiB. Scripts may total four
       files' worth. */
    size_t maximum_script_file_bytes;
    /* Bytes of the page; 0 is 64 KiB. */
    size_t maximum_page_bytes;
} PageCase;

static bool run_page_case(const PageCase *page)
{
    PageRecord records[16];
    char header[1024];
    snprintf(header, sizeof(header), "content-security-policy: %s",
             page->policy == NULL ? "" : page->policy);
    records[0] = (PageRecord) {
        .url = PAGE_URL, .content_type = "text/html; charset=utf-8",
        .body = page->html, .header = page->policy == NULL ? NULL : header
    };
    size_t count = 1;
    for (size_t i = 0; i < page->resource_count && count < 16; i++)
        records[count++] = page->resources[i];
    char directory[128] = {0};
    bool written = write_fixture(directory, records, count);
    Budget budget;
    budget_init(&budget, 32u * MIB);
    bool lexbor = budget_install_lexbor(&budget);
    BrowserSession browser = {0};
    NavigationSession navigation = {0};
    bool browser_ready = written && lexbor
        && browser_session_init(&browser, &budget, 256u * 1024u);
    bool navigation_ready = browser_ready
        && navigation_init(&navigation, &budget, 4);
    if (navigation_ready) {
        navigation_attach_browser_session(&navigation, &browser);
        navigation_enable_scripts(&navigation, 8u * MIB, 2000);
        size_t file_bytes = page->maximum_script_file_bytes == 0
            ? 64u * 1024u : page->maximum_script_file_bytes;
        navigation_enable_document_scripts(
            &navigation, 16, file_bytes * 4u, file_bytes, 2000);
        navigation_enable_external_resources(
            &navigation,
            page->maximum_stylesheets == 0 ? 4 : page->maximum_stylesheets,
            64u * 1024u, 32u * 1024u,
            1, 16u * 1024u, 16u * 1024u, 64u * 1024u, 2000);
    }
    char error[256] = {0};
    bool replaying = navigation_ready
        && fetch_trace_replay_begin_response_keyed(
               directory, error, sizeof(error));
    uint64_t generation = replaying ? navigation_begin(&navigation) : 0;
    bool loaded = replaying && navigation_load_url(
        &navigation, generation, PAGE_URL,
        page->maximum_page_bytes == 0 ? 64u * 1024u
                                      : page->maximum_page_bytes, 2000, 480,
        NULL, NULL, true);
    ScriptResult result = {0};
    bool matched = false;
    for (size_t step = 0; loaded && !matched && step < 64; step++) {
        if (step != 0) (void) navigation_advance_runtime(&navigation, 1, 8);
        matched = page->probe == NULL || (navigation.page.runtime != NULL
            && script_runtime_evaluate_diagnostic(
                   navigation.page.runtime, page->probe, "<csp-probe>",
                   &result)
            && strcmp(result.summary, page->expected) == 0);
    }
    bool checked = matched
        && (page->check == NULL || page->check(&navigation));
    if (!checked) {
        FetchTraceReplayStats stats = {0};
        (void) fetch_trace_replay_stats(&stats);
        fprintf(stderr,
                "replay records=%zu requests=%zu matched=%zu served=%zu "
                "rejected=%zu unmatched=%zu conflicting=%zu invalid=%zu "
                "network-failures=%zu last=\"%s\" status=%ld\n",
                stats.record_count, stats.request_count,
                stats.matched_request_count, stats.served_request_count,
                stats.rejected_request_count, stats.unmatched_request_count,
                stats.conflicting_request_count,
                stats.invalid_route_request_count,
                navigation.page.script_result.network_failures,
                navigation.page.script_result.last_network_url,
                navigation.page.script_result.last_network_status);
        fprintf(stderr, "scripts discovered=%zu attempted=%zu loaded=%zu "
                "failed=%zu cache=%zu quota=%zu xorigin=%zu\n",
                navigation.script_discovered, navigation.script_attempted,
                navigation.script_loaded, navigation.script_failed,
                navigation.script_cache_hits, navigation.script_skipped_quota,
                navigation.script_skipped_cross_origin);
        fprintf(stderr,
                "csp page case \"%s\" failed: loaded=%d matched=%d "
                "summary=\"%s\" expected=\"%s\" error=\"%s\" "
                "navigation-error=\"%s\" replay-error=\"%s\"\n",
                page->name, loaded, matched, result.summary,
                page->expected, result.error, navigation.last_error, error);
    }
    if (replaying) fetch_trace_end();
    if (navigation_ready) navigation_destroy(&navigation);
    if (browser_ready) browser_session_destroy(&browser);
    bool clean = budget.current == 0
        && budget_active_allocations(&budget, NULL) == 0;
    if (lexbor) clean = budget_uninstall_lexbor(&budget) && clean;
    if (written) remove_fixture(directory, count);
    if (!clean) fprintf(stderr, "csp page case \"%s\" leaked\n", page->name);
    return checked && clean;
}

#define SCRIPT(url_, body_) \
    {.url = (url_), .content_type = "text/javascript", .body = (body_)}

/* Nonce-source on external, data: and inline scripts, without
   'strict-dynamic': the host list still applies and a mismatched nonce
   gains nothing. */
static const PageRecord nonce_resources[] = {
    SCRIPT("https://cdn.test/good.js", "globalThis.externalGood='yes';"),
    SCRIPT("https://cdn.test/bad.js", "globalThis.externalBad='yes';"),
    SCRIPT("https://allowed.test/listed.js", "globalThis.listed='yes';"),
    SCRIPT("https://cdn.test/dynamic-good.js",
           "globalThis.dynamicGood='yes';"),
    SCRIPT("https://cdn.test/dynamic-bare.js",
           "globalThis.dynamicBare='yes';"),
};

static const PageCase nonce_case = {
    .name = "nonce external, data and inline scripts",
    .policy = "script-src 'nonce-R4nd0m+/=' https://allowed.test",
    .html =
        "<!doctype html><head>"
        "<script nonce='R4nd0m+/=' src='https://cdn.test/good.js'></script>"
        "<script nonce='R4nd0m' src='https://cdn.test/bad.js'></script>"
        "<script src='https://allowed.test/listed.js'></script>"
        "<script nonce='R4nd0m+/=' src="
        "'data:text/javascript,globalThis.dataGood=%22yes%22'></script>"
        "<script nonce='R4nd0m+/=' id=first>globalThis.inlineGood='yes';"
        "</script>"
        "<script nonce='wrong'>globalThis.inlineBad='yes';</script>"
        "<script nonce='R4nd0m+/='>"
        "var d=document.createElement('script');d.nonce='R4nd0m+/=';"
        "d.src='https://cdn.test/dynamic-good.js';document.head.append(d);"
        "var b=document.createElement('script');"
        "b.src='https://cdn.test/dynamic-bare.js';document.head.append(b);"
        "</script></head><body></body>",
    .resources = nonce_resources,
    .resource_count = sizeof(nonce_resources) / sizeof(nonce_resources[0]),
    .probe =
        "globalThis.pocSummary=[globalThis.externalGood,"
        "globalThis.externalBad,globalThis.listed,globalThis.dataGood,"
        "globalThis.inlineGood,globalThis.inlineBad,globalThis.dynamicGood,"
        "globalThis.dynamicBare].map(v=>v?'1':'0').join('')",
    .expected = "10111010",
};

/* HTML nonce hiding: the content attribute reads back empty, the IDL
   attribute keeps the value, and neither selectors nor serialization see
   it. Setting the IDL attribute does not touch the content attribute. */
static const PageCase hiding_case = {
    .name = "nonce hiding",
    .policy = "script-src 'nonce-H1dd3n'; style-src 'nonce-H1dd3n'",
    .html =
        "<!doctype html><head><script nonce='H1dd3n' id=s>"
        "globalThis.ran='yes';</script>"
        "<style nonce='H1dd3n' id=st>p{color:red}</style></head>"
        "<body><p>x</p></body>",
    .probe =
        "(()=>{const s=document.getElementById('s'),"
        "st=document.getElementById('st'),"
        "n=document.createElement('script');n.nonce='Pr0p';"
        "const late=document.createElement('div');"
        "late.setAttribute('nonce','L4te');document.body.append(late);"
        "globalThis.pocSummary=[globalThis.ran==='yes',"
        "s.getAttribute('nonce')==='',s.hasAttribute('nonce'),"
        "s.nonce==='H1dd3n',st.nonce==='H1dd3n',"
        "st.getAttribute('nonce')==='',"
        "document.querySelector('[nonce^=H]')===null,"
        "!document.head.outerHTML.includes('H1dd3n'),"
        "n.nonce==='Pr0p',n.getAttribute('nonce')===null,"
        "late.getAttribute('nonce')==='',late.nonce==='L4te']"
        ".map(v=>v?'1':'0').join('')})()",
    .expected = "111111111111",
};

/* 'strict-dynamic': script-inserted external scripts need no nonce, but a
   parser-inserted script does even when its host is listed, a script-
   inserted inline script still needs a nonce, and 'unsafe-inline' is
   ignored. */
static const PageRecord strict_dynamic_resources[] = {
    SCRIPT("https://allowed.test/listed.js", "globalThis.listed='yes';"),
    SCRIPT("https://loader.test/chunk.js", "globalThis.chunk='yes';"),
    SCRIPT("https://cdn.test/root.js",
           "var c=document.createElement('script');"
           "c.src='https://loader.test/nested.js';document.head.append(c);"),
    SCRIPT("https://loader.test/nested.js", "globalThis.nested='yes';"),
};

static const PageCase strict_dynamic_case = {
    .name = "strict-dynamic propagation",
    .policy = "script-src 'nonce-S7r1ct' 'strict-dynamic' "
              "https://allowed.test 'self' 'unsafe-inline'",
    .html =
        "<!doctype html><head>"
        "<script src='https://allowed.test/listed.js'></script>"
        "<script>globalThis.bareInline='yes';</script>"
        "<script nonce='S7r1ct' src='https://cdn.test/root.js'></script>"
        "<script nonce='S7r1ct'>"
        "var c=document.createElement('script');"
        "c.src='https://loader.test/chunk.js';document.head.append(c);"
        "var i=document.createElement('script');"
        "i.textContent='globalThis.dynamicInline=\"yes\"';"
        "document.head.append(i);"
        "var j=document.createElement('script');j.nonce='S7r1ct';"
        "j.textContent='globalThis.dynamicInlineNonce=\"yes\"';"
        "document.head.append(j);</script></head><body></body>",
    .resources = strict_dynamic_resources,
    .resource_count = sizeof(strict_dynamic_resources)
        / sizeof(strict_dynamic_resources[0]),
    .probe =
        "globalThis.pocSummary=[globalThis.listed,globalThis.bareInline,"
        "globalThis.chunk,globalThis.nested,globalThis.dynamicInline,"
        "globalThis.dynamicInlineNonce].map(v=>v?'1':'0').join('')",
    .expected = "001101",
};

/* CSP3 hash-source on an external script: every SRI digest listed. */
static const PageRecord hash_resources[] = {
    SCRIPT("https://csp.test/hashed.js", "globalThis.hashed='yes';"),
    SCRIPT("https://csp.test/other.js", "globalThis.hashedOther='yes';"),
};

static const PageCase hash_case = {
    .name = "external script integrity hash",
    .policy = "script-src "
              "'sha256-7nnrcsFgEfuVmv+cLeEXjhqSDEirKreIGPQmEr5FJik='",
    .html =
        "<!doctype html><head><script src='https://csp.test/hashed.js' "
        "integrity='sha256-7nnrcsFgEfuVmv+cLeEXjhqSDEirKreIGPQmEr5FJik='>"
        "</script><script src='https://csp.test/other.js' "
        "integrity='sha256-i280kzbI45cWQw4DI6t1NTagTg90CDjWBOzb6qJj0N8='>"
        "</script></head><body></body>",
    .resources = hash_resources,
    .resource_count = sizeof(hash_resources) / sizeof(hash_resources[0]),
    .probe =
        "globalThis.pocSummary=[globalThis.hashed,globalThis.hashedOther]"
        ".map(v=>v?'1':'0').join('')",
    .expected = "10",
};

/* The sheet's list of <style> and <link> elements is in document order,
   which adding rules to it relies on, though a <style> for another medium is
   listed without waiting for the linked sheets before it. */
static const PageRecord style_order_resources[] = {
    {.url = "https://csp.test/first.css", .content_type = "text/css",
     .body = "p{color:#0000aa}"},
    {.url = "https://csp.test/second.css", .content_type = "text/css",
     .body = "p{color:#00aa00}"},
};

static bool style_sources_ordered(NavigationSession *navigation)
{
    const Stylesheet *sheet = &navigation->page.stylesheet;
    static const char order[] = "abcd";
    bool ordered = sheet->style_source_count == 4u;
    for (size_t i = 0; ordered && i < 4u; i++) {
        size_t length = 0;
        const char *id = document_attribute(
            (lxb_dom_node_t *) sheet->style_source_nodes[i], "id", &length);
        ordered = id != NULL && length == 1u && id[0] == order[i];
    }
    if (!ordered)
        fprintf(stderr, "style sources out of order (%u)\n",
                (unsigned) sheet->style_source_count);
    return ordered;
}

static const PageCase style_order_case = {
    .name = "order of linked and unused sheets",
    .html =
        "<!doctype html><head>"
        "<link id=a rel=stylesheet href='https://csp.test/first.css'>"
        "<style id=b media=print>p{color:red}</style>"
        "<link id=c rel=stylesheet href='https://csp.test/second.css'>"
        "<style id=d type='text/plain'>p{color:red}</style>"
        "</head><body><p>x</p></body>",
    .resources = style_order_resources,
    .resource_count = 2,
    .check = style_sources_ordered,
};

/* style-src nonces on <style> and <link rel=stylesheet>. */
static const PageRecord style_resources[] = {
    {.url = "https://cdn.test/good.css", .content_type = "text/css",
     .body = "#c{color:#0000aa}"},
    {.url = "https://cdn.test/bad.css", .content_type = "text/css",
     .body = "#d{color:#00aa00}"},
};

static bool style_colors(NavigationSession *navigation)
{
    static const struct { const char *id; uint32_t color; bool applied; }
    expected[] = {
        {"a", 0x123456u, true}, {"b", 0x654321u, false},
        {"c", 0x0000aau, true}, {"d", 0x00aa00u, false},
    };
    lxb_dom_node_t *root = lxb_dom_interface_node(
        navigation->page.document.html);
    for (size_t i = 0; i < 4; i++) {
        lxb_dom_node_t *node = root;
        for (size_t visited = 0; node != NULL && visited < 4096; visited++) {
            size_t length = 0;
            const char *id = document_attribute(node, "id", &length);
            if (id != NULL && length == 1 && id[0] == expected[i].id[0]
                && document_element_name(node, &length) != NULL
                && length == 1) break;
            if (node->first_child != NULL) { node = node->first_child; continue; }
            while (node != NULL && node->next == NULL) node = node->parent;
            if (node != NULL) node = node->next;
        }
        if (node == NULL) return false;
        ComputedStyle style = style_for_node(
            &navigation->page.stylesheet, node, NULL);
        if ((style.color == expected[i].color) != expected[i].applied) {
            fprintf(stderr, "style #%s color=%06x\n", expected[i].id,
                    style.color);
            return false;
        }
    }
    return true;
}

static const PageCase style_case = {
    .name = "style nonces",
    .policy = "style-src 'nonce-5tyle'",
    .html =
        "<!doctype html><head>"
        "<style nonce='5tyle'>#a{color:#123456}</style>"
        "<style nonce='other'>#b{color:#654321}</style>"
        "<link rel=stylesheet nonce='5tyle' href='https://cdn.test/good.css'>"
        "<link rel=stylesheet nonce='other' href='https://cdn.test/bad.css'>"
        "</head><body><p id=a>a</p><p id=b>b</p><p id=c>c</p>"
        "<p id=d>d</p></body>",
    .resources = style_resources,
    .resource_count = sizeof(style_resources) / sizeof(style_resources[0]),
    .probe = NULL,
    .expected = "",
    .check = style_colors,
};

/* The speculative preload scanner reads the nonce from the tag, so the
   parser's script is fetched early, while a mismatched one never is. */
static const PageRecord preload_resources[] = {
    SCRIPT("https://cdn.test/early.js", "globalThis.early='yes';"),
    SCRIPT("https://cdn.test/refused.js", "globalThis.refused='yes';"),
};

static bool preloads_admitted(NavigationSession *navigation)
{
    FetchTraceReplayStats stats = {0};
    bool ok = navigation->preloads_discovered == 2
        && navigation->preloads_launched == 1
        && navigation->preloads_failed == 0
        && fetch_trace_replay_stats(&stats)
        && stats.rejected_request_count == 0;
    if (!ok) {
        fprintf(stderr,
                "preloads discovered=%zu launched=%zu completed=%zu "
                "failed=%zu rejected=%zu\n",
                navigation->preloads_discovered,
                navigation->preloads_launched,
                navigation->preloads_completed, navigation->preloads_failed,
                stats.rejected_request_count);
    }
    return ok;
}

static const PageCase preload_case = {
    .name = "speculative script preload",
    .policy = "script-src 'nonce-Ear1y'",
    .html =
        "<!doctype html><head>"
        "<script nonce='Ear1y' src='https://cdn.test/early.js'></script>"
        "<script nonce='Late' src='https://cdn.test/refused.js'></script>"
        "</head><body></body>",
    .resources = preload_resources,
    .resource_count = sizeof(preload_resources)
        / sizeof(preload_resources[0]),
    .probe =
        "globalThis.pocSummary=[globalThis.early,globalThis.refused]"
        ".map(v=>v?'1':'0').join('')",
    .expected = "10",
    .check = preloads_admitted,
};

/* HTML fetches a modulepreload with parser metadata "not-parser-inserted",
   so 'strict-dynamic' admits it without a nonce (reddit's module loader
   inserts one per chunk group while the page parses). A classic script
   preload stays parser-inserted and still needs the nonce. */
static const PageRecord modulepreload_resources[] = {
    SCRIPT("https://csp.test/chunk.mjs", "export const chunk='yes';"),
    SCRIPT("https://cdn.test/classic.js", "globalThis.classic='yes';"),
};

static const PageCase modulepreload_case = {
    .name = "modulepreload under strict-dynamic",
    .policy = "script-src 'strict-dynamic' 'nonce-Ear1y'",
    .html =
        "<!doctype html><head>"
        "<link rel=modulepreload href='https://csp.test/chunk.mjs'>"
        "<link rel=preload as=script href='https://cdn.test/classic.js'>"
        "</head><body><script nonce='Ear1y'>globalThis.ran='ok'</script>"
        "</body>",
    .resources = modulepreload_resources,
    .resource_count = sizeof(modulepreload_resources)
        / sizeof(modulepreload_resources[0]),
    .probe = "globalThis.pocSummary=String(globalThis.ran)",
    .expected = "ok",
    .check = preloads_admitted,
};

/* HTML's map of preloaded resources. Fetch consults it for every request,
   so a parser-inserted <script src> consumes a <link rel=preload
   as=script> with its key: a CORS script (which the HTTP cache cannot
   serve) is fetched once, not twice. */
static const PageRecord parser_preload_resources[] = {
    SCRIPT("https://csp.test/parser.js", "globalThis.parser='yes';"),
};

static size_t replayed_requests(void)
{
    FetchTraceReplayStats stats = {0};
    return fetch_trace_replay_stats(&stats) ? stats.request_count : 0;
}

static bool parser_consumed_preload(NavigationSession *navigation)
{
    const ScriptResult *result = &navigation->page.script_result;
    size_t requests = replayed_requests();
    bool ok = result->parser_scripts_preload_hits == 1u
        && result->preloaded_scripts_released == 0u && requests == 2u;
    if (!ok)
        fprintf(stderr, "parser preload: hits=%zu released=%zu "
                "requests=%zu\n", result->parser_scripts_preload_hits,
                result->preloaded_scripts_released, requests);
    return ok;
}

static const PageCase parser_preload_case = {
    .name = "parser script consumes a preload",
    .html =
        "<!doctype html><head><link rel=preload as=script "
        "crossorigin=anonymous href='https://csp.test/parser.js'></head>"
        "<body><p>x</p><script crossorigin=anonymous "
        "src='https://csp.test/parser.js'></script>"
        "</body>",
    .resources = parser_preload_resources,
    .resource_count = 1,
    .probe = "globalThis.pocSummary=String(globalThis.parser)",
    .expected = "yes",
    .check = parser_consumed_preload,
};

/* A preload whose response fails its own integrity metadata is a network
   error (Fetch), and a script without integrity that consumes it gets
   that network error: the script does not run, fires error, and is not
   fetched again. */
static const PageCase parser_preload_integrity_case = {
    .name = "parser script consumes a preload that failed its integrity",
    .html =
        "<!doctype html><head><link rel=preload as=script "
        "crossorigin=anonymous integrity='sha256-AAAAAAAAAAAAAAAAAAAAAAAAAAAA"
        "AAAAAAAAAAAAAAA=' href='https://csp.test/parser.js'></head>"
        "<body><p>x</p><script crossorigin=anonymous "
        "onerror=\"globalThis.failed='yes'\" "
        "src='https://csp.test/parser.js'></script>"
        "</body>",
    .resources = parser_preload_resources,
    .resource_count = 1,
    .probe = "globalThis.pocSummary=globalThis.parser+'|'+globalThis.failed",
    .expected = "undefined|yes",
    .check = parser_consumed_preload,
};

/* A preload still in flight when parsing ends is not cancelled: the realm
   takes its request over, and a script the page inserts for the same key
   waits for that response instead of fetching the URL again (HTML
   onResponseAvailable). */
static const PageRecord inflight_preload_resources[] = {
    {.url = "https://csp.test/late.js", .content_type = "text/javascript",
     .body = "globalThis.late='yes';", .delay_pumps = 40},
};

static bool inflight_preload_awaited(NavigationSession *navigation)
{
    const ScriptResult *result = &navigation->page.script_result;
    size_t requests = replayed_requests();
    bool ok = result->preloaded_scripts_adopted == 1u
        && result->dynamic_scripts_preload_hits == 1u && requests == 2u;
    if (!ok)
        fprintf(stderr, "in-flight preload: adopted=%zu hits=%zu "
                "requests=%zu\n", result->preloaded_scripts_adopted,
                result->dynamic_scripts_preload_hits, requests);
    return ok;
}

static const PageCase inflight_preload_case = {
    .name = "inserted script waits for an in-flight preload",
    .html =
        "<!doctype html><head><link rel=preload as=script "
        "crossorigin=anonymous href='https://csp.test/late.js'></head>"
        "<body><p>x</p><script>"
        "var s=document.createElement('script');s.crossOrigin='anonymous';"
        "s.src='https://csp.test/late.js';document.head.append(s);"
        "</script></body>",
    .resources = inflight_preload_resources,
    .resource_count = 1,
    .probe = "globalThis.pocSummary=String(globalThis.late)",
    .expected = "yes",
    .check = inflight_preload_awaited,
};

/* The same for a deferred parser script, which runs after parsing ended:
   it waits for the adopted request. */
static const PageRecord deferred_preload_resources[] = {
    {.url = "https://csp.test/deferred.js",
     .content_type = "text/javascript",
     .body = "globalThis.deferred='yes';", .delay_pumps = 40},
};

static bool deferred_preload_awaited(NavigationSession *navigation)
{
    const ScriptResult *result = &navigation->page.script_result;
    size_t requests = replayed_requests();
    bool ok = result->preloaded_scripts_adopted == 1u
        && result->parser_scripts_preload_hits == 1u && requests == 2u;
    if (!ok)
        fprintf(stderr, "deferred preload: adopted=%zu hits=%zu "
                "requests=%zu\n", result->preloaded_scripts_adopted,
                result->parser_scripts_preload_hits, requests);
    return ok;
}

static const PageCase deferred_preload_case = {
    .name = "deferred script waits for an in-flight preload",
    .html =
        "<!doctype html><head><link rel=preload as=script "
        "crossorigin=anonymous href='https://csp.test/deferred.js'>"
        "<script defer crossorigin=anonymous "
        "src='https://csp.test/deferred.js'></script></head><body><p>x</p>"
        "</body>",
    .resources = deferred_preload_resources,
    .resource_count = 1,
    .probe = "globalThis.pocSummary=String(globalThis.deferred)",
    .expected = "yes",
    .check = deferred_preload_awaited,
};

/* A module preload still in flight when parsing ends is the module map's
   fetch (HTML "fetch a single module script"): the realm takes its request
   over, and the module script or import with its key waits for that
   response instead of fetching the URL again. */
static const PageRecord inflight_module_resources[] = {
    {.url = "https://csp.test/late.mjs", .content_type = "text/javascript",
     .body = "globalThis.lateModule='yes';", .delay_pumps = 40},
};

static bool module_preload_awaited(NavigationSession *navigation)
{
    const ScriptResult *result = &navigation->page.script_result;
    size_t requests = replayed_requests();
    bool ok = result->preloaded_scripts_adopted == 1u && requests == 2u;
    if (!ok)
        fprintf(stderr, "in-flight module preload: adopted=%zu "
                "requests=%zu\n", result->preloaded_scripts_adopted,
                requests);
    return ok;
}

static const PageCase inflight_module_preload_case = {
    .name = "inserted module script waits for an in-flight modulepreload",
    .html =
        "<!doctype html><head><link rel=modulepreload "
        "href='https://csp.test/late.mjs'></head>"
        "<body><p>x</p><script>"
        "var s=document.createElement('script');s.type='module';"
        "s.src='https://csp.test/late.mjs';document.head.append(s);"
        "</script></body>",
    .resources = inflight_module_resources,
    .resource_count = 1,
    .probe = "globalThis.pocSummary=String(globalThis.lateModule)",
    .expected = "yes",
    .check = module_preload_awaited,
};

/* A parser-inserted module script (deferred) waits for the scanner's
   request of it, which the realm takes over at commit. */
static const PageCase parser_module_preload_case = {
    .name = "parser module script waits for its in-flight speculative fetch",
    .html =
        "<!doctype html><head><script type=module "
        "src='https://csp.test/late.mjs'></script></head><body><p>x</p>"
        "</body>",
    .resources = inflight_module_resources,
    .resource_count = 1,
    .probe = "globalThis.pocSummary=String(globalThis.lateModule)",
    .expected = "yes",
    .check = module_preload_awaited,
};

static const PageRecord inflight_import_resources[] = {
    {.url = "https://csp.test/dep.mjs", .content_type = "text/javascript",
     .body = "export const dep='yes';", .delay_pumps = 40},
};

/* An import waits for a modulepreload of its URL. */
static const PageCase import_module_preload_case = {
    .name = "import waits for an in-flight modulepreload",
    .html =
        "<!doctype html><head><link rel=modulepreload "
        "href='https://csp.test/dep.mjs'></head><body><p>x</p>"
        "<script type=module>import {dep} from 'https://csp.test/dep.mjs';"
        "globalThis.dep=dep;</script></body>",
    .resources = inflight_import_resources,
    .resource_count = 1,
    .probe = "globalThis.pocSummary=String(globalThis.dep)",
    .expected = "yes",
    .check = module_preload_awaited,
};

/* The same for an import of a parser-inserted module script, which
   carries its parser metadata, while HTML fetches a modulepreload as
   not parser-inserted; the module prefetcher leaves the import to the
   preload. The root's own speculative fetch completes first and is served
   from the HTTP cache. */
static const PageRecord inflight_root_import_resources[] = {
    {.url = "https://csp.test/dep.mjs", .content_type = "text/javascript",
     .body = "export const dep='yes';", .delay_pumps = 40},
    {.url = "https://csp.test/root.mjs", .content_type = "text/javascript",
     .body = "import {dep} from './dep.mjs';globalThis.rootDep=dep;",
     .header = "cache-control: max-age=600"},
};

static bool root_import_preload_awaited(NavigationSession *navigation)
{
    const ScriptResult *result = &navigation->page.script_result;
    size_t requests = replayed_requests();
    bool ok = result->preloaded_scripts_adopted >= 1u && requests == 3u;
    if (!ok)
        fprintf(stderr, "root import module preload: adopted=%zu "
                "requests=%zu\n", result->preloaded_scripts_adopted,
                requests);
    return ok;
}

static const PageCase root_import_module_preload_case = {
    .name = "parser module script's import waits for a modulepreload",
    .html =
        "<!doctype html><head><link rel=modulepreload "
        "href='https://csp.test/dep.mjs'><script type=module "
        "src='https://csp.test/root.mjs'></script></head><body><p>x</p>"
        "</body>",
    .resources = inflight_root_import_resources,
    .resource_count = 2,
    .probe = "globalThis.pocSummary=String(globalThis.rootDep)",
    .expected = "yes",
    .check = root_import_preload_awaited,
};

/* A modulepreload's integrity metadata is checked only on a fetch with the
   same metadata: a module script without any fetches the URL itself. */
static bool module_preload_refused(NavigationSession *navigation)
{
    (void) navigation;
    size_t requests = replayed_requests();
    if (requests != 3u)
        fprintf(stderr, "refused module preload: requests=%zu\n", requests);
    return requests == 3u;
}

static const PageCase integrity_module_preload_case = {
    .name = "module script without integrity skips a modulepreload with it",
    .html =
        "<!doctype html><head><link rel=modulepreload integrity='sha256-"
        "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA=' "
        "href='https://csp.test/late.mjs'></head>"
        "<body><p>x</p><script>"
        "var s=document.createElement('script');s.type='module';"
        "s.src='https://csp.test/late.mjs';document.head.append(s);"
        "</script></body>",
    .resources = inflight_module_resources,
    .resource_count = 1,
    .probe = "globalThis.pocSummary=String(globalThis.lateModule)",
    .expected = "yes",
    .check = module_preload_refused,
};

/* A data: module script may be longer than a URL buffer: its absolute
   imports resolve as from a short one, and a relative import (which a
   data: URL cannot be the base of) rejects with a TypeError. The loader
   refused both without an exception, so import() rejected with the
   engine's uninitialized marker, which a page's `const x = await
   import(...)` then read as a TDZ ReferenceError. */
#define LONG_BASE_X16 "xxxxxxxxxxxxxxxx"
#define LONG_BASE_X256 LONG_BASE_X16 LONG_BASE_X16 LONG_BASE_X16 \
    LONG_BASE_X16 LONG_BASE_X16 LONG_BASE_X16 LONG_BASE_X16 LONG_BASE_X16 \
    LONG_BASE_X16 LONG_BASE_X16 LONG_BASE_X16 LONG_BASE_X16 LONG_BASE_X16 \
    LONG_BASE_X16 LONG_BASE_X16 LONG_BASE_X16
static const PageRecord long_base_resources[] = {
    SCRIPT("https://csp.test/dep.mjs", "export const dep='ok';"),
};

static const PageCase long_base_import_case = {
    .name = "imports from an over-long data: module",
    .html =
        "<!doctype html><head></head><body><p>x</p><script type=module "
        "src=\"data:text/javascript,function%20name(e){return%20e%20"
        "instanceof%20Error?e.name:'other:'+typeof%20e}"
        "Promise.all([import('https://csp.test/dep.mjs').then(function(m)"
        "{return%20m.dep},name),import('./dep.mjs').then(function(){return"
        "'loaded'},name)]).then(function(v){globalThis.longBase=v.join('|')"
        "})/*"
        LONG_BASE_X256 LONG_BASE_X256 LONG_BASE_X256 LONG_BASE_X256
        LONG_BASE_X256 LONG_BASE_X256 LONG_BASE_X256 LONG_BASE_X256
        LONG_BASE_X256 "*/\"></script></body>",
    .resources = long_base_resources,
    .resource_count = 1,
    .probe = "globalThis.pocSummary=String(globalThis.longBase)",
    .expected = "ok|TypeError",
};

/* A data: module that never runs leaves nothing behind: its URL is its
   source, and the registry would hold every one until the page goes. */
static bool refused_data_modules_forgotten(NavigationSession *navigation)
{
    const ScriptRuntime *runtime = navigation->page.runtime;
    size_t held = 0;
    for (size_t i = 0; i < runtime->module_base_count; i++)
        held += strlen(runtime->module_bases[i].request_url);
    if (held >= 8192u)
        fprintf(stderr, "refused data: modules hold %zu bytes\n", held);
    return held < 8192u;
}

#define IMPORT_REPEATEDLY(prefix, body) \
    "(async()=>{var n=0;for(var i=0;i<12;i++)try{await import('" prefix \
    "/*'+i+'x'.repeat(9000)+'*/" body "')}catch(e){n++}" \
    "globalThis.refused=(globalThis.refused||0)+n})()"
static const PageCase policy_refused_data_modules_case = {
    .name = "data: modules a policy refuses",
    .policy = "script-src 'unsafe-inline'",
    .html =
        "<!doctype html><head><script>"
        IMPORT_REPEATEDLY("data:text/javascript,", "")
        "</script></head><body></body>",
    .probe = "globalThis.pocSummary=String(globalThis.refused)",
    .expected = "12",
    .check = refused_data_modules_forgotten,
};

/* `with { type: 'json' }` makes a data: URL's JSON the default export; the
   type and the attribute must agree. */
static const PageCase json_data_module_case = {
    .name = "JSON modules from data: URLs",
    .html =
        "<!doctype html><head></head><body><script type=module>"
        "import data from 'data:application/json,{\"a\":[1,\"\\u00e9\"]}' "
        "with { type: 'json' };"
        "const name=e=>e instanceof Error?e.name:'other',"
        "load=(url,options)=>import(url,options).then("
        "m=>JSON.stringify(m.default)+Object.keys(m),name),"
        "json={with:{type:'json'}};"
        "globalThis.jsonModules=[JSON.stringify(data),"
        "await load('data:text/json;base64,WzEsMl0=',json),"
        "await load('data:application/ld+json;charset=utf-8,true',json),"
        "await load('data:application/json,{bad',json),"
        "await load('data:text/plain,1',json),"
        "await load('data:text/javascript,export default 1',json),"
        "await load('data:application/json,3'),"
        "(await import('data:application/json,[4]',json)).default"
        "===(await import('data:application/json,[4]',json)).default"
        "].join('|')</script></body>",
    .probe = "globalThis.pocSummary=String(globalThis.jsonModules)",
    .expected = "{\"a\":[1,\"\303\251\"]}|[1,2]default|truedefault|"
        "SyntaxError|TypeError|TypeError|TypeError|true",
};

static const PageCase broken_data_modules_case = {
    .name = "data: modules that do not compile or decode",
    .html =
        "<!doctype html><head><script>"
        IMPORT_REPEATEDLY("data:text/javascript,", "not a script") ";"
        IMPORT_REPEATEDLY("data:text/plain,", "")
        "</script></head><body></body>",
    .probe = "globalThis.pocSummary=String(globalThis.refused)",
    .expected = "24",
    .check = refused_data_modules_forgotten,
};

/* data: modules count among the page's scripts, of which 16 may run: the
   inline one and 15 of these. */
static const PageCase data_module_quota_case = {
    .name = "data: modules within the script limit",
    .html =
        "<!doctype html><head><script>(async()=>{var ran=0,names='';"
        "for(var i=0;i<20;i++)try{ran+=(await import("
        "'data:text/javascript,export default 1//'+i)).default}"
        "catch(e){names=e.name}globalThis.quota=ran+names})()"
        "</script></head><body></body>",
    .probe = "globalThis.pocSummary=String(globalThis.quota)",
    .expected = "15RangeError",
};

/* A redirected module preload stays out of the module HTTP cache: a hit
   skips the redirect-time CSP checks, which the preload passed with its
   nonce. A later module script without the nonce, whose own URL the policy
   allows, fetches the URL itself. */
static const PageRecord redirected_preload_resources[] = {
    {.url = "https://csp.test/r.mjs", .content_type = "text/javascript",
     .body = "globalThis.redirected='yes';",
     .header = "cache-control: max-age=600",
     .effective_url = "https://csp.test/elsewhere.mjs"},
};

static bool redirected_preload_refetched(NavigationSession *navigation)
{
    (void) navigation;
    size_t requests = replayed_requests();
    if (requests != 3u)
        fprintf(stderr, "redirected module preload: requests=%zu\n",
                requests);
    return requests == 3u;
}

static const PageCase redirected_module_preload_case = {
    .name = "redirected modulepreload is not served from the cache",
    .policy = "script-src 'nonce-x' https://csp.test/r.mjs",
    .html =
        "<!doctype html><head><link rel=modulepreload nonce=x "
        "href='https://csp.test/r.mjs'></head><body><p>x</p>"
        "<script type=module src='https://csp.test/r.mjs'></script>"
        "</body>",
    .resources = redirected_preload_resources,
    .resource_count = 1,
    .probe = "globalThis.pocSummary=String(globalThis.redirected)",
    .expected = "yes",
    .check = redirected_preload_refetched,
};

/* A policy a later <meta> adds never checked a preload made before it
   (here while a parser-blocking script waits): the module script and the
   classic script fetch their URLs themselves. */
static const PageRecord meta_after_preload_resources[] = {
    {.url = "https://csp.test/late.mjs", .content_type = "text/javascript",
     .body = "globalThis.lateModule='yes';", .delay_pumps = 40},
    {.url = "https://csp.test/late.js", .content_type = "text/javascript",
     .body = "globalThis.late='yes';", .delay_pumps = 40},
    {.url = "https://csp.test/block.js", .content_type = "text/javascript",
     .body = "globalThis.blocked='yes';", .delay_pumps = 10,
     .header = "cache-control: max-age=600"},
};

static bool meta_after_preload_refetched(NavigationSession *navigation)
{
    (void) navigation;
    size_t requests = replayed_requests();
    if (requests != 6u)
        fprintf(stderr, "preload before meta: requests=%zu\n", requests);
    return requests == 6u;
}

static const PageCase meta_after_preload_case = {
    .name = "a preload made before a meta policy is not consumed",
    .html =
        "<!doctype html><head><link rel=modulepreload "
        "href='https://csp.test/late.mjs'><link rel=preload as=script "
        "crossorigin=anonymous href='https://csp.test/late.js'>"
        "<script src='https://csp.test/block.js'></script>"
        "<meta http-equiv=Content-Security-Policy content=\"script-src "
        "'nonce-m' https://csp.test\"></head><body><p>x</p><script nonce=m>"
        "var s=document.createElement('script');s.type='module';"
        "s.src='https://csp.test/late.mjs';document.head.append(s);"
        "var c=document.createElement('script');c.crossOrigin='anonymous';"
        "c.src='https://csp.test/late.js';document.head.append(c);"
        "</script></body>",
    .resources = meta_after_preload_resources,
    .resource_count = 3,
    .probe = "globalThis.pocSummary=globalThis.lateModule+'|'+"
             "globalThis.late",
    .expected = "yes|yes",
    .check = meta_after_preload_refetched,
};

/* A same-document URL change while the page parses keeps the origin the
   preload's request was made for: the realm still adopts it. */
static const PageCase replaced_url_preload_case = {
    .name = "modulepreload is adopted after replaceState",
    .html =
        "<!doctype html><head><link rel=modulepreload "
        "href='https://csp.test/late.mjs'></head>"
        "<body><p>x</p><script>history.replaceState(null,'','/moved');"
        "var s=document.createElement('script');s.type='module';"
        "s.src='https://csp.test/late.mjs';document.head.append(s);"
        "</script></body>",
    .resources = inflight_module_resources,
    .resource_count = 1,
    .probe = "globalThis.pocSummary=String(globalThis.lateModule)",
    .expected = "yes",
    .check = module_preload_awaited,
};

/* A module preload the module HTTP cache holds fresh leaves the map: the
   import that reads it from the cache leaves no READY entry holding its
   body and a slot. */
static const PageRecord settled_preload_resources[] = {
    {.url = "https://csp.test/dep.mjs", .content_type = "text/javascript",
     .body = "export const dep='yes';", .delay_pumps = 10,
     .header = "cache-control: max-age=600"},
    {.url = "https://csp.test/root.mjs", .content_type = "text/javascript",
     .body = "import {dep} from './dep.mjs';globalThis.rootDep=dep;",
     .header = "cache-control: max-age=600"},
};

static bool settled_preload_left_map(NavigationSession *navigation)
{
    const ScriptRuntime *runtime = navigation->page.runtime;
    size_t held = 0;
    for (size_t i = 0; runtime != NULL && i < SCRIPT_PRELOADED_SCRIPT_LIMIT;
         i++) {
        if (runtime->bridge.preloaded_scripts[i].state
            != SCRIPT_PRELOADED_SCRIPT_EMPTY) held++;
    }
    size_t requests = replayed_requests();
    if (held != 0 || requests != 3u)
        fprintf(stderr, "settled module preload: held=%zu requests=%zu\n",
                held, requests);
    return held == 0 && requests == 3u;
}

static const PageCase settled_module_preload_case = {
    .name = "cached modulepreload leaves the map",
    .html =
        "<!doctype html><head><link rel=modulepreload "
        "href='https://csp.test/dep.mjs'><script>globalThis.realm=1;"
        "</script></head><body><p>x</p></body>",
    .resources = settled_preload_resources,
    .resource_count = 2,
    /* Inserts the importing module script once the preload has settled. */
    .probe = "globalThis.turns=(globalThis.turns||0)+1;"
             "if(globalThis.turns==24){var s=document.createElement("
             "'script');s.type='module';s.src='https://csp.test/root.mjs';"
             "document.head.append(s)}"
             "globalThis.pocSummary=String(globalThis.rootDep)",
    .expected = "yes",
    .check = settled_preload_left_map,
};

/* Fetch's "strip url for use as a referrer": a local scheme's URL (about:,
   blob:, data:) as the referrer source gives a request with no referrer,
   not one refused for want of an origin. */
static bool local_referrer_sources_stripped(void)
{
    static const char *const sources[] = {
        "about:blank", "about:srcdoc",
        "blob:https://csp.test/6f4e0c1a-58d2-4b8e-9a7e-2d6c1b0f3e11",
        "data:text/javascript,export%20default%201"
    };
    bool ok = true;
    for (size_t i = 0; i < sizeof(sources) / sizeof(sources[0]); i++) {
        TilefinchRequestContext context = {
            .target_url = "https://csp.test/dep.mjs",
            .initiator_url = PAGE_URL,
            .top_level_url = PAGE_URL,
            .method = "GET",
            .mode = TILEFINCH_REQUEST_MODE_CORS,
            .credentials = TILEFINCH_CREDENTIALS_SAME_ORIGIN,
            .destination = TILEFINCH_DESTINATION_SCRIPT,
        };
        FetchPreparedPageRequest prepared;
        bool ready = fetch_prepare_page_request_context(
            &context, sources[i], "", NULL, NULL, NULL, NULL, &prepared,
            NULL);
        const FetchRequest *request = ready
            ? fetch_prepared_page_request(&prepared) : NULL;
        if (request == NULL || request->referer != NULL) {
            fprintf(stderr, "local referrer source %s: prepared=%d "
                    "referer=%s\n", sources[i], request != NULL,
                    request == NULL || request->referer == NULL
                        ? "none" : request->referer);
            ok = false;
        }
    }
    return ok;
}

/* HTML's CORS settings attribute, as the request it makes. A bare
   crossorigin (which lexbor stores without a value), "" and an invalid
   value are Anonymous, "use-credentials" in any case is Use Credentials,
   and no attribute is No CORS. Each state is read from what the network
   layer let through: a cross-origin response without
   Access-Control-Allow-Origin passes only a no-cors request, and one with
   "*" passes no-cors and anonymous CORS but not credentialed CORS. */
#define CORS_PAIR(name_, kind_, ext_, body_) \
    {.url = "https://cors.test/" name_ "-plain." ext_, \
     .content_type = (kind_), .body = body_("plain-" name_)}, \
    {.url = "https://cors.test/" name_ "-star." ext_, \
     .content_type = (kind_), .body = body_("star-" name_), \
     .header = "access-control-allow-origin: *"}
#define CORS_SCRIPT_BODY(marker_) "ran.push('" marker_ "')"
#define CORS_SCRIPTS(name_) \
    CORS_PAIR(name_, "text/javascript", "js", CORS_SCRIPT_BODY)
static const PageRecord cors_script_resources[] = {
    CORS_SCRIPTS("absent"), CORS_SCRIPTS("bare"), CORS_SCRIPTS("empty"),
    CORS_SCRIPTS("anonymous"), CORS_SCRIPTS("invalid"),
    CORS_SCRIPTS("credentials"), CORS_SCRIPTS("upper"),
};

#define CORS_SCRIPT_TAG(attribute_, kind_, name_) \
    "<script " attribute_ " src='https://cors.test/" name_ "-" kind_ \
    ".js'></script>"
#define CORS_SCRIPT_TAGS(attribute_, name_) \
    CORS_SCRIPT_TAG(attribute_, "plain", name_) \
    CORS_SCRIPT_TAG(attribute_, "star", name_)

/* What the matrix lets through: absent passes both responses, the
   Anonymous states only "*", and Use Credentials neither. */
#define CORS_MATRIX_PASSED \
    "plain-absent,star-absent,star-bare,star-empty,star-anonymous," \
    "star-invalid"

static const PageCase cors_parser_script_case = {
    .name = "parser script crossorigin states",
    .html =
        "<!doctype html><head><script>globalThis.ran=[]</script></head>"
        "<body><p>x</p>"
        CORS_SCRIPT_TAGS("", "absent")
        CORS_SCRIPT_TAGS("crossorigin", "bare")
        CORS_SCRIPT_TAGS("crossorigin=''", "empty")
        CORS_SCRIPT_TAGS("crossorigin=anonymous", "anonymous")
        CORS_SCRIPT_TAGS("crossorigin=zz", "invalid")
        CORS_SCRIPT_TAGS("crossorigin=use-credentials", "credentials")
        CORS_SCRIPT_TAGS("crossorigin=USE-CREDENTIALS", "upper")
        "</body>",
    .resources = cors_script_resources,
    .resource_count = sizeof(cors_script_resources)
        / sizeof(cors_script_resources[0]),
    .probe = "globalThis.pocSummary=ran.join(',')",
    .expected = CORS_MATRIX_PASSED,
};

/* Scripts the page inserts read the attribute as parsed ones do (a bare
   attribute cannot be written through setAttribute). */
static const PageCase cors_dynamic_script_case = {
    .name = "inserted script crossorigin states",
    .html =
        "<!doctype html><head><script>globalThis.ran=[]</script></head>"
        "<body><p>x</p><script>"
        "for(const[name,value]of[['absent',null],['empty',''],"
        "['anonymous','anonymous'],['invalid','zz'],"
        "['credentials','use-credentials'],['upper','USE-CREDENTIALS']])"
        "for(const kind of['plain','star']){"
        "const s=document.createElement('script');s.async=false;"
        "if(value!==null)s.setAttribute('crossorigin',value);"
        "s.src='https://cors.test/'+name+'-'+kind+'.js';"
        "document.body.append(s)}</script></body>",
    .resources = cors_script_resources,
    .resource_count = sizeof(cors_script_resources)
        / sizeof(cors_script_resources[0]),
    .probe = "globalThis.pocSummary=ran.join(',')",
    .expected = "plain-absent,star-absent,star-empty,star-anonymous,"
        "star-invalid",
};

/* A module script is always a CORS request; crossorigin picks its
   credentials. */
static const PageRecord cors_module_resources[] = {
    {.url = "https://cors.test/absent.mjs", .content_type = "text/javascript",
     .body = "ran.push('absent')", .header = "access-control-allow-origin: *"},
    {.url = "https://cors.test/bare.mjs", .content_type = "text/javascript",
     .body = "ran.push('bare')", .header = "access-control-allow-origin: *"},
    {.url = "https://cors.test/invalid.mjs", .content_type = "text/javascript",
     .body = "ran.push('invalid')",
     .header = "access-control-allow-origin: *"},
    {.url = "https://cors.test/credentials.mjs",
     .content_type = "text/javascript", .body = "ran.push('credentials')",
     .header = "access-control-allow-origin: *"},
    {.url = "https://cors.test/upper.mjs", .content_type = "text/javascript",
     .body = "ran.push('upper')", .header = "access-control-allow-origin: *"},
    {.url = "https://cors.test/plain.mjs", .content_type = "text/javascript",
     .body = "ran.push('plain')"},
};

static const PageCase cors_module_script_case = {
    .name = "module script crossorigin states",
    .html =
        "<!doctype html><head><script>globalThis.ran=[]</script></head>"
        "<body><p>x</p>"
        "<script type=module src='https://cors.test/absent.mjs'></script>"
        "<script type=module crossorigin "
        "src='https://cors.test/bare.mjs'></script>"
        "<script type=module crossorigin=zz "
        "src='https://cors.test/invalid.mjs'></script>"
        "<script type=module crossorigin=use-credentials "
        "src='https://cors.test/credentials.mjs'></script>"
        "<script type=module crossorigin=USE-CREDENTIALS "
        "src='https://cors.test/upper.mjs'></script>"
        "<script type=module src='https://cors.test/plain.mjs'></script>"
        "</body>",
    .resources = cors_module_resources,
    .resource_count = sizeof(cors_module_resources)
        / sizeof(cors_module_resources[0]),
    .probe = "globalThis.pocSummary=ran.join(',')",
    .expected = "absent,bare,invalid",
};

#define CORS_STYLE_BODY(marker_) "p{color:#123456}"
#define CORS_STYLES(name_) CORS_PAIR(name_, "text/css", "css", CORS_STYLE_BODY)
static const PageRecord cors_style_resources[] = {
    CORS_STYLES("absent"), CORS_STYLES("bare"), CORS_STYLES("empty"),
    CORS_STYLES("anonymous"), CORS_STYLES("invalid"),
    CORS_STYLES("credentials"), CORS_STYLES("upper"),
};

#define CORS_LINK(attribute_, kind_, name_) \
    "<link rel=stylesheet " attribute_ " href='https://cors.test/" name_ \
    "-" kind_ ".css' onload=\"ran.push('" kind_ "-" name_ "')\">"
#define CORS_LINK_TAGS(attribute_, name_) \
    CORS_LINK(attribute_, "plain", name_) CORS_LINK(attribute_, "star", name_)

static const PageCase cors_stylesheet_case = {
    .name = "stylesheet crossorigin states",
    .html =
        "<!doctype html><head><script>globalThis.ran=[]</script>"
        CORS_LINK_TAGS("", "absent")
        CORS_LINK_TAGS("crossorigin", "bare")
        CORS_LINK_TAGS("crossorigin=''", "empty")
        CORS_LINK_TAGS("crossorigin=anonymous", "anonymous")
        CORS_LINK_TAGS("crossorigin=zz", "invalid")
        CORS_LINK_TAGS("crossorigin=use-credentials", "credentials")
        CORS_LINK_TAGS("crossorigin=USE-CREDENTIALS", "upper")
        "</head><body><p>x</p></body>",
    .resources = cors_style_resources,
    .resource_count = sizeof(cors_style_resources)
        / sizeof(cors_style_resources[0]),
    .probe = "globalThis.pocSummary=ran.join(',')",
    .expected = CORS_MATRIX_PASSED,
    .maximum_stylesheets = 14,
};

/* The speculative scanner, the <link rel=preload> element and the
   <script> element agree on a bare crossorigin: all three key the request
   (url, CORS, same-origin credentials), so the link takes over the
   request the scanner started for the deferred script, and the script
   consumes it: one fetch in all. */
static const PageRecord bare_preload_resources[] = {
    {.url = "https://csp.test/bare.js", .content_type = "text/javascript",
     .body = "globalThis.bare='yes';", .delay_pumps = 40},
};

static const PageCase bare_preload_case = {
    .name = "bare crossorigin preload and script agree",
    .html =
        "<!doctype html><head><link rel=preload as=script crossorigin "
        "href='https://csp.test/bare.js'>"
        "<script defer crossorigin src='https://csp.test/bare.js'></script>"
        "</head><body><p>x</p></body>",
    .resources = bare_preload_resources,
    .resource_count = 1,
    .probe = "globalThis.pocSummary=String(globalThis.bare)",
    .expected = "yes",
    .check = parser_consumed_preload,
};

/* A scanner request is the preload entry whether or not it has completed
   when the parser reaches the link. Here the deferred script's request
   completes first (no delay), so it was never a link's request and must
   still be consumed: one fetch in all. */
static const PageRecord early_preload_resources[] = {
    SCRIPT("https://csp.test/early.js", "globalThis.early='yes';"),
};

static const PageCase early_preload_case = {
    .name = "deferred script consumes a completed scanner request",
    .html =
        "<!doctype html><head><link rel=preload as=script "
        "crossorigin=anonymous href='https://csp.test/early.js'>"
        "<script defer crossorigin=anonymous "
        "src='https://csp.test/early.js'></script></head><body><p>x</p>"
        "</body>",
    .resources = early_preload_resources,
    .resource_count = 1,
    .probe = "globalThis.pocSummary=String(globalThis.early)",
    .expected = "yes",
    .check = parser_consumed_preload,
};

/* The same for a parser-blocking head script preceded by its own
   preload: the scanner's completed request serves it. */
static const PageRecord blocking_preload_resources[] = {
    SCRIPT("https://csp.test/blocking.js", "globalThis.blocking='yes';"),
};

static const PageCase blocking_preload_case = {
    .name = "blocking script consumes its preload",
    .html =
        "<!doctype html><head><link rel=preload as=script "
        "crossorigin=anonymous href='https://csp.test/blocking.js'>"
        "<script crossorigin=anonymous "
        "src='https://csp.test/blocking.js'></script></head><body><p>x</p>"
        "</body>",
    .resources = blocking_preload_resources,
    .resource_count = 1,
    .probe = "globalThis.pocSummary=String(globalThis.blocking)",
    .expected = "yes",
    .check = parser_consumed_preload,
};

/* Every CORS script the scanner requests fits in the map of preloaded
   resources: six deferred crossorigin scripts are fetched once each. The
   map had four entries, so the fifth and sixth were fetched again. */
static const PageRecord six_preload_resources[] = {
    SCRIPT("https://csp.test/s1.js", "globalThis.s=(globalThis.s||'')+1;"),
    SCRIPT("https://csp.test/s2.js", "globalThis.s+=2;"),
    SCRIPT("https://csp.test/s3.js", "globalThis.s+=3;"),
    SCRIPT("https://csp.test/s4.js", "globalThis.s+=4;"),
    SCRIPT("https://csp.test/s5.js", "globalThis.s+=5;"),
    SCRIPT("https://csp.test/s6.js", "globalThis.s+=6;"),
};

static bool six_preloads_consumed(NavigationSession *navigation)
{
    const ScriptResult *result = &navigation->page.script_result;
    size_t requests = replayed_requests();
    bool ok = result->parser_scripts_preload_hits == 6u
        && result->preloaded_scripts_released == 0u && requests == 7u;
    if (!ok)
        fprintf(stderr, "six preloads: hits=%zu released=%zu "
                "requests=%zu\n", result->parser_scripts_preload_hits,
                result->preloaded_scripts_released, requests);
    return ok;
}

#define SIX_DEFERRED(n) \
    "<script defer crossorigin=anonymous " \
    "src='https://csp.test/s" #n ".js'></script>"

static const PageCase six_preload_case = {
    .name = "six CORS scripts are fetched once each",
    .html =
        "<!doctype html><head>" SIX_DEFERRED(1) SIX_DEFERRED(2)
        SIX_DEFERRED(3) SIX_DEFERRED(4) SIX_DEFERRED(5) SIX_DEFERRED(6)
        "</head><body><p>x</p></body>",
    .resources = six_preload_resources,
    .resource_count = 6,
    .probe = "globalThis.pocSummary=String(globalThis.s)",
    .expected = "123456",
    .check = six_preloads_consumed,
};

#undef SIX_DEFERRED

/* Responses held for the realm before it exists stay within the map's
   byte bound: of two 1.2 MiB CORS scripts only the first is held, and the
   second, which the map could not take, is fetched by its script. Held
   without a bound, the second was offered to the map and dropped there. */
#define BIG_PRELOAD_BYTES (1200u * 1024u)
static char big_preload_a[BIG_PRELOAD_BYTES + 64u];
static char big_preload_b[BIG_PRELOAD_BYTES + 64u];
/* Long enough that both responses complete while it is parsed. */
#define BIG_PRELOAD_PAGE_BYTES (6u * 1024u * 1024u)
static char big_preload_html[BIG_PRELOAD_PAGE_BYTES + 512u];

static void big_preload_fill(char *body, const char *name)
{
    int used = snprintf(body, 64u, "globalThis.%s='yes';/*", name);
    memset(body + used, 'x', BIG_PRELOAD_BYTES - (size_t) used);
    memcpy(body + BIG_PRELOAD_BYTES, "*/", 3u);
}

static void big_preload_page_fill(void)
{
    int used = snprintf(big_preload_html, 512u,
        "<!doctype html><head>"
        "<script defer crossorigin=anonymous "
        "src='https://csp.test/big-a.js'></script>"
        "<script defer crossorigin=anonymous "
        "src='https://csp.test/big-b.js'></script></head><body><p>");
    memset(big_preload_html + used, 'x',
           BIG_PRELOAD_PAGE_BYTES - (size_t) used);
    memcpy(big_preload_html + BIG_PRELOAD_PAGE_BYTES, "</p></body>", 12u);
}

static const PageRecord big_preload_resources[] = {
    SCRIPT("https://csp.test/big-a.js", big_preload_a),
    SCRIPT("https://csp.test/big-b.js", big_preload_b),
};

static bool big_preloads_bounded(NavigationSession *navigation)
{
    const ScriptResult *result = &navigation->page.script_result;
    size_t requests = replayed_requests();
    bool ok = result->parser_scripts_preload_hits == 1u
        && result->preloaded_scripts_released == 0u && requests == 4u;
    if (!ok)
        fprintf(stderr, "big preloads: hits=%zu released=%zu "
                "requests=%zu\n", result->parser_scripts_preload_hits,
                result->preloaded_scripts_released, requests);
    return ok;
}

static const PageCase big_preload_case = {
    .name = "held preload responses stay within the byte bound",
    .html = big_preload_html,
    .resources = big_preload_resources,
    .resource_count = 2,
    .probe = "globalThis.pocSummary=globalThis.big_a+globalThis.big_b",
    .expected = "yesyes",
    .check = big_preloads_bounded,
    .maximum_script_file_bytes = 2u * BIG_PRELOAD_BYTES,
    .maximum_page_bytes = BIG_PRELOAD_PAGE_BYTES + 512u,
};

/* The same key from different spellings of one state: a bare preload is
   consumed by an explicitly anonymous script, and an upper-case
   use-credentials preload by a lower-case one. */
static const PageRecord spelled_preload_resources[] = {
    SCRIPT("https://csp.test/anonymous.js", "globalThis.anonymous='yes';"),
    SCRIPT("https://csp.test/credentials.js",
           "globalThis.credentials='yes';"),
};

static bool spelled_preloads_consumed(NavigationSession *navigation)
{
    const ScriptResult *result = &navigation->page.script_result;
    size_t requests = replayed_requests();
    bool ok = result->parser_scripts_preload_hits == 2u
        && result->preloaded_scripts_released == 0u && requests == 3u;
    if (!ok)
        fprintf(stderr, "spelled preloads: hits=%zu released=%zu "
                "requests=%zu\n", result->parser_scripts_preload_hits,
                result->preloaded_scripts_released, requests);
    return ok;
}

static const PageCase spelled_preload_case = {
    .name = "crossorigin spellings share a preload key",
    .html =
        "<!doctype html><head><link rel=preload as=script crossorigin "
        "href='https://csp.test/anonymous.js'>"
        "<link rel=preload as=script crossorigin=USE-CREDENTIALS "
        "href='https://csp.test/credentials.js'></head><body><p>x</p>"
        "<script crossorigin=anonymous "
        "src='https://csp.test/anonymous.js'></script>"
        "<script crossorigin=use-credentials "
        "src='https://csp.test/credentials.js'></script></body>",
    .resources = spelled_preload_resources,
    .resource_count = 2,
    .probe = "globalThis.pocSummary=[globalThis.anonymous,"
        "globalThis.credentials].join()",
    .expected = "yes,yes",
    .check = spelled_preloads_consumed,
};

/* A nonced data: module larger than any URL buffer (Reddit's loader is a
   34 KB data: module): CSP reads only the scheme. */
static char long_data_html[8192];

static PageCase long_data_case = {
    .name = "long nonced data: module",
    .policy = "script-src 'self' 'strict-dynamic' 'nonce-L0ng'",
    .html = long_data_html,
    .probe = "globalThis.pocSummary=String(globalThis.longData)",
    .expected = "yes",
};

/* Review follow-ups. */

/* Inline hash sources of every SRI algorithm, beside 'unsafe-inline' (which
   any hash source disables): the listed scripts run, the other does not. */
static const PageCase inline_sha2_case = {
    .name = "inline sha384/sha512 hashes",
    .policy = "script-src 'unsafe-inline' "
        "'sha384-7Y/9zqY0Wy0Ngt+6q5t/ypIoswvqIanXup7yFD8XAqxqVnDPrfS8sFdcuR1bHaLY' "
        "'sha512-n3k/zw7tyDlzZFEVWBSaPlS52uwmeNOPBYvmci3Fdi8iit8bInTPrpkk36TncfxcPsFYvNps0Ngf76X5ojj5VA=='",
    .html =
        "<!doctype html><head><script>globalThis.h384='yes';</script>"
        "<script>globalThis.h512='yes';</script>"
        "<script>globalThis.unlisted='yes';</script></head><body></body>",
    .probe = "globalThis.pocSummary=[globalThis.h384,globalThis.h512,"
        "globalThis.unlisted].map(v=>v?'1':'0').join('')",
    .expected = "110",
};

/* Dangling markup (an unclosed injected tag swallowing a later legitimate
   script tag) must not lend that tag's nonce to the injected URL: neither
   the parser's element nor the speculative preload scanner may use it. */
static const PageRecord dangling_resources[] = {
    SCRIPT("https://cdn.test/evil.js", "globalThis.evil='yes';"),
    SCRIPT("https://cdn.test/good.js", "globalThis.good='yes';"),
};

static bool evil_never_fetched(NavigationSession *navigation)
{
    (void) navigation;
    /* Record 1 is evil.js (record 0 is the document). */
    if (!fetch_trace_replay_record_was_claimed(1)) return true;
    fprintf(stderr, "dangling-markup URL was fetched\n");
    return false;
}

static const PageCase dangling_case = {
    .name = "dangling markup nonce",
    .policy = "script-src 'nonce-Ear1y'",
    .html =
        "<!doctype html><head><title>x</title>"
        "<script src='https://cdn.test/evil.js' "
        "<script nonce='Ear1y' src='https://cdn.test/good.js'></script>"
        "<script nonce='Ear1y' src='https://cdn.test/good.js'></script>"
        "</head><body></body>",
    .resources = dangling_resources,
    .resource_count = 2,
    .probe = "globalThis.pocSummary=[globalThis.evil,globalThis.good]"
        ".map(v=>v?'1':'0').join('')",
    .expected = "01",
    .check = evil_never_fetched,
};

/* HTML cloning steps copy [[CryptographicNonce]], for parser-hidden and
   IDL-set nonces alike; the clone's attribute stays empty. */
static const PageCase clone_case = {
    .name = "clone keeps the nonce",
    .policy = "script-src 'nonce-C1one'",
    .html =
        "<!doctype html><head></head><body>"
        "<script nonce='C1one' id=src>globalThis.first=1;</script>"
        "<p id=pp nonce='C1one'>x</p>"
        "<script nonce='C1one'>"
        "var m=document.createElement('script');"
        "m.nonce=document.getElementById('src').nonce;"
        "m.textContent='globalThis.viaClone=1';"
        "document.body.append(m.cloneNode(true));</script></body>",
    .probe =
        "(()=>{const s=document.getElementById('src').cloneNode(true),"
        "p=document.getElementById('pp').cloneNode(false);"
        "globalThis.pocSummary=[globalThis.first,globalThis.viaClone,"
        "s.nonce==='C1one',p.nonce==='C1one',p.getAttribute('nonce')==='']"
        ".map(v=>v?'1':'0').join('')})()",
    .expected = "11111",
};

/* Injected markup with many distinct nonces cannot exhaust the slots and
   leave a legitimate nonce readable; an unlisted nonce past the bounded
   table is still hidden (its IDL value is what is given up). */
static char exhaust_html[24576];

static PageCase exhaust_case = {
    .name = "nonce slot exhaustion",
    .policy = "script-src 'nonce-S3cret'",
    .html = exhaust_html,
    .probe =
        "(()=>{const s=document.getElementById('sx'),"
        "l=document.getElementById('last');"
        "globalThis.pocSummary=[globalThis.ranS==='yes',"
        "s.getAttribute('nonce')==='',s.nonce==='S3cret',"
        "document.querySelector('[nonce^=S]')===null,"
        "l.getAttribute('nonce')==='',"
        "document.querySelector('[nonce^=z]')===null]"
        ".map(v=>v?'1':'0').join('')})()",
    .expected = "111111",
};

/* Module graphs inherit the root's nonce and parser metadata (HTML
   descendant script fetch options) but not its integrity. */
static const PageRecord module_resources[] = {
    SCRIPT("https://csp.test/root.mjs",
           "import './dep.mjs'; globalThis.root='yes';"),
    SCRIPT("https://csp.test/dep.mjs", "export const dep='yes';"),
};

static const PageCase module_nonce_case = {
    .name = "nonced module imports",
    .policy = "script-src 'nonce-M0d'",
    .html =
        "<!doctype html><head><script type=module nonce='M0d' "
        "src='https://csp.test/root.mjs'></script></head><body></body>",
    .resources = module_resources,
    .resource_count = 2,
    .probe = "globalThis.pocSummary=String(globalThis.root)",
    .expected = "yes",
};

static const PageRecord integrity_root_resources[] = {
    SCRIPT("https://csp.test/iroot.mjs",
           "globalThis.root='yes';import('./dep.mjs').then(()=>"
           "{globalThis.dep='yes'},()=>{globalThis.depBlocked='yes'});"),
    SCRIPT("https://csp.test/dep.mjs", "export const dep='yes';"),
};

static const PageCase module_integrity_case = {
    .name = "integrity-only parser module root under strict-dynamic",
    .policy = "script-src 'sha256-Xrgom04kJSihdiP8BSAUhc8YUsNGiD0Vf2OOC6J11Lo=' "
              "'strict-dynamic'",
    .html =
        "<!doctype html><head><script type=module "
        "src='https://csp.test/iroot.mjs' "
        "integrity='sha256-Xrgom04kJSihdiP8BSAUhc8YUsNGiD0Vf2OOC6J11Lo='>"
        "</script></head><body></body>",
    .resources = integrity_root_resources,
    .resource_count = 2,
    .probe = "globalThis.pocSummary=[globalThis.root,globalThis.dep,"
        "globalThis.depBlocked].map(v=>v?'1':'0').join('')",
    .expected = "101",
};

/* 'strict-dynamic' trusts script-created elements only: markup a trusted
   script hands to a parser (innerHTML, insertAdjacentHTML, document.write,
   DOMParser) gains nothing, nor does moving or cloning a blocked parser
   script, nor an event-handler attribute ('unsafe-inline' is ignored). */
static const PageRecord gadget_resources[] = {
    SCRIPT("https://cdn.test/blocked.js", "globalThis.gBlocked='yes';"),
    SCRIPT("https://cdn.test/ih.js", "globalThis.gInner='yes';"),
    SCRIPT("https://cdn.test/iah.js", "globalThis.gAdjacent='yes';"),
    SCRIPT("https://cdn.test/dw.js", "globalThis.gWrite='yes';"),
    SCRIPT("https://cdn.test/dp.js", "globalThis.gAdopt='yes';"),
    SCRIPT("https://cdn.test/imp.js", "globalThis.gImport='yes';"),
    SCRIPT("https://cdn.test/ok.js", "globalThis.gOk='yes';"),
};

static const PageCase gadget_case = {
    .name = "strict-dynamic gadgets",
    .policy = "script-src 'nonce-N0nce' 'strict-dynamic' 'unsafe-inline'",
    .html =
        "<!doctype html><head></head><body>"
        "<script id=parserBlocked src='https://cdn.test/blocked.js'></script>"
        "<script>globalThis.gBare='yes';</script><div id=box></div>"
        "<script nonce='N0nce'>"
        "var d=document.createElement('div');"
        "d.innerHTML='<script src=\"https://cdn.test/ih.js\"><\\/script>';"
        "document.body.append(d);"
        "document.body.insertAdjacentHTML('beforeend',"
        "'<script src=\"https://cdn.test/iah.js\"><\\/script>');"
        "document.write('<script src=\"https://cdn.test/dw.js\"><\\/script>');"
        "try{var p=new DOMParser().parseFromString("
        "'<script src=\"https://cdn.test/dp.js\"><\\/script>','text/html');"
        "document.body.append(document.adoptNode(p.querySelector('script')));"
        "var q=new DOMParser().parseFromString("
        "'<script src=\"https://cdn.test/imp.js\"><\\/script>','text/html');"
        "document.body.append(document.importNode(q.querySelector('script'),"
        "true));}catch(e){}"
        "var b=document.getElementById('parserBlocked'),"
        "box=document.getElementById('box');"
        "box.append(b);box.append(b.cloneNode(true));"
        "document.body.setAttribute('onclick',\"globalThis.gHandler='yes'\");"
        "document.body.click();"
        "var o=document.createElement('script');"
        "o.src='https://cdn.test/ok.js';document.body.append(o);"
        "</script></body>",
    .resources = gadget_resources,
    .resource_count = sizeof(gadget_resources) / sizeof(gadget_resources[0]),
    .probe = "globalThis.pocSummary=[globalThis.gOk,globalThis.gBlocked,"
        "globalThis.gBare,globalThis.gInner,globalThis.gAdjacent,"
        "globalThis.gWrite,globalThis.gAdopt,globalThis.gImport,"
        "globalThis.gHandler].map(v=>v?'1':'0').join('')",
    .expected = "100000000",
};

/* The integrity grant admits only bytes SRI then verifies: a data: URL or a
   response whose digest is not the listed one never runs. */
static const PageRecord integrity_resources[] = {
    SCRIPT("https://csp.test/evil.js", "globalThis.e1='yes';"),
    SCRIPT("https://csp.test/evil2.js", "globalThis.e2='yes';"),
};

#define LISTED_INLINE "sha256-FSkkVFoJiDF7R9fbPdbLE4jE9T85j7FKDVfvsQKYGIk="
static const PageCase integrity_mismatch_case = {
    .name = "integrity grant with data: and mismatched bodies",
    .policy = "script-src '" LISTED_INLINE "'",
    .html =
        "<!doctype html><head>"
        "<script>globalThis.inl='yes';</script>"
        "<script src=\"data:text/javascript,globalThis.d1='yes'\" "
        "integrity='" LISTED_INLINE "'></script>"
        "<script type=module src=\"data:text/javascript,globalThis.d2='yes'\" "
        "integrity='" LISTED_INLINE "'></script>"
        "<script src='https://csp.test/evil.js' integrity='" LISTED_INLINE
        "'></script>"
        "<script src='https://csp.test/evil2.js' integrity='" LISTED_INLINE
        "' crossorigin></script></head><body></body>",
    .resources = integrity_resources,
    .resource_count = 2,
    .probe = "globalThis.pocSummary=[globalThis.inl,globalThis.d1,"
        "globalThis.d2,globalThis.e1,globalThis.e2]"
        ".map(v=>v?'1':'0').join('')",
    .expected = "10000",
};

/* Subresource Integrity for script-inserted scripts (NW-02), with
   'strict-dynamic' admitting every one by URL so SRI alone decides: a
   matching body runs; a mismatched classic or module body, a cross-origin
   no-CORS request with integrity, and a fresh cache hit with the wrong
   integrity do not run and fire error; crossorigin makes a classic script
   a CORS request whose verified body runs. */
#define GOOD_DIGEST "sha256-+l0kaPhyoxZAQ5pIvvZMYhSGIck8E9whs9rxBf/V/VQ="
#define X_DIGEST "sha256-fHJJEyzIBDpxfkWuSQAuwJ8zrKb+eLNNhzo0Flk4SfA="
#define X2_DIGEST "sha256-4Djvmj3/KCgkHe1xiDP9BBBgf7xted6PwbI863wRNBk="
static const PageRecord dynamic_sri_resources[] = {
    SCRIPT("https://csp.test/good.js", "globalThis.g1='yes';"),
    SCRIPT("https://csp.test/bad.js", "globalThis.b1='yes';"),
    SCRIPT("https://csp.test/badm.js", "globalThis.b2='yes';"),
    SCRIPT("https://cdn.test/x.js", "globalThis.x1='yes';"),
    {.url = "https://cdn.test/x2.js", .content_type = "text/javascript",
     .body = "globalThis.x2='yes';",
     .header = "access-control-allow-origin: *"},
    {.url = "https://csp.test/cached.js", .content_type = "text/javascript",
     .body = "globalThis.c1=(globalThis.c1||0)+1;",
     .header = "cache-control: max-age=600"},
};

/* Four refusals, and the cross-origin no-CORS one never reaches the
   network. */
static bool dynamic_sri_counted(NavigationSession *navigation)
{
    FetchTraceReplayStats stats = {0};
    bool counted = navigation->page.script_result
            .dynamic_scripts_integrity_rejected == 4u
        && fetch_trace_replay_stats(&stats) && stats.request_count == 6u;
    if (!counted)
        fprintf(stderr, "dynamic SRI refusals=%zu requests=%zu\n",
                navigation->page.script_result
                    .dynamic_scripts_integrity_rejected,
                stats.request_count);
    return counted;
}

static const PageCase dynamic_sri_case = {
    .name = "SRI on script-inserted scripts",
    .policy = "script-src 'nonce-N1' 'strict-dynamic'",
    .html =
        "<!doctype html><head></head><body><script nonce='N1'>"
        "globalThis.errs=[];"
        "function add(src,integrity,type,cors){"
        "var s=document.createElement('script');s.src=src;"
        "if(integrity)s.setAttribute('integrity',integrity);"
        "if(type)s.setAttribute('type',type);"
        "if(cors)s.setAttribute('crossorigin','anonymous');"
        "s.onerror=function(){globalThis.errs.push(src)};"
        "document.head.append(s);return s;}"
        "add('https://csp.test/good.js','" GOOD_DIGEST "');"
        "add('https://csp.test/bad.js','" GOOD_DIGEST "');"
        "add('https://csp.test/badm.js','" GOOD_DIGEST "','module');"
        "add('https://cdn.test/x.js','" X_DIGEST "');"
        "add('https://cdn.test/x2.js','" X2_DIGEST "',null,true);"
        "add('https://csp.test/cached.js').onload=function(){"
        "add('https://csp.test/cached.js','" GOOD_DIGEST "');};"
        "</script></body>",
    .resources = dynamic_sri_resources,
    .resource_count = sizeof(dynamic_sri_resources)
        / sizeof(dynamic_sri_resources[0]),
    .probe = "globalThis.pocSummary=[globalThis.g1,globalThis.b1,"
        "globalThis.b2,globalThis.x1,globalThis.x2]"
        ".map(v=>v?'1':'0').join('')+':'+(globalThis.c1||0)+':'"
        "+globalThis.errs.length",
    .expected = "10001:1:4",
    .check = dynamic_sri_counted,
};

/* The CSP integrity grant admits a script-inserted script only on bytes
   SRI then verifies: a same-origin URL no host source lists runs when its
   body has the listed digest, and another URL claiming the same digest
   with different bytes does not. */
#define Y_DIGEST "sha256-TBC04toWrDLa8W6lvG8EGref/nnBt8kz+pAhCOSQNuc="
static const PageRecord dynamic_grant_resources[] = {
    SCRIPT("https://csp.test/y.js", "globalThis.y1='yes';"),
    SCRIPT("https://csp.test/w.js", "globalThis.w1='yes';"),
    SCRIPT("https://anywhere.test/z.js", "globalThis.z1='yes';"),
};

static const PageCase dynamic_grant_case = {
    .name = "CSP integrity grant on script-inserted scripts",
    .policy = "script-src 'nonce-N1' '" Y_DIGEST "'",
    .html =
        "<!doctype html><head></head><body><script nonce='N1'>"
        "globalThis.errs=0;"
        "for(const src of['https://csp.test/y.js','https://csp.test/w.js',"
        "'https://anywhere.test/z.js']){"
        "var s=document.createElement('script');s.src=src;"
        "s.setAttribute('integrity','" Y_DIGEST "');"
        "s.onerror=function(){globalThis.errs++};document.head.append(s);}"
        "</script></body>",
    .resources = dynamic_grant_resources,
    .resource_count = 3,
    .probe = "globalThis.pocSummary=[globalThis.y1,globalThis.w1,"
        "globalThis.z1].map(v=>v?'1':'0').join('')+':'+globalThis.errs",
    .expected = "100:2",
};

/* Range.createContextualFragment scripts are script-inserted: under
   'strict-dynamic' one a trusted script inserts loads without a nonce, an
   inline one still needs its nonce, and an untrusted script never gets to
   insert one at all. */
static const PageRecord fragment_resources[] = {
    SCRIPT("https://cdn.test/frag.js", "globalThis.fragExternal='yes';"),
    SCRIPT("https://cdn.test/frag2.js", "globalThis.fragUntrusted='yes';"),
};

static const PageCase fragment_case = {
    .name = "contextual fragment scripts under strict-dynamic",
    .policy = "script-src 'nonce-Fr4g' 'strict-dynamic'",
    .html =
        "<!doctype html><head></head><body>"
        "<script>document.body.append(document.createRange()"
        ".createContextualFragment('<script src=\"https://cdn.test/frag2.js\">"
        "<\\/script>'));</script>"
        "<script nonce='Fr4g'>document.body.append(document.createRange()"
        ".createContextualFragment("
        "'<script src=\"https://cdn.test/frag.js\"><\\/script>"
        "<script>globalThis.fragInline=1<\\/script>"
        "<script nonce=\"Fr4g\">globalThis.fragNonced=1<\\/script>'));"
        "</script></body>",
    .resources = fragment_resources,
    .resource_count = 2,
    .probe = "globalThis.pocSummary=[globalThis.fragExternal,"
        "globalThis.fragInline,globalThis.fragNonced,"
        "globalThis.fragUntrusted].map(v=>v?'1':'0').join('')",
    .expected = "1010",
};

/* A nonced cross-host stylesheet over the per-file byte cap is applied up
   to its last complete rule (truncated-stylesheet handling): its grant
   still admits it, and an unnonced one is still refused. The record holds
   what a capped transfer receives: the 32 KiB prefix and the quota error. */
static char oversized_css[32u * 1024u + 1u];

static const PageRecord oversized_resources[] = {
    {.url = "https://cdn.test/big.css", .content_type = "text/css",
     .body = oversized_css, .error = "response quota exceeded"},
    {.url = "https://cdn.test/other.css", .content_type = "text/css",
     .body = "#d{color:#00aa00}"},
};

static const PageCase oversized_style_case = {
    .name = "nonced stylesheet over the byte cap",
    .policy = "style-src 'nonce-B1g'",
    .html =
        "<!doctype html><head>"
        "<link rel=stylesheet nonce='B1g' href='https://cdn.test/big.css'>"
        "<link rel=stylesheet href='https://cdn.test/other.css'>"
        "</head><body><p id=a>a</p><p id=b>b</p><p id=c>c</p>"
        "<p id=d>d</p></body>",
    .resources = oversized_resources,
    .resource_count = 2,
    .check = style_colors,
};

/* ---- the persistent compiled-script tier behind SRI and CSP ---- */

/* Module records restored from the card still pass the page's admission:
   the tier sits after fetch, CSP and SRI. One cache directory across four
   browser starts: a visit with the right integrity writes the root and its
   import (the import past the module table's ceiling, so through the write
   queue); a page whose integrity names other bytes, and a page whose policy
   refuses the root, neither run the module nor read a pack, though the
   served bytes match the packs exactly; the right integrity then restores
   both modules from the card and compiles nothing. */
static char disk_dep[24576];
static const char disk_root[] =
    "import {dep} from './ddep.mjs';globalThis.root='yes';"
    "globalThis.dep=dep;";

static void base64_sha256(const char *text, char out[64])
{
    static const char alphabet[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    uint8_t digest[TILEFINCH_SHA256_DIGEST_BYTES];
    (void) tilefinch_sha256_digest((const uint8_t *) text, strlen(text),
                                   digest);
    size_t at = 0;
    for (size_t i = 0; i < sizeof(digest); i += 3) {
        uint32_t chunk = (uint32_t) digest[i] << 16;
        if (i + 1 < sizeof(digest)) chunk |= (uint32_t) digest[i + 1] << 8;
        if (i + 2 < sizeof(digest)) chunk |= digest[i + 2];
        out[at++] = alphabet[(chunk >> 18) & 63u];
        out[at++] = alphabet[(chunk >> 12) & 63u];
        out[at++] = i + 1 < sizeof(digest) ? alphabet[(chunk >> 6) & 63u]
                                           : '=';
        out[at++] = i + 2 < sizeof(digest) ? alphabet[chunk & 63u] : '=';
    }
    out[at] = '\0';
}

typedef struct {
    char summary[64];
    size_t compiles, module_hits, disk_hits, stores, queued;
    BrowserScriptDiskStats stats;
} DiskVisit;

static bool disk_visit(const char *cache, const char *policy,
                       const char *integrity, DiskVisit *visit)
{
    memset(visit, 0, sizeof(*visit));
    char html[512], header[256];
    snprintf(html, sizeof(html),
             "<!doctype html><head><script type=module "
             "src='https://csp.test/droot.mjs' integrity='sha256-%s'>"
             "</script></head><body></body>", integrity);
    snprintf(header, sizeof(header), "content-security-policy: %s", policy);
    PageRecord records[] = {
        {.url = PAGE_URL, .content_type = "text/html; charset=utf-8",
         .body = html, .header = header},
        SCRIPT("https://csp.test/droot.mjs", disk_root),
        SCRIPT("https://csp.test/ddep.mjs", disk_dep),
    };
    size_t count = sizeof(records) / sizeof(records[0]);
    char directory[128] = {0};
    bool written = write_fixture(directory, records, count);
    Budget budget;
    budget_init(&budget, 32u * MIB);
    bool lexbor = budget_install_lexbor(&budget);
    BrowserSession browser = {0};
    NavigationSession navigation = {0};
    bool browser_ready = written && lexbor
        && browser_session_init(&browser, &budget, 256u * 1024u);
    bool tier = browser_ready
        && browser_session_script_disk_configure(&browser, cache, true, 0);
    /* Room for the root's record, not the import's. */
    if (tier) browser_session_module_bytecode_set_limit(&browser, 8u * 1024u);
    bool navigation_ready = tier
        && navigation_init(&navigation, &budget, 4);
    if (navigation_ready) {
        navigation_attach_browser_session(&navigation, &browser);
        navigation_enable_scripts(&navigation, 8u * MIB, 2000);
        navigation_enable_document_scripts(
            &navigation, 16, 256u * 1024u, 64u * 1024u, 2000);
        navigation_enable_external_resources(
            &navigation, 4, 64u * 1024u, 32u * 1024u,
            1, 16u * 1024u, 16u * 1024u, 64u * 1024u, 2000);
    }
    char error[256] = {0};
    bool replaying = navigation_ready
        && fetch_trace_replay_begin_response_keyed(
               directory, error, sizeof(error));
    uint64_t generation = replaying ? navigation_begin(&navigation) : 0;
    bool loaded = replaying && navigation_load_url(
        &navigation, generation, PAGE_URL, 64u * 1024u, 2000, 480,
        NULL, NULL, true);
    for (size_t step = 0; loaded && step < 32; step++)
        (void) navigation_advance_runtime(&navigation, 1, 8);
    while (loaded && navigation_store_pending_script_bytecode(&navigation)) {}
    ScriptResult result = {0};
    bool probed = loaded && navigation.page.runtime != NULL
        && script_runtime_evaluate_diagnostic(
               navigation.page.runtime,
               "globalThis.pocSummary=String(globalThis.root)+':'+"
               "String(globalThis.dep)", "<disk-probe>", &result);
    if (probed) {
        snprintf(visit->summary, sizeof(visit->summary), "%s",
                 result.summary);
        const ScriptResult *page = &navigation.page.script_result;
        visit->compiles = page->module_compile_count;
        visit->module_hits = page->module_bytecode_cache_hits;
        visit->disk_hits = page->script_bytecode_disk_hits;
        visit->stores = page->module_bytecode_cache_stores;
        visit->queued = page->module_bytecode_cache_disk_queued;
    }
    if (replaying) fetch_trace_end();
    if (navigation_ready) navigation_destroy(&navigation);
    /* Idle work writes what the visit queued or stored. */
    for (unsigned turn = 0; tier && turn < 1000
             && browser_session_script_disk_maintenance(&browser); turn++) {
    }
    if (tier) browser_session_script_disk_stats(&browser, &visit->stats);
    if (browser_ready) browser_session_destroy(&browser);
    bool clean = budget.current == 0
        && budget_active_allocations(&budget, NULL) == 0;
    if (lexbor) clean = budget_uninstall_lexbor(&budget) && clean;
    if (written) remove_fixture(directory, count);
    if (!probed || !clean)
        fprintf(stderr, "disk visit (%s): probed=%d clean=%d error=%s\n",
                policy, probed, clean, error);
    return probed && clean;
}

/* navigation_yield_preloaded_scripts, the engine's reclaim step for a load
   in progress: a preload response the load holds for a realm it has not
   created yet (early_realm false), or has offered to the realm it is
   building (early_realm true), is freed, and its consumer fetches the
   script again instead of failing. Without the yield the consumer takes
   the preload (two requests); with it, three. */
static bool held_preload_yield_case(bool early_realm, bool yield)
{
    static char html[16384];
    int used = snprintf(
        html, sizeof(html),
        "<!doctype html><head>%s<link rel=preload as=script "
        "crossorigin=anonymous href='https://csp.test/held.js'></head><body>",
        early_realm ? "<script>globalThis.early=1;</script>" : "");
    while ((size_t) used < sizeof(html) - 256u)
        used += snprintf(html + used, sizeof(html) - (size_t) used,
                         "<p>filler paragraph</p>");
    snprintf(html + used, sizeof(html) - (size_t) used,
             "<script crossorigin=anonymous "
             "src='https://csp.test/held.js'></script></body>");
    const PageRecord records[] = {
        {.url = PAGE_URL, .content_type = "text/html; charset=utf-8",
         .body = html},
        SCRIPT("https://csp.test/held.js",
               "globalThis.held=(globalThis.held||0)+1;"),
    };
    size_t count = sizeof(records) / sizeof(records[0]);
    char directory[128] = {0}, error[256] = {0};
    bool written = write_fixture(directory, records, count);
    Budget budget;
    budget_init(&budget, 32u * MIB);
    bool lexbor = budget_install_lexbor(&budget);
    BrowserSession browser = {0};
    NavigationSession navigation = {0};
    bool browser_ready = written && lexbor
        && browser_session_init(&browser, &budget, 256u * 1024u);
    bool ready = browser_ready && navigation_init(&navigation, &budget, 4);
    if (ready) {
        navigation_attach_browser_session(&navigation, &browser);
        navigation_enable_scripts(&navigation, 8u * MIB, 2000);
        navigation_enable_document_scripts(
            &navigation, 16, 256u * 1024u, 64u * 1024u, 2000);
        navigation_enable_external_resources(
            &navigation, 4, 64u * 1024u, 32u * 1024u,
            1, 16u * 1024u, 16u * 1024u, 64u * 1024u, 2000);
        navigation_set_stream_delivery(&navigation, 512, 0, 0, 0, 0, 0);
    }
    bool replaying = ready && fetch_trace_replay_begin_response_keyed(
        directory, error, sizeof(error));
    uint64_t generation = replaying ? navigation_begin(&navigation) : 0;
    NavigationLoad *load = replaying ? navigation_load_begin_url(
        &navigation, generation, PAGE_URL, 64u * 1024u, 2000, 480,
        NULL, NULL, true) : NULL;
    NavigationLoadQuota quota = {
        .fetch = {
            .maximum_body_callbacks = 1,
            .maximum_body_bytes = 512,
            .maximum_time_us = 10000
        },
        .maximum_parser_body_bytes = 512,
        .maximum_parser_time_us = 10000
    };
    size_t freed = 0;
    for (size_t i = 0; load != NULL && i < 512; i++) {
        if (navigation_load_status(load) != NAVIGATION_LOAD_PENDING) break;
        (void) navigation_load_pump(load, &quota);
        if (yield)
            freed += navigation_yield_preloaded_scripts(load, (size_t) -1);
    }
    NavigationLoadStatus pumped = load == NULL ? NAVIGATION_LOAD_FAILED
                                               : navigation_load_status(load);
    bool finished = pumped == NAVIGATION_LOAD_READY_TO_FINISH
        && navigation_load_finish(load, NULL)
        && navigation_load_status(load) == NAVIGATION_LOAD_SUCCEEDED;
    navigation_load_destroy(load);
    ScriptResult result = {0};
    bool ran = finished && navigation.page.runtime != NULL
        && script_runtime_evaluate_diagnostic(
               navigation.page.runtime,
               "globalThis.pocSummary=String(globalThis.held)",
               "<yield-probe>", &result)
        && strcmp(result.summary, "1") == 0;
    const ScriptResult *page = &navigation.page.script_result;
    size_t requests = replayed_requests();
    bool ok = ran
        && (yield ? freed > 0 && page->parser_scripts_preload_hits == 0u
                        && requests == 3u
                  : page->parser_scripts_preload_hits == 1u
                        && requests == 2u);
    if (!ok)
        fprintf(stderr,
                "held preload yield (early=%d yield=%d): pumped=%d "
                "finished=%d held=\"%s\" freed=%zu hits=%zu requests=%zu error=\"%s\" "
                "replay=\"%s\"\n",
                early_realm, yield, (int) pumped, finished, result.summary,
                freed,
                page->parser_scripts_preload_hits, requests,
                navigation.last_error, error);
    if (replaying) fetch_trace_end();
    if (ready) navigation_destroy(&navigation);
    if (browser_ready) browser_session_destroy(&browser);
    bool clean = budget.current == 0
        && budget_active_allocations(&budget, NULL) == 0;
    if (lexbor) clean = budget_uninstall_lexbor(&budget) && clean;
    if (written) remove_fixture(directory, count);
    if (!clean)
        fprintf(stderr, "held preload yield (early=%d yield=%d) leaked\n",
                early_realm, yield);
    return ok && clean;
}

static bool held_preloads_yield(void)
{
    bool ok = true;
    for (unsigned early = 0; early < 2; early++)
        for (unsigned yield = 0; yield < 2; yield++)
            ok = held_preload_yield_case(early != 0, yield != 0) && ok;
    return ok;
}

static bool module_disk_tier_behind_sri_and_csp(void)
{
    /* Top-level code, compiled with the module: a function body would
       compile on its first call, so its bytes would stay out of the record. */
    int used = snprintf(disk_dep, sizeof(disk_dep), "var n=2,s=[];");
    for (int i = 0; used < 11000; i++)
        used += snprintf(disk_dep + used, sizeof(disk_dep) - (size_t) used,
                         "s.push(n*%d+%d);", i, i * 7);
    snprintf(disk_dep + used, sizeof(disk_dep) - (size_t) used,
             "export const dep='d'+s.length;");
    char cache[512];
    if (!script_test_make_scratch_root(cache, sizeof(cache), "csp-disk"))
        return false;
    char right[64], wrong[64];
    base64_sha256(disk_root, right);
    base64_sha256("globalThis.root='other';", wrong);
    static const char allow[] = "script-src 'self'";
    DiskVisit first = {0}, mismatch = {0}, refused = {0}, restored = {0};
    bool ok = disk_visit(cache, allow, right, &first)
        && strncmp(first.summary, "yes:d", 5) == 0
        && first.stores == 1 && first.queued == 1
        && first.stats.writes == 2;
    ok = ok && disk_visit(cache, allow, wrong, &mismatch)
        && strcmp(mismatch.summary, "undefined:undefined") == 0
        && mismatch.disk_hits == 0 && mismatch.stats.reads == 0
        && mismatch.stats.promoted == 0 && mismatch.stats.direct_reads == 0;
    ok = ok && disk_visit(cache, "script-src 'none'", right, &refused)
        && strcmp(refused.summary, "undefined:undefined") == 0
        && refused.disk_hits == 0 && refused.stats.reads == 0;
    ok = ok && disk_visit(cache, allow, right, &restored)
        && strcmp(restored.summary, first.summary) == 0
        && restored.compiles == 0 && restored.disk_hits == 2
        && restored.stats.direct_reads >= 1;
    script_test_remove_tree(cache);
    if (!ok) {
        const DiskVisit *visits[] = {&first, &mismatch, &refused, &restored};
        for (size_t i = 0; i < 4; i++)
            fprintf(stderr, "disk visit %zu: summary=%s compiles=%zu "
                    "hits=%zu stores=%zu disk-queued=%zu disk-hits=%zu "
                    "reads=%zu promoted=%zu direct=%zu writes=%zu\n", i,
                    visits[i]->summary, visits[i]->compiles,
                    visits[i]->module_hits, visits[i]->stores,
                    visits[i]->queued, visits[i]->disk_hits,
                    visits[i]->stats.reads, visits[i]->stats.promoted,
                    visits[i]->stats.direct_reads, visits[i]->stats.writes);
        fprintf(stderr, "module disk tier behind SRI and CSP failed\n");
    }
    return ok;
}

/* <meta http-equiv="Content-Security-Policy"> in the head, no header: it
   applies from where the parser inserts it. Scripts before it run (a
   deferred and an async one too, as their fetches began first); after it,
   unlisted inline and external scripts are refused, eval and inline
   handlers are off, and fetch() is refused. */
static const PageRecord meta_resources[] = {
    SCRIPT("https://cdn.test/deferred.js", "globalThis.deferred='1';"),
    SCRIPT("https://cdn.test/async.js", "globalThis.async='1';"),
    SCRIPT("https://cdn.test/ext.js", "globalThis.ext='1';"),
    SCRIPT("https://allowed.test/ok.js", "globalThis.ok='1';"),
    {.url = "https://cdn.test/data.json", .content_type = "application/json",
     .body = "{}"},
};

static const PageCase meta_case = {
    .name = "meta policy applies from its insertion",
    .policy = NULL,
    .html =
        "<!doctype html><head>"
        "<script>globalThis.before='1';globalThis.e1=String(eval('1'));"
        "</script>"
        "<script defer src='https://cdn.test/deferred.js'></script>"
        "<script async src='https://cdn.test/async.js'></script>"
        "<meta http-equiv=Content-Security-Policy content=\"script-src "
        "'nonce-M3ta' https://allowed.test; connect-src 'none'\">"
        "<script>globalThis.inline='1';</script>"
        "<script src='https://cdn.test/ext.js'></script>"
        "<script src='https://allowed.test/ok.js'></script>"
        "<script nonce='M3ta'>globalThis.nonced='1';"
        "try{eval('1');globalThis.e2='ran';}catch(e){globalThis.e2=e.name;}"
        "const d=document.createElement('div');"
        "d.setAttribute('onclick','globalThis.h=1');document.head.append(d);"
        "d.click();"
        "fetch('https://cdn.test/data.json').then(()=>globalThis.f='ok',"
        "()=>globalThis.f='refused');</script>"
        "</head><body></body>",
    .resources = meta_resources,
    .resource_count = sizeof(meta_resources) / sizeof(meta_resources[0]),
    .probe = "globalThis.pocSummary=[globalThis.before,globalThis.deferred,"
        "globalThis.async,globalThis.inline,globalThis.ext,globalThis.ok,"
        "globalThis.nonced].map(v=>v?'1':'0').join('')+','+globalThis.e1+','"
        "+globalThis.e2+','+globalThis.h+','+globalThis.f",
    .expected = "1110011,1,TypeError,undefined,refused",
};

/* A meta outside the head is not the http-equiv state: one the parser puts
   in the body and one a script appends there change nothing. */
static const PageCase meta_body_case = {
    .name = "meta policy in the body is ignored",
    .policy = NULL,
    .html =
        "<!doctype html><head></head><body>"
        "<meta http-equiv=Content-Security-Policy content=\"script-src "
        "'none'\"><script>globalThis.ran='1';"
        "const m=document.createElement('meta');"
        "m.setAttribute('http-equiv','Content-Security-Policy');"
        "m.setAttribute('content',\"script-src 'none'\");"
        "document.body.append(m);"
        "const s=document.createElement('script');"
        "s.textContent='globalThis.ran2=1';document.body.append(s);"
        "globalThis.e=String(eval('3'));</script></body>",
    .probe = "globalThis.pocSummary=[globalThis.ran,globalThis.ran2,"
        "globalThis.e].join(',')",
    .expected = "1,1,3",
};

/* A script-inserted meta in the head applies from its insertion; one in a
   detached tree does not. */
static const PageCase meta_inserted_case = {
    .name = "script-inserted meta policy",
    .policy = NULL,
    .html =
        "<!doctype html><head><script>"
        "const x=document.createElement('div');"
        "x.innerHTML=\"<meta http-equiv=Content-Security-Policy "
        "content=\\\"script-src 'none'\\\">\";"
        "globalThis.e0=String(eval('2'));"
        "const m=document.createElement('meta');"
        "m.setAttribute('http-equiv','Content-Security-Policy');"
        "m.setAttribute('content',\"script-src 'self'\");"
        "document.head.append(m);"
        "try{eval('1');globalThis.e1='ran';}catch(e){globalThis.e1=e.name;}"
        "const s=document.createElement('script');"
        "s.textContent='globalThis.after=1';document.head.append(s);"
        "const d=document.createElement('div');"
        "d.setAttribute('onclick','globalThis.h=1');document.head.append(d);"
        "d.click();</script>"
        "<script>globalThis.parsed=1;</script></head><body></body>",
    .probe = "globalThis.pocSummary=[globalThis.e0,globalThis.e1,"
        "globalThis.after,globalThis.h,globalThis.parsed].join(',')",
    .expected = "2,TypeError,,,",
};

/* A page that replaces its head and puts a meta policy in the new one gets
   the policy; one put in the replaced, detached head changes nothing. The
   parser's cached head pointer still names the old head. */
static const PageCase meta_replaced_head_case = {
    .name = "meta policy in a replacement head",
    .policy = NULL,
    .html =
        "<!doctype html><head><title>t</title></head><body><script>"
        "const old=document.querySelector('head');"
        "const h=document.createElement('head');"
        "document.documentElement.replaceChild(h,old);"
        "const stale=document.createElement('meta');"
        "stale.setAttribute('http-equiv','Content-Security-Policy');"
        "stale.setAttribute('content',\"script-src 'none'\");"
        "old.append(stale);"
        "globalThis.e0=String(eval('2'));"
        "const m=document.createElement('meta');"
        "m.setAttribute('http-equiv','Content-Security-Policy');"
        "m.setAttribute('content',\"script-src 'self'\");"
        "h.append(m);"
        "try{eval('1');globalThis.e1='ran';}catch(e){globalThis.e1=e.name;}"
        "</script><script>globalThis.parsed=1;</script></body>",
    .probe = "globalThis.pocSummary=[globalThis.e0,globalThis.e1,"
        "globalThis.parsed].join(',')",
    .expected = "2,TypeError,",
};

/* The same through documentElement.innerHTML, which detaches the parsed
   head along with everything else. */
static const PageCase meta_reparsed_head_case = {
    .name = "meta policy after documentElement.innerHTML",
    .policy = NULL,
    .html =
        "<!doctype html><head><title>t</title></head><body><script>"
        "document.documentElement.innerHTML="
        "'<head><title>u</title></head><body><p>x</p></body>';"
        "globalThis.e0=String(eval('2'));"
        "const m=document.createElement('meta');"
        "m.setAttribute('http-equiv','Content-Security-Policy');"
        "m.setAttribute('content',\"script-src 'self'\");"
        "document.querySelector('head').append(m);"
        "try{eval('1');globalThis.e1='ran';}catch(e){globalThis.e1=e.name;}"
        "</script></body>",
    .probe = "globalThis.pocSummary=[globalThis.e0,globalThis.e1].join(',')",
    .expected = "2,TypeError",
};

/* A head script removes the head while the parser still has it open. The
   parser keeps inserting into that detached head, the metas after it too
   (one through the after-head mode's head pointer): none is the document's
   head, so neither policy applies. */
static const PageCase meta_removed_head_parse_case = {
    .name = "meta policy in a head removed while parsing",
    .policy = NULL,
    .html =
        "<!doctype html><head><script>"
        "document.querySelector('head').remove();</script>"
        "<meta http-equiv=Content-Security-Policy content=\"script-src "
        "'none'\"><title>t</title></head>"
        "<meta http-equiv=Content-Security-Policy content=\"script-src "
        "'none'\"><body><script>globalThis.ran='1';</script></body>",
    .probe = "globalThis.pocSummary=[globalThis.ran,"
        "document.querySelector('head')===null].join(',')",
    .expected = "1,true",
};

/* A header policy and a meta policy are both enforced: a script runs only
   if each allows it. */
static const PageRecord combined_resources[] = {
    SCRIPT("https://cdn.test/c.js", "globalThis.cdn='1';"),
    SCRIPT("https://csp.test/self.js", "globalThis.own='1';"),
};

static const PageCase meta_combined_case = {
    .name = "header and meta policies combine",
    .policy = "script-src 'self' https://cdn.test 'unsafe-inline'",
    .html =
        "<!doctype html><head><script>globalThis.before='1';</script>"
        "<meta http-equiv=Content-Security-Policy content=\"script-src "
        "https://cdn.test 'nonce-C0mb'\">"
        "<script src='https://cdn.test/c.js'></script>"
        "<script src='/self.js'></script>"
        "<script>globalThis.inline='1';</script>"
        "<script nonce='C0mb'>globalThis.nonced='1';</script>"
        "</head><body></body>",
    .resources = combined_resources,
    .resource_count = 2,
    .probe = "globalThis.pocSummary=[globalThis.before,globalThis.cdn,"
        "globalThis.own,globalThis.inline,globalThis.nonced]"
        ".map(v=>v?'1':'0').join('')",
    .expected = "11001",
};

/* The speculative scanner stops at a meta policy: it runs ahead of the
   parser, which has not applied the policy yet, so a script after the meta
   is neither preloaded nor run. */
static const PageRecord meta_preload_resources[] = {
    SCRIPT("https://cdn.test/before.js", "globalThis.before='1';"),
    SCRIPT("https://cdn.test/after.js", "globalThis.after='1';"),
};

static bool meta_preload_stopped(NavigationSession *navigation)
{
    bool ok = navigation->preloads_discovered == 1
        && navigation->preloads_launched == 1;
    if (!ok)
        fprintf(stderr, "meta preloads discovered=%zu launched=%zu\n",
                navigation->preloads_discovered,
                navigation->preloads_launched);
    return ok;
}

static const PageCase meta_preload_case = {
    .name = "preload scan stops at a meta policy",
    .policy = NULL,
    .html =
        "<!doctype html><head>"
        "<script src='https://cdn.test/before.js'></script>"
        "<meta http-equiv=Content-Security-Policy content=\"script-src "
        "https://allowed.test\">"
        "<script src='https://cdn.test/after.js'></script>"
        "</head><body></body>",
    .resources = meta_preload_resources,
    .resource_count = 2,
    .probe = "globalThis.pocSummary=[globalThis.before,globalThis.after]"
        ".map(v=>v?'1':'0').join('')",
    .expected = "10",
    .check = meta_preload_stopped,
};

/* Inline event handlers follow a later meta policy that refuses them even
   while eval stays allowed: one compiled before the meta runs, one after
   it does not. */
static const PageCase meta_handler_case = {
    .name = "meta policy refuses later inline handlers",
    .policy = NULL,
    .html =
        "<!doctype html><head><script>"
        "const a=document.createElement('div');"
        "a.setAttribute('onclick','globalThis.h1=1');a.click();</script>"
        "<meta http-equiv=Content-Security-Policy content=\"script-src "
        "'nonce-H4nd' 'unsafe-eval'\">"
        "<script nonce='H4nd'>const b=document.createElement('div');"
        "b.setAttribute('onclick','globalThis.h2=1');b.click();"
        "globalThis.e=String(eval('5'));</script></head><body></body>",
    .probe = "globalThis.pocSummary=[globalThis.h1,globalThis.h2,"
        "globalThis.e].join(',')",
    .expected = "1,,5",
};

/* A connected inert element did not prepare a script request. Giving it an
   executable type after a meta policy must use that policy, not acquire an
   exemption merely because its src existed earlier. */
static const PageRecord meta_prepare_resources[] = {
    SCRIPT("https://cdn.test/prepared.js", "globalThis.prepared='ran';"),
    SCRIPT("https://cdn.test/blocked.js", "globalThis.finished='ran';"),
};

static const PageCase meta_inert_activation_case = {
    .name = "inert source does not acquire a prepared CSP grant",
    .html =
        "<!doctype html><head>"
        "<script id=held type=application/json src='https://cdn.test/blocked.js'></script>"
        "<script>const h=document.getElementById('held');"
        "const m=document.createElement('meta');"
        "m.httpEquiv='Content-Security-Policy';"
        "m.content=\"script-src 'self' 'unsafe-inline' 'unsafe-eval'\";"
        "document.head.append(m);h.onerror=()=>globalThis.finished='blocked';"
        "h.type='text/javascript';"
        "h.remove();document.head.append(h);</script></head><body></body>",
    .resources = meta_prepare_resources,
    .resource_count = sizeof(meta_prepare_resources) / sizeof(meta_prepare_resources[0]),
    .probe = "globalThis.pocSummary=globalThis.finished||'pending'",
    .expected = "blocked",
};

/* Preparing one URL cannot exempt a different URL, including a relative
   source reinterpreted by a later base element. */
static const PageCase meta_changed_source_case = {
    .name = "prepared CSP grant is bound to its source URL",
    .html =
        "<!doctype html><head><script defer id=held src='https://cdn.test/prepared.js'></script>"
        "<meta http-equiv=Content-Security-Policy content=\"script-src 'self' 'unsafe-inline' 'unsafe-eval'\">"
        "<script>const h=document.getElementById('held');"
        "h.onerror=()=>globalThis.finished='blocked';"
        "h.src='https://cdn.test/blocked.js';</script></head><body></body>",
    .resources = meta_prepare_resources,
    .resource_count = sizeof(meta_prepare_resources) / sizeof(meta_prepare_resources[0]),
    .probe = "globalThis.pocSummary=globalThis.finished||'pending'",
    .expected = "blocked",
};

static const PageCase meta_changed_base_case = {
    .name = "prepared CSP grant is bound to the original base resolution",
    .html =
        "<!doctype html><head><script defer id=held src='blocked.js'></script>"
        "<meta http-equiv=Content-Security-Policy content=\"script-src 'self' 'unsafe-inline' 'unsafe-eval'\">"
        "<script>document.getElementById('held').onerror=()=>globalThis.finished='blocked';"
        "const b=document.createElement('base');b.href='https://cdn.test/';"
        "document.head.append(b);</script></head><body></body>",
    .resources = meta_prepare_resources,
    .resource_count = sizeof(meta_prepare_resources) / sizeof(meta_prepare_resources[0]),
    .probe = "globalThis.pocSummary=globalThis.finished||'pending'",
    .expected = "blocked",
};

static const PageCase meta_nomodule_activation_case = {
    .name = "nomodule removal does not prepare a request before its policy",
    .html =
        "<!doctype html><head><script defer nomodule id=held src='https://cdn.test/blocked.js'></script>"
        "<meta http-equiv=Content-Security-Policy content=\"script-src 'self' 'unsafe-inline' 'unsafe-eval'\">"
        "<script>const h=document.getElementById('held');"
        "h.onerror=()=>globalThis.finished='blocked';h.removeAttribute('nomodule');"
        "</script></head><body></body>",
    .resources = meta_prepare_resources,
    .resource_count = sizeof(meta_prepare_resources) / sizeof(meta_prepare_resources[0]),
    .probe = "globalThis.pocSummary=globalThis.finished||'pending'",
    .expected = "blocked",
};

static const PageCase meta_prepared_header_case = {
    .name = "prepared meta grant never exempts an earlier header policy",
    .policy = "script-src 'self' 'unsafe-inline' 'unsafe-eval'",
    .html =
        "<!doctype html><head><script defer id=held src='https://cdn.test/blocked.js'></script>"
        "<meta http-equiv=Content-Security-Policy content=\"script-src * 'unsafe-inline' 'unsafe-eval'\">"
        "<script>document.getElementById('held').onerror=()=>globalThis.finished='blocked';"
        "</script></head><body></body>",
    .resources = meta_prepare_resources,
    .resource_count = sizeof(meta_prepare_resources) / sizeof(meta_prepare_resources[0]),
    .probe = "globalThis.pocSummary=globalThis.finished||'pending'",
    .expected = "blocked",
};

static const PageCase meta_prepared_data_case = {
    .name = "prepared data URL keeps its later meta exemption",
    .html =
        "<!doctype html><head><script defer src=\"data:text/javascript,globalThis.finished='ran'\"></script>"
        "<meta http-equiv=Content-Security-Policy content=\"script-src 'self'\">"
        "</head><body></body>",
    .probe = "globalThis.pocSummary=globalThis.finished||'pending'",
    .expected = "ran",
};

static bool meta_prepared_long_data(void)
{
    char html[4096];
    static const char prefix[] =
        "<!doctype html><head><script defer src=\"data:text/javascript,"
        "globalThis.finished='ran';/*";
    static const char suffix[] =
        "*/\"></script><meta http-equiv=Content-Security-Policy "
        "content=\"script-src 'self'\"></head><body></body>";
    size_t at = sizeof(prefix) - 1u;
    memcpy(html, prefix, at);
    memset(html + at, 'x', 3000u);
    at += 3000u;
    memcpy(html + at, suffix, sizeof(suffix));
    const PageCase page = {
        .name = "prepared data URL past the network URL bound",
        .html = html,
        .probe = "globalThis.pocSummary=globalThis.finished||'pending'",
        .expected = "ran",
    };
    return run_page_case(&page);
}

int main(void)
{
    if (!meta_prepared_long_data()) return 1;
    big_preload_fill(big_preload_a, "big_a");
    big_preload_fill(big_preload_b, "big_b");
    big_preload_page_fill();
    int used = snprintf(
        long_data_html, sizeof(long_data_html),
        "<!doctype html><head><script type=module nonce='L0ng' src='"
        "data:text/javascript,globalThis.longData=%%22yes%%22;/*");
    for (int i = 0; i < 4000; i++) long_data_html[used++] = 'x';
    snprintf(long_data_html + used, sizeof(long_data_html) - (size_t) used,
             "*/'></script></head><body></body>");
    used = snprintf(exhaust_html, sizeof(exhaust_html),
                    "<!doctype html><head></head><body>");
    for (int i = 0; i < 300; i++)
        used += snprintf(exhaust_html + used,
                         sizeof(exhaust_html) - (size_t) used,
                         "<i nonce=z%d></i>", i);
    snprintf(exhaust_html + used, sizeof(exhaust_html) - (size_t) used,
             "<b id=last nonce=zLast></b>"
             "<script nonce='S3cret' id=sx>globalThis.ranS='yes';</script>"
             "</body>");
    used = snprintf(oversized_css, sizeof(oversized_css),
                    "#a{color:#123456}#c{color:#0000aa}/*");
    while ((size_t) used < sizeof(oversized_css) - 1u)
        oversized_css[used++] = 'x';
    oversized_css[used] = '\0';
    const PageCase *cases[] = {
        &nonce_case, &hiding_case, &strict_dynamic_case, &hash_case,
        &style_case, &preload_case, &modulepreload_case, &long_data_case, &inline_sha2_case,
        &dangling_case, &clone_case, &exhaust_case, &module_nonce_case,
        &module_integrity_case, &gadget_case, &integrity_mismatch_case,
        &fragment_case, &oversized_style_case, &dynamic_sri_case,
        &dynamic_grant_case, &meta_case, &meta_body_case,
        &meta_inserted_case, &meta_replaced_head_case,
        &meta_reparsed_head_case, &meta_removed_head_parse_case,
        &meta_combined_case, &meta_preload_case,
        &meta_handler_case, &meta_inert_activation_case,
        &meta_changed_source_case,
        &meta_changed_base_case, &meta_nomodule_activation_case,
        &meta_prepared_header_case, &meta_prepared_data_case,
        &parser_preload_case, &parser_preload_integrity_case,
        &inflight_preload_case, &inflight_module_preload_case,
        &parser_module_preload_case, &import_module_preload_case,
        &integrity_module_preload_case, &long_base_import_case,
        &policy_refused_data_modules_case, &json_data_module_case,
        &policy_refused_data_modules_case, &broken_data_modules_case,
        &data_module_quota_case, &style_order_case,
        &root_import_module_preload_case, &redirected_module_preload_case,
        &meta_after_preload_case,
        &replaced_url_preload_case, &settled_module_preload_case,
        &deferred_preload_case, &cors_parser_script_case,
        &cors_dynamic_script_case, &cors_module_script_case,
        &cors_stylesheet_case, &bare_preload_case, &spelled_preload_case,
        &early_preload_case, &blocking_preload_case, &six_preload_case,
        &big_preload_case,
    };
    size_t failures = 0;
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        if (!run_page_case(cases[i])) failures++;
    }
    if (!module_disk_tier_behind_sri_and_csp()) failures++;
    if (!held_preloads_yield()) failures++;
    if (!local_referrer_sources_stripped()) failures++;
    if (failures != 0) {
        fprintf(stderr, "tilefinch-csp-page-tests: %zu failure(s)\n",
                failures);
        return 1;
    }
    puts("csp page tests passed");
    return 0;
}

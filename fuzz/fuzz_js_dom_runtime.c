/* Airlock LibFuzzer target: QuickJS + DOM + Bootstrap + Web APIs under tight
   Budget and watchdog bounds. Asserts zero Budget leaks after every input. */
#include "fuzz_airlock.h"

#include "tilefinch/budget.h"
#include "tilefinch/document.h"
#include "tilefinch/js_runtime.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern void js_wasm_release_idle_runtime(void);

int tilefinch_fuzz_js_dom_runtime_one_input(const uint8_t *data, size_t size)
{
    if (size > 8u * 1024u) size = 8u * 1024u;
    Budget budget;
    budget_init(&budget, 8u * 1024u * 1024u);
    if (!budget_install_lexbor(&budget)) abort();

    static const char prefix[] =
        "<!doctype html><html><body>"
        "<div id=a class='x y'><span id=s>hi</span><input id=i value=1></div>"
        "<template id=t><b>tpl</b></template>"
        "<script>try{\n";
    static const char suffix[] = "\n}catch(e){}</script></body></html>";

    bool raw_html_mode = size > 0 && (data[0] & 1u) != 0;
    const char *html = NULL;
    size_t html_len = 0;
    char *wrapped = NULL;

    if (raw_html_mode) {
        html = (const char *) (data + 1u);
        html_len = size - 1u;
    } else {
        size_t body_len = size > 0 ? size - 1u : 0;
        const uint8_t *body = size > 0 ? data + 1u : data;
        size_t total = (sizeof(prefix) - 1u) + body_len + (sizeof(suffix) - 1u);
        wrapped = budget_malloc(&budget, total + 1u);
        if (wrapped != NULL) {
            size_t pos = 0;
            memcpy(wrapped + pos, prefix, sizeof(prefix) - 1u);
            pos += sizeof(prefix) - 1u;
            for (size_t i = 0; i < body_len; i++) {
                uint8_t c = body[i];
                wrapped[pos++] = (c == '\0') ? ' ' : (char) c;
            }
            memcpy(wrapped + pos, suffix, sizeof(suffix) - 1u);
            pos += sizeof(suffix) - 1u;
            wrapped[pos] = '\0';
            html = wrapped;
            html_len = pos;
        }
    }

    if (html != NULL) {
        PocDocument doc = {0};
        if (document_parse(&doc, &budget, html, html_len, 64)) {
            ScriptResult result = {0};
            (void) scripts_run_document_at(&doc, &budget, 2u * 1024u * 1024u,
                                           80u, "https://js-fuzz.test/",
                                           &result);
        }
        document_destroy(&doc);
    }
    budget_free(&budget, wrapped);
    js_wasm_release_idle_runtime();

    if (!budget_uninstall_lexbor(&budget) || budget.current != 0) {
        fprintf(stderr, "fuzz_js_dom_runtime leak: budget.current=%zu\n",
                budget.current);
        abort();
    }
    return 0;
}

#ifndef TILEFINCH_FUZZ_COMBINED_SMOKE
int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    return tilefinch_fuzz_js_dom_runtime_one_input(data, size);
}
#endif

/* Airlock LibFuzzer target: WebAssembly binary validation, compilation,
   reflection, stub-import instantiation, export invocation, and linear memory
   growth + budget teardown via QuickJS + WAMR. Asserts zero Budget leaks. */
#include "fuzz_airlock.h"

#include "tilefinch/budget.h"
#include "tilefinch/document.h"
#include "tilefinch/js_runtime.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern void js_wasm_release_idle_runtime(void);

int tilefinch_fuzz_wasm_module_one_input(const uint8_t *data, size_t size)
{
    if (size > 16u * 1024u) size = 16u * 1024u;
    Budget budget;
    budget_init(&budget, 12u * 1024u * 1024u);
    if (!budget_install_lexbor(&budget)) abort();

    static const char prefix[] =
        "<!doctype html><html><body><script>"
        "const hex='";
    static const char suffix[] =
        "';"
        "const bytes=new Uint8Array(hex.length>>1);"
        "for(let i=0;i<bytes.length;i++)bytes[i]=parseInt(hex.slice(i*2,i*2+2),16);"
        "try{"
        "WebAssembly.validate(bytes);"
        "const mod=new WebAssembly.Module(bytes);"
        "const imps=WebAssembly.Module.imports(mod);"
        "const exps=WebAssembly.Module.exports(mod);"
        "const env={};"
        "for(const d of imps){"
        "const ns=env[d.module]||(env[d.module]={});"
        "if(d.kind==='function')ns[d.name]=()=>0;"
        "else if(d.kind==='memory')ns[d.name]=new WebAssembly.Memory({initial:1,maximum:4});"
        "else if(d.kind==='global')ns[d.name]=0;"
        "}"
        "const inst=new WebAssembly.Instance(mod,env);"
        "let called=0;"
        "for(const e of exps){"
        "const v=inst.exports[e.name];"
        "if(e.kind==='function'&&typeof v==='function'&&called<4){"
        "called++;try{v(0,0);}catch(_){}"
        "}else if(e.kind==='memory'&&v instanceof WebAssembly.Memory){"
        "try{v.grow(1);}catch(_){}"
        "}"
        "}"
        "}catch(_){}"
        "</script></body></html>";

    size_t hex_len = size * 2u;
    size_t total = (sizeof(prefix) - 1u) + hex_len + (sizeof(suffix) - 1u);
    char *html = budget_malloc(&budget, total + 1u);
    if (html != NULL) {
        static const char digits[] = "0123456789abcdef";
        size_t pos = 0;
        memcpy(html + pos, prefix, sizeof(prefix) - 1u);
        pos += sizeof(prefix) - 1u;
        for (size_t i = 0; i < size; i++) {
            html[pos++] = digits[(data[i] >> 4) & 0xfu];
            html[pos++] = digits[data[i] & 0xfu];
        }
        memcpy(html + pos, suffix, sizeof(suffix) - 1u);
        pos += sizeof(suffix) - 1u;
        html[pos] = '\0';

        PocDocument doc = {0};
        if (document_parse(&doc, &budget, html, pos, 32)) {
            ScriptResult result = {0};
            (void) scripts_run_document_at(&doc, &budget, 4u * 1024u * 1024u,
                                           80u, "https://wasm-fuzz.test/",
                                           &result);
        }
        document_destroy(&doc);
        budget_free(&budget, html);
    }
    js_wasm_release_idle_runtime();

    if (!budget_uninstall_lexbor(&budget) || budget.current != 0) {
        fprintf(stderr, "fuzz_wasm_module leak: budget.current=%zu\n",
                budget.current);
        abort();
    }
    return 0;
}

#ifndef TILEFINCH_FUZZ_COMBINED_SMOKE
int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    return tilefinch_fuzz_wasm_module_one_input(data, size);
}
#endif

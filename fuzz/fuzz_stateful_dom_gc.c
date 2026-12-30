/* Airlock LibFuzzer target: Stateful DOM + CSS + Layout + GC + Re-entry
   mutation fuzzer. Interprets fuzz bytes as a sequence of DOM/style/event/
   layout/render/GC operations against a live QuickJS runtime + PocDocument
   to flush out UAFs, stale handles, and re-entrancy crashes. Asserts zero
   Budget leaks after every input. */
#include "fuzz_airlock.h"

#include "tilefinch/budget.h"
#include "tilefinch/document.h"
#include "tilefinch/js_runtime.h"
#include "tilefinch/layout.h"
#include "tilefinch/render.h"
#include "tilefinch/style.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern void js_wasm_release_idle_runtime(void);

static void append_str(char *buf, size_t cap, size_t *pos, const char *s)
{
    if (*pos + 1u >= cap) return;
    size_t len = strlen(s);
    if (len >= cap - *pos) len = cap - *pos - 1u;
    memcpy(buf + *pos, s, len);
    *pos += len;
    buf[*pos] = '\0';
}

int tilefinch_fuzz_stateful_dom_gc_one_input(const uint8_t *data, size_t size)
{
    if (size == 0) return 0;
    if (size > 256u) size = 256u;

    Budget budget;
    budget_init(&budget, 12u * 1024u * 1024u);
    if (!budget_install_lexbor(&budget)) abort();

    static const char base_html[] =
        "<!doctype html><html><head><style>"
        ":root{--a:10px}.c0{display:flex;gap:4px}.c1{display:grid;"
        "grid-template-columns:1fr 1fr}.c2{position:relative;overflow:auto;"
        "max-height:32px}.c3{transform:translateX(2px);opacity:.8}"
        "</style></head><body>"
        "<div id='n0' class='c0'><span id='n1'>a</span><p id='n2'>b</p>"
        "<input id='n3' value='v'></div>"
        "<template id='tpl'><b>t</b></template>"
        "</body></html>";

    PocDocument doc = {0};
    if (!document_parse(&doc, &budget, base_html, sizeof(base_html) - 1u, 64)) {
        document_destroy(&doc);
        if (!budget_uninstall_lexbor(&budget) || budget.current != 0) abort();
        return 0;
    }

    ScriptResult result = {0};
    ScriptRuntime *runtime = script_runtime_create_deferred(
        &doc, &budget, 4u * 1024u * 1024u, 200u,
        "https://stateful-fuzz.test/", NULL, &result);
    if (runtime != NULL) {
        static const char setup_js[] =
            "var pool = [document.getElementById('n0'),"
            "document.getElementById('n1'),document.getElementById('n2'),"
            "document.getElementById('n3')];"
            "var tags = ['div','span','p','input','section','table','svg','canvas'];"
            "var props = ['display','color','width','margin','opacity','--a'];"
            "var vals = ['block','flex','none','grid','12px','calc(var(--a) + 4px)','red','0.5'];"
            "function pick(i){ return pool[i % pool.length] || document.body; }";
        (void) script_runtime_evaluate_diagnostic(
            runtime, setup_js, "<setup>", &result);

        /* Translate fuzz bytes into up to 36 interleaved DOM/CSS/event/layout
           mutations, triggering synchronous style/layout reads and C-side
           rebuilds between JS steps. */
        size_t max_ops = size / 2u;
        if (max_ops > 36u) max_ops = 36u;
        char stmt[384];
        for (size_t i = 0; i < max_ops; i++) {
            uint8_t op = data[i * 2u] & 15u;
            uint8_t a = data[i * 2u + 1u];
            unsigned dst = a & 7u;
            unsigned src = (a >> 3) & 7u;
            unsigned aux = (a >> 6) & 3u;
            size_t pos = 0;
            stmt[0] = '\0';
            append_str(stmt, sizeof(stmt), &pos, "try{");
            char frag[256];
            switch (op) {
                case 0:
                    snprintf(frag, sizeof(frag),
                             "var e=document.createElement(tags[%u]);"
                             "e.className='c%u';e.textContent='x%u';"
                             "pick(%u).appendChild(e);if(pool.length<12)pool.push(e);",
                             src, aux, a, dst);
                    break;
                case 1:
                    snprintf(frag, sizeof(frag),
                             "var e=pick(%u);if(e&&e!==document.body)e.remove();",
                             dst);
                    break;
                case 2:
                    snprintf(frag, sizeof(frag),
                             "pick(%u).innerHTML='<div class=\"c%u\"><span>%u</span></div>';",
                             dst, aux, a);
                    break;
                case 3:
                    snprintf(frag, sizeof(frag),
                             "pick(%u).style.setProperty(props[%u%%6],vals[%u]);",
                             dst, src, a & 7u);
                    break;
                case 4:
                    snprintf(frag, sizeof(frag),
                             "var cs=getComputedStyle(pick(%u));void cs.display;void cs.width;"
                             "void pick(%u).getBoundingClientRect();",
                             dst, src);
                    break;
                case 5:
                    snprintf(frag, sizeof(frag),
                             "var t=pick(%u);t.addEventListener('tf',function(){"
                             "if(t.firstChild)t.firstChild.remove();"
                             "t.setAttribute('data-r','%u');});"
                             "t.dispatchEvent(new CustomEvent('tf',{bubbles:true}));",
                             dst, a);
                    break;
                case 6:
                    snprintf(frag, sizeof(frag),
                             "pick(%u).replaceChildren(document.createElement(tags[%u]));",
                             dst, src);
                    break;
                case 7:
                    snprintf(frag, sizeof(frag),
                             "var p=pick(%u),c=pick(%u);if(p&&c&&p!==c&&!c.contains(p))"
                             "p.insertBefore(c,p.firstChild);",
                             dst, src);
                    break;
                case 8:
                    snprintf(frag, sizeof(frag),
                             "pick(%u).setAttribute('class','c%u c%u');"
                             "pick(%u).removeAttribute('data-r');",
                             dst, aux, src & 3u, src);
                    break;
                case 9:
                    snprintf(frag, sizeof(frag),
                             "var s=document.createElement('style');"
                             "s.textContent='.c%u{width:%upx;display:%s}';"
                             "document.head.appendChild(s);",
                             aux, (unsigned) (a & 63u), (a & 1u) ? "flex" : "grid");
                    break;
                case 10:
                    snprintf(frag, sizeof(frag),
                             "var c=document.createElement('canvas');"
                             "c.width=8;c.height=8;var g=c.getContext('2d');"
                             "if(g){g.fillRect(0,0,4,4);}pick(%u).appendChild(c);",
                             dst);
                    break;
                case 11:
                    snprintf(frag, sizeof(frag),
                             "Promise.resolve(%u).then(function(v){"
                             "pick(%u).textContent=String(v);});",
                             a, dst);
                    break;
                case 12:
                    snprintf(frag, sizeof(frag),
                             "var r=pick(%u);if(r&&r.attachShadow){"
                             "var sr=r.attachShadow({mode:'open'});"
                             "sr.innerHTML='<slot></slot><i>s%u</i>';}",
                             dst, a);
                    break;
                case 13:
                    snprintf(frag, sizeof(frag),
                             "var k=[];for(var j=0;j<64;j++)k.push({s:'x'.repeat(32)});"
                             "k=null;pool=pool.slice(0,8);");
                    break;
                default:
                    snprintf(frag, sizeof(frag),
                             "void document.querySelectorAll('.c%u,div,span').length;",
                             aux);
                    break;
            }
            append_str(stmt, sizeof(stmt), &pos, frag);
            append_str(stmt, sizeof(stmt), &pos, "}catch(e){}");
            (void) script_runtime_evaluate_diagnostic(
                runtime, stmt, "<op>", &result);
            if ((op & 3u) == 3u) {
                (void) script_runtime_advance(runtime, 5u, 16u, &result);
            }
            /* Periodically run a real stylesheet + layout + 32x32 render pass
               while the JS runtime holds live DOM wrappers! */
            if (op == 14u || op == 15u) {
                Stylesheet sheet = {0};
                if (stylesheet_build(&sheet, &budget, &doc, 240)) {
                    LayoutDocument layout = {0};
                    if (layout_build(&layout, &budget, &doc, &sheet, NULL, NULL, 240)) {
                        uint16_t px[32 * 32];
                        memset(px, 0, sizeof(px));
                        TileCache cache = {0};
                        if (tile_cache_init(&cache, &budget, &layout, 2)
                            && tile_cache_set_frame(&cache, px, 32u * 32u)) {
                            (void) tile_cache_render_frame(&cache, 0, 32, 32, NULL);
                        }
                        tile_cache_destroy(&cache);
                    }
                    layout_destroy(&layout);
                }
                stylesheet_destroy(&sheet);
            }
        }
        (void) script_runtime_advance(runtime, 10u, 32u, &result);
        script_runtime_destroy(runtime);
    }

    document_destroy(&doc);
    js_wasm_release_idle_runtime();

    if (!budget_uninstall_lexbor(&budget) || budget.current != 0) {
        fprintf(stderr, "fuzz_stateful_dom_gc leak: budget.current=%zu\n",
                budget.current);
        abort();
    }
    return 0;
}

#ifndef TILEFINCH_FUZZ_COMBINED_SMOKE
int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    return tilefinch_fuzz_stateful_dom_gc_one_input(data, size);
}
#endif

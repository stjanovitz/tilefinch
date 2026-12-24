/* Author CSS checked against Chromium's own answers: column and grid sizing,
   stretched and bottom-anchored boxes, shorthands, `all` and `@scope`. Add a
   row to tests/suites/author_css_cases.inc rather than a test here. */
#include "tilefinch/budget.h"
#include "tilefinch/js_runtime.h"
#include "tilefinch/navigation.h"

#include <stdio.h>
#include <string.h>

#define MIB (1024u * 1024u)

typedef struct {
    const char *name, *source, *expected;
} AuthorCase;

#include "suites/author_css_cases.inc"

static Budget budget;
static NavigationSession navigation;

static const char page_html[] =
    "<!doctype html><html><head><meta name=viewport content=\"width=device-"
    "width\"><style>body{margin:0;font:16px/20px sans-serif}.k b,.k i,.k u{"
    "display:block}.k b::before,.k i::before{content:\"\";display:block;"
    "height:20px}.k i::before{height:60px}</style></head><body>"
    "<div id=stage></div>";

/* `rows` lists an element's boxes; H, W, P and rect serve the scripts. */
static const char helpers[] =
    "globalThis.S=document.getElementById('stage');"
    "globalThis.rows=h=>{S.innerHTML='<div style=\"width:300px\">'+h+"
    "'</div>';return [...S.firstElementChild.querySelectorAll('*')].map(e=>{"
    "const r=e.getBoundingClientRect();return Math.round(r.top)+' '+"
    "Math.round(r.height)}).join('|')};"
    "globalThis.H=h=>{S.innerHTML=h;return S.firstElementChild};"
    "globalThis.rect=e=>{const r=e.getBoundingClientRect();return [r.left,"
    "r.top,r.width,r.height].map(v=>Math.round(v)).join(' ')};"
    "globalThis.st=t=>{const s=document.createElement('style');"
    "s.textContent=t;document.head.append(s);return s};"
    "globalThis.W=(t,h,f)=>{const s=st(t),d=H('<div style=\"width:300px\">'+"
    "h+'</div>');try{return f?f(d):[...d.querySelectorAll('*')].map(rect)"
    ".join('|')}finally{s.remove()}};"
    "globalThis.P=(e,...p)=>{const c=getComputedStyle(e);"
    "return p.map(x=>c.getPropertyValue(x)).join(' ; ')};";

static bool evaluate(const char *script)
{
    return script_runtime_evaluate_diagnostic(
        navigation.page.runtime, script, "<author-css>",
        &navigation.page.script_result);
}

static size_t run(const AuthorCase *cases, size_t count, const char *open,
                  const char *close)
{
    static char script[8192];
    size_t failed = 0;
    for (size_t i = 0; i < count; i++) {
        int length = snprintf(script, sizeof(script),
            "globalThis.pocSummary=String(%s%s%s);S.innerHTML=''", open,
            cases[i].source, close);
        const char *actual = navigation.page.script_result.summary;
        if (length > 0 && (size_t) length < sizeof(script)
            && evaluate(script) && strcmp(actual, cases[i].expected) == 0)
            continue;
        fprintf(stderr, "%s\n  expected %s\n  actual   %s %s\n",
                cases[i].name, cases[i].expected, actual,
                navigation.page.script_result.error);
        failed++;
    }
    return failed;
}

int main(void)
{
    budget_init(&budget, 32u * MIB);
    if (!budget_install_lexbor(&budget)
        || !navigation_init(&navigation, &budget, 2)) return 1;
    navigation_enable_scripts(&navigation, 4u * MIB, 1000);
    bool ready = navigation_commit_html(
            &navigation, navigation_begin(&navigation),
            "https://author-css.test/", page_html, sizeof(page_html) - 1u,
            480, NULL, NULL, true)
        && navigation_complete_layout_sync(&navigation)
        && evaluate(helpers);
    size_t failed = ready
        ? run(layout_cases, sizeof(layout_cases) / sizeof(layout_cases[0]),
              "rows(String.raw`", "`)")
          + run(script_cases, sizeof(script_cases) / sizeof(script_cases[0]),
                "(", ")()")
        : 1u;
    navigation_destroy(&navigation);
    bool clean = budget.current == 0 && budget_uninstall_lexbor(&budget);
    printf("author-css-tests status=%s failed=%zu\n",
           failed == 0 && clean ? "PASS" : "FAIL", failed);
    return failed != 0 || !clean;
}

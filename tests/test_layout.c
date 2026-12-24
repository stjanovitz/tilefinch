/* Layout suite: responsive CSS, layout algorithms, painting, and
   fonts.  Split out of test_tilefinch.c so layout tests live beside the
   layout translation units they exercise. */

#include "tilefinch_test_common.h"
#include "tilefinch/text_bidi.h"
#include "../src/layout_internal.h"
#undef budget_malloc
#undef budget_calloc
#undef budget_realloc
#include "../src/style_internal.h"
#include "../src/tilefinch_test_faults.h"

typedef enum {
    DEEP_LAYOUT_BLOCK,
    DEEP_LAYOUT_INLINE,
    DEEP_LAYOUT_FLEX_INTRINSIC
} DeepLayoutMode;

static const char responsive_page[] =
    "<!doctype html><title>Responsive</title><style>"
    ":root{--card-gap:12px;--ink:#123456;--important-edge:6px}"
    ".cards{display:flex;display:-ms-flexbox;gap:var(--card-gap,4px);color:var(--ink,#000);padding:2px;align-items:center;justify-content:center;min-height:50px;word-spacing:1px}"
    ".card,.alternate{display:block;background:#eeeeee;margin:2px}"
    ".alternate{position:relative;left:3px;top:-2px}"
    ".card{flex:1 1 40%;border-bottom:2px solid #010203}"
    ".cards .card.alternate{color:#abcdef}"
    ".cards:has(.alternate:not(.missing)){border-top:3px solid #0a0b0c}"
    ".wrong .card.alternate{display:none}"
    ".cards > article.card{padding-left:9px}"
    ".cards .alternate span{visibility:hidden}"
    ".cards .card em{position:absolute}"
    "#pixel{display:block;width:4px;height:2px;object-fit:cover}"
    ".empty-slot:empty{display:none}"
    ".card:not(.alternate){margin-top:11px}"
    ".card:is(.alternate,.missing){margin-bottom:13px}"
    ".icon{display:inline-block;width:20px;height:20px;min-width:18px;flex:none;margin:0 auto;mask-image:url(https://example.com/icon.svg)}"
    ".icon::after{content:\"\";position:absolute;right:0;top:0;width:4px;height:4px;background:#00ff00;mask-image:url(https://example.com/badge.svg)}"
    "ul{list-style:none}ol{margin-left:20px}"
    ".card::before{display:none}"
    ".cards::after{content:\"\";position:absolute;left:3px;right:4px;bottom:2px;height:1px;background:#ff0000}"
    ".sticky{position:sticky;top:12px;background:#445566}"
    ".fixed{position:fixed;top:20px;width:40px;height:20px;background:#778899}"
    ".rounded{width:30px;height:20px;background:#112233;border-radius:8px}"
    ".tail{height:400px}"
    ".matrix tbody{display:block}.matrix tr{display:table-row}"
    ".matrix th,.matrix td{display:table-cell}"
    ".centered{width:200px;text-align:center}"
    ".nowrap{width:40px;white-space:nowrap}"
    ".grid{display:grid;grid-template-columns:repeat(2,1fr);"
    "gap:6px 10px;width:200px}"
    ".grid>div{display:block;height:20px}"
    ".fluid{display:block;width:clamp(100px,50vw,300px);"
    "height:min(40px,10vh);margin-left:calc(10px + 5px);"
    "font-size:clamp(12px,3vw,20px)}"
    ".spaced{display:flex;width:200px;justify-content:space-between}"
    ".spaced>span{display:block;width:20px}"
    ".wrap-grow{display:flex;flex-wrap:wrap;width:100px;column-gap:4px;row-gap:7px}"
    ".wrap-grow>span{display:block;flex:1 1 40px;height:10px}"
    ".wrap-space{display:flex;flex-wrap:wrap;width:100px;column-gap:4px;row-gap:9px;justify-content:space-between}"
    ".wrap-space>span{display:block;flex:0 0 40px;height:10px}"
    ".explicit-grow{display:flex;width:100px}"
    ".explicit-grow>span{display:block;width:20px;height:10px;flex-grow:1}"
    ".explicit-grow>#explicit-grow-b{flex-grow:3}"
    ".flex-table-cells{display:flex;width:200px}"
    ".flex-table-cells>span{display:table-cell;flex:1 0;height:10px}"
    ".weighted-shrink{display:flex;width:120px}"
    ".weighted-shrink>span{display:block;width:60px;height:10px;"
    "flex-shrink:1;min-width:0}"
    ".weighted-shrink>#shrink-a{flex-shrink:0}"
    ".weighted-shrink>#shrink-c{flex-shrink:2}"
    ".anywhere-wrap{display:block;width:40px;overflow-wrap:anywhere}"
    ".break-all-wrap{display:block;width:40px;word-break:break-all}"
    ".content-box-flex,.border-box-flex{display:flex;width:80px}"
    ".content-box-flex>span{display:block;flex:0 0 auto;width:20px;padding:0 5px;border-left:2px solid #111;border-right:2px solid #111;margin:0 3px}"
    ".border-box-flex>span{display:block;flex:0 0 auto;box-sizing:border-box;width:30px;padding:0 5px;border-left:2px solid #111;border-right:2px solid #111;margin:0 5px}"
    ".column-align{display:flex;flex-direction:column;width:100px;gap:7px;align-items:center}"
    ".column-align>span{display:block;width:20px;height:10px}"
    ".column-end{display:flex;flex-direction:column;width:100px;align-items:end}"
    ".column-end>span{display:block;width:20px;height:10px;margin-right:3px}"
    ".column-between{display:flex;flex-direction:column;width:40px;height:100px;justify-content:space-between}"
    ".column-between>span{display:block;height:10px}"
    ".column-center{display:flex;flex-direction:column;width:40px;height:100px;justify-content:center}"
    ".column-center>span{display:block;height:10px}"
    ".tracking{letter-spacing:3px}"
    ".grid-remainder{display:grid;grid-template-columns:repeat(3,1fr);gap:2px;width:101px}"
    /* Isolate pixel remainder allocation from the words' automatic minimums. */
    ".grid-remainder>span{display:block;height:5px;min-width:0}"
    ".ratio{display:block;width:160px;aspect-ratio:16 / 9;background:center/cover no-repeat #202020 url(https://example.com/background.png)}"
    ".explicit-background{display:block;width:120px;height:60px;"
    "background-image:url(https://example.com/logo.png);"
    "background-size:82px 20px;background-position:50%;"
    "text-indent:-9999px}"
    ".pseudo-background{display:block;width:120px}"
    ".pseudo-background::before{content:\"\";display:block;width:100%;"
    "padding-top:40px;background-color:#123abc;"
    "background-image:url(https://example.com/crest.svg);"
    "background-size:30px 20px;background-position:50% 0%}"
    ".sibling-a + .sibling-b{color:#314159}"
    ".sibling-a ~ .sibling-c{background:#271828}"
    ".nth-list>li:nth-child(2n+1){color:#102938}"
    ".nth-list>li:nth-of-type(even){background:#475869}"
    ".nth-list>li:first-of-type{border-left:1px solid #556677}"
    ".nth-list>li:last-of-type{border-right:2px solid #556677}"
    ".nth-list>li:nth-last-child(2){border-top:3px solid #556677}"
    "#only-wrap>b:only-child,#mixed>span:only-of-type{border-bottom:4px solid #765432}"
    "button:disabled{opacity:.25}button:enabled{background:#135724}"
    "input:checked{border-left:2px solid #abcdef}"
    "input:required{border-bottom:3px solid #abcdef}"
    "input:optional{border-top:1px solid #abcdef}"
    "a:any-link{border-right:2px solid #abcdef}"
    "#focus-probe:focus{color:#2468ac}#focus-probe:focus-visible{border-left:3px solid #13579b}"
    "#focus-host:focus-within{background:#abcdef}"
    ".variable-scope{--accent:#224466;--base-edge:5px;--edge:var(--base-edge)}"
    ".variable-scope .variable-child{color:var(--accent);border-left:var(--edge) solid var(--accent);padding-left:calc(var(--edge) + 2px)}"
    ".fallback-variable{color:var(--missing,#112244)}"
    ".logical-box{position:absolute;margin-inline:auto 6px;padding-block:3px 4px;inset-inline:7px 9px;inset-block:11px 13px;border-inline:2px solid #456789;border-block-start:3px solid #456789;border-block-end-width:4px;border-block-end-style:solid}"
    ".important{color:#111111 ! important;background:#111111 !/**/IMPORTANT;padding-left:var(--important-edge)!important;padding-left:1px}"
    "#important{color:#999999;background:#999999}"
    "#specificity{color:#111111}"
    ":where(#specificity).specificity{color:#222222}"
    ".specificity:is(#specificity,.other){background:#333333}"
    "#specificity{background:#444444}"
    ".specificity:not(.missing){border-left:2px solid #123456}"
    ".specificity{border-left:1px solid #654321}"
    "#specificity-heavy{color:#123456}"
    ".a.a.a.a.a.a.a.a.a.a.a{color:#654321}"
    "@layer reset,components;"
    "@layer reset{#layered{color:#111111!important;background:#111111;--layer-color:#111111}#var-layered{--priority-color:#110000!important}}"
    "@layer components{.layered{color:#222222!important;background:#222222;--layer-color:#222222}#var-layered{--priority-color:#220000!important}}"
    "#layered{color:#333333!important;background:#333333;--layer-color:#334455;border-left:3px solid var(--layer-color)}"
    "#var-layered{--priority-color:#330000!important;color:var(--priority-color)}"
    "#var-inline{--inline-color:#111100!important;color:var(--inline-color)}"
    "#var-user,#var-user-important{--user-color:#111111!important;color:var(--user-color)}"
    ".modern-rgb{color:rgb(10 20 30 / 100%)}"
    ".modern-hsl{color:hsl(120deg 100% 25%)}"
    ".modern-oklch{color:oklch(63.7% 0.237 25.331)}"
    ".alpha-zero{background-color:rgb(1 2 3 / 0%)}"
    ".hex-alpha{color:#abcd}"
    ".partial-alpha{display:block;color:rgb(255 0 0 / 50%);background:rgb(0 0 255 / 25%);border-left:4px solid rgb(4 250 128 / 75%)}"
    ".generated{display:block}.generated::before{content:\"Ask \\41 nything \\2713\";color:#214365;background:#edf1f5;padding:2px}"
    ".attr-generated{display:block}.attr-generated::after{content:attr(data-label);color:#365214}"
    "[data-route^=chat][data-route$=end][data-route*=middle][lang|=en]{border-right:4px solid #246813}"
    "@supports (display:grid){.grid{background:#112244}}"
    "@supports (display:subgrid){.grid{display:none}}"
    "@supports not (display:subgrid){.grid{border-left:2px solid #334455}}"
    "@media (orientation:landscape) and (hover:none) and (pointer:coarse)"
    "{.grid{opacity:.5}}"
    "@media (orientation:portrait){.grid{display:none}}"
    "@media (max-width:600px){.cards{padding:1rem}}"
    "@media (min-width:700px){.cards{display:none}}"
    "@media (prefers-color-scheme: dark){:root{--ink:#000000}}"
    ".reduced-motion{opacity:0}"
    "@media (prefers-reduced-motion:reduce){.reduced-motion{opacity:1}}"
    "@media (prefers-reduced-motion:no-preference){.reduced-motion{display:none}}"
    "</style><body><main id=cards class=cards>"
    "<article id=left class=card>LEFT <span id=icon class=icon></span><em>OFFFLOW</em></article>"
    "<article id=right class='card alternate'>RIGHT <picture><source "
    "srcset='small.png 320w, large.png 640w'><img id=pixel width=2 "
    "height=2 alt=P></picture> <span>HIDDEN</span></article>"
    "</main><div id=sticky class=sticky>STICKY</div>"
    "<div id=fixed class=fixed>FIXED</div><div id=rounded class=rounded></div><div class=tail>TAIL</div>"
    "<p><span>ADJ</span><b>ACENT</b> BASE<sup>2</sup></p>"
    "<table class=matrix><tbody><tr><th>KEY</th><td>VALUE</td></tr></tbody></table>"
    "<ul><li id=nobullet>NOBULLET</li></ul>"
    "<ol><li>ORDEREDONE</li><li>ORDEREDTWO</li></ol>"
    "<p data-placeholder='TYPE HERE'><br></p>"
    "<div id=centered class=centered>CENTERED</div>"
    "<div id=nowrap class=nowrap>FIRST SECOND</div>"
    "<div id=grid class=grid><div id=grid-a>GRID-A</div>"
    "<div id=grid-b>GRID-B</div><div id=grid-c>GRID-C</div></div>"
    "<div id=fluid class=fluid>FLUID</div>"
    "<div id=reduced-motion class=reduced-motion>REDUCED</div>"
    "<div id=spaced class=spaced><span id=space-a>SPACE-A</span>"
    "<span id=space-b>SPACE-B</span></div>"
    "<div id=wrap-grow class=wrap-grow><span id=grow-a>GA</span>"
    "<span id=grow-b>GB</span><span id=grow-c>GC</span></div>"
    "<div id=wrap-space class=wrap-space><span id=justify-a>JA</span>"
    "<span id=justify-b>JB</span><span id=justify-c>JC</span></div>"
    "<div class=explicit-grow><span id=explicit-grow-a>EA</span>"
    "<span id=explicit-grow-b>EB</span></div>"
    "<div class=flex-table-cells><span id=flex-table-cell-a>FTA</span>"
    "<span id=flex-table-cell-b>FTB</span></div>"
    "<div class=weighted-shrink><span id=shrink-a>SA</span>"
    "<span id=shrink-b>SB</span><span id=shrink-c>SC</span></div>"
    "<div id=anywhere-wrap class=anywhere-wrap><span>WWWWWWWWWWWWWW</span></div>"
    "<div id=break-all-wrap class=break-all-wrap><span>QQQQQQQQQQQQQQ</span></div>"
    "<div class=content-box-flex><span id=content-box-a>CA</span>"
    "<span id=content-box-b>CB</span></div>"
    "<div class=border-box-flex><span id=border-box-a>BA</span>"
    "<span id=border-box-b>BB</span></div>"
    "<div id=column-align class=column-align><span id=column-a>COA</span>"
    "<span id=column-b>COB</span></div>"
    "<div id=column-end class=column-end><span id=column-end-item>COE</span></div>"
    "<div id=column-between class=column-between><span id=column-between-a>CBA</span>"
    "<span id=column-between-b>CBB</span></div>"
    "<div id=column-center class=column-center><span id=column-center-item>"
    "<a id=column-center-link href=/center>CCI</a></span></div>"
    "<div class=tracking><span id=tracking-child>ZZZZZ</span></div>"
    "<div>ZZZZZ</div>"
    "<div id=grid-remainder class=grid-remainder><span id=grid-rem-a>GRA</span>"
    "<span id=grid-rem-b>GRB</span><span id=grid-rem-c>GRC</span></div>"
    "<div id=ratio class=ratio></div>"
    "<div id=explicit-background class=explicit-background>BRAND</div>"
    "<div id=pseudo-background class=pseudo-background></div>"
    "<div class=sibling-a>A</div><div id=sibling-b class=sibling-b>B</div>"
    "<div id=sibling-c class=sibling-c>C</div>"
    "<ul class=nth-list><li id=nth-one>ONE</li><li id=nth-two>TWO</li>"
    "<li id=nth-three>THREE</li></ul>"
    "<div id=attribute-operators data-route=chat-middle-end lang=en-US>ATTRIBUTES</div>"
    "<div id=only-wrap><b id=only-child>ONLY</b></div>"
    "<div id=mixed><i>MIXED</i><span id=only-type>TYPE</span></div>"
    "<button id=disabled-control disabled>DISABLED</button>"
    "<button id=enabled-control>ENABLED</button>"
    "<input id=checked-control checked required>"
    "<input id=optional-control>"
    "<a id=any-link href=/target>LINK</a>"
    "<div id=focus-host><input id=focus-probe data-tilefinch-focus></div>"
    "<div class=variable-scope style='--accent:#335577'><span id=variable-child class=variable-child>VARIABLE</span></div>"
    "<span id=fallback-variable class=fallback-variable>FALLBACK</span>"
    "<div id=logical-box class=logical-box>LOGICAL</div>"
    "<div id=important class=important style='color:#222222;background:#333333 !IMPORTANT'>IMPORTANT</div>"
    "<div id=specificity class=specificity>SPECIFICITY</div>"
    "<div id=specificity-heavy class=a>HEAVY SPECIFICITY</div>"
    "<div id=layered class=layered>LAYERED</div>"
    "<div id=var-layered>VARLAYERED</div>"
    "<div id=var-inline style='--inline-color:#222200 !IMPORTANT;--inline-color:#333300'>VARINLINE</div>"
    "<div id=var-user>VARUSER</div>"
    "<div id=var-user-important>VARUSERIMPORTANT</div>"
    "<span id=modern-rgb class=modern-rgb>RGB</span>"
    "<span id=modern-hsl class=modern-hsl>HSL</span>"
    "<span id=modern-oklch class=modern-oklch>OKLCH</span>"
    "<span id=alpha-zero class=alpha-zero>ALPHA</span>"
    "<span id=hex-alpha class=hex-alpha>HEXALPHA</span>"
    "<div id=partial-alpha class=partial-alpha>PARTIAL</div>"
    "<div id=generated class=generated>HOST</div>"
    "<div id=attr-generated class=attr-generated data-label='Live label'>ATTRHOST</div>"
    "<div id=empty-slot class=empty-slot></div>"
    "<i id=slant>ITALIC</i></body>";


/* Focused helpers and the long integration inventory remain one translation
   unit, but live in ownership-oriented files for faster review. */
#include "suites/layout_flow.inc"
#include "suites/layout_invalidation_reach.inc"
#include "suites/layout_paint.inc"
#include "suites/layout_structure.inc"
#include "suites/layout_news_compat.inc"
#include "suites/layout_site_parity.inc"
#include "suites/layout_picture_paint.inc"
#include "suites/layout_site_survey.inc"
#include "suites/layout_text_cache.inc"

static int test_inline_border_command_parity(void)
{
    Budget budget;
    budget_init(&budget, 4u * MIB);
    budget_install_lexbor(&budget);
    static const char page[] =
        "<!doctype html><style>body{margin:0}input,textarea,img{display:inline;"
        "width:30px;height:18px;padding:2px;margin:2px;"
        "border-top:1px solid #5078a080;border-bottom:3px solid #5078a080;"
        "border-left:4px solid #5078a080;border-right:2px solid #5078a080}"
        "</style><body><input id=control value=X><img id=image alt=I>"
        "<textarea id=area>T</textarea></body>";
    PocDocument document;
    Stylesheet sheet;
    LayoutDocument layout = {0};
    CHECK(document_parse(&document, &budget, page, sizeof(page) - 1u, 42)
          && stylesheet_build(&sheet, &budget, &document, 480)
          && layout_build(&layout, &budget, &document, &sheet, NULL, NULL, 480));
    const char *ids[] = {"control", "image", "area"};
    const LayoutNodeBox *boxes[3];
    for (size_t i = 0; i < 3; i++) {
        boxes[i] = layout_box_for_node(
            &layout, find_id(lxb_dom_interface_node(document.html), ids[i]));
        CHECK(boxes[i] != NULL);
    }
    size_t border_count = 0;
    for (size_t i = 0; i < layout.count; i++) {
        const DrawCommand *command = &layout.commands[i];
        if (command->type != DRAW_FILL_RECT || command->color != 0x5078a0u)
            continue;
        CHECK(border_count < 12u
              && command->opacity_scale == alpha_opacity_scale(128u));
        const LayoutNodeBox *box = boxes[border_count / 4u];
        /* Existing order is top, bottom, left, right, including corner
           overlaps; changing it alters translucent border pixels. */
        unsigned side = (unsigned) (border_count % 4u);
        CHECK(command->x == box->x + (side == 3u ? box->width - 2 : 0)
              && command->y == box->y + (side == 1u ? box->height - 3 : 0)
              && command->width == (side == 2u ? 4 : side == 3u ? 2 : box->width)
              && command->height == (side == 0u ? 1 : side == 1u ? 3 : box->height));
        border_count++;
    }
    CHECK(border_count == 12u);
    layout_destroy(&layout);
    size_t warmed = budget.current;
    for (size_t refused_after = 0; refused_after < 48u; refused_after++) {
        budget_inject_failure_after(&budget, refused_after);
        (void) layout_build(&layout, &budget, &document, &sheet, NULL, NULL, 480);
        budget_clear_failure_injection(&budget);
        layout_destroy(&layout);
        CHECK(budget.current == warmed);
    }
    stylesheet_destroy(&sheet);
    document_destroy(&document);
    CHECK(budget.current == 0u);
    return 0;
}

/* A column flex or display:table container with more than four distinct
   order values moves its order plan out of the inline array onto the
   budget. Every refusal while the block's children and generated ::after
   content flow must release that plan, so each refused build returns the
   budget to its warmed level. The filler count walks the display list
   across its 128-command growth step, so for some filler count the
   refusal lands on the ::after text itself. */
static int test_column_order_plan_refusal_release(void)
{
    static const char *const containers[] = {
        "display:flex;flex-direction:column", "display:table"};
    char page[4096];
    for (size_t kind = 0; kind < 2u; kind++) {
        for (size_t fillers = 96u; fillers <= 136u; fillers++) {
            int used = snprintf(page, sizeof(page),
                "<!doctype html><style>body{margin:0}"
                "#c{%s;width:400px}#c::after{content:'a b c d e f g h i j "
                "k l m n o p q r s t u v w x y z'}</style><body><div id=c>"
                "<div style=order:5>e</div><div style=order:4>d</div>"
                "<div style=order:3>c</div><div style=order:2>b</div>"
                "<div style=order:1>",
                containers[kind]);
            CHECK(used > 0 && (size_t) used < sizeof(page));
            for (size_t i = 0; i < fillers; i++) {
                CHECK((size_t) used + 3u < sizeof(page));
                memcpy(page + used, "x ", 2);
                used += 2;
            }
            CHECK((size_t) used + 32u < sizeof(page));
            used += snprintf(page + used, sizeof(page) - (size_t) used,
                             "</div></div></body>");
            Budget budget;
            budget_init(&budget, 4u * MIB);
            CHECK(budget_install_lexbor(&budget));
            PocDocument document;
            Stylesheet sheet;
            LayoutDocument layout = {0};
            CHECK(document_parse(&document, &budget, page, (size_t) used, 42)
                  && stylesheet_build(&sheet, &budget, &document, 480)
                  && layout_build(&layout, &budget, &document, &sheet,
                                  NULL, NULL, 480));
            layout_destroy(&layout);
            size_t warmed = budget.current;
            bool completed = false;
            for (size_t refused_after = 0;
                 refused_after < 4096u && !completed; refused_after++) {
                budget_inject_failure_after(&budget, refused_after);
                bool built = layout_build(&layout, &budget, &document,
                                          &sheet, NULL, NULL, 480);
                /* The sweep ends at the first build that never reached
                   the injected refusal. */
                completed = built && budget.failure_injection_enabled;
                budget_clear_failure_injection(&budget);
                layout_destroy(&layout);
                if (budget.current != warmed) {
                    fprintf(stderr, "column order refusal leak: kind=%zu "
                            "fillers=%zu refused_after=%zu leaked=%zu\n",
                            kind, fillers, refused_after,
                            budget.current - warmed);
                }
                CHECK(budget.current == warmed);
            }
            CHECK(completed);
            stylesheet_destroy(&sheet);
            document_destroy(&document);
            CHECK(budget.current == 0u && budget_uninstall_lexbor(&budget));
        }
    }
    return 0;
}

#include "suites/layout_humanist_ink.inc"
#include "suites/layout_corrections.inc"
#include "suites/layout_anchor.inc"

static int test_layout(void)
{
#include "suites/layout_regression_1.inc"
#include "suites/layout_regression_structure.inc"
#include "suites/layout_regression_positioning.inc"
#include "suites/layout_regression_fonts.inc"

typedef struct {
    const char *id;
    int x;
    int y;
    int width;
} GridTrackExpectation;

static int check_grid_track_page(const char *page, int viewport,
                                 const GridTrackExpectation *expected,
                                 size_t expected_count)
{
    Budget budget;
    budget_init(&budget, 4u * MIB);
    CHECK(budget_install_lexbor(&budget));
    PocDocument document = {0};
    Stylesheet sheet = {0};
    LayoutDocument layout = {0};
    CHECK(document_parse(&document, &budget, page, strlen(page), 17)
          && stylesheet_build(&sheet, &budget, &document, viewport)
          && layout_build(&layout, &budget, &document, &sheet, NULL, NULL,
                          viewport));
    lxb_dom_node_t *root = lxb_dom_interface_node(document.html);
    int failures = 0;
    for (size_t i = 0; i < expected_count; i++) {
        const LayoutNodeBox *box = layout_box_for_node(
            &layout, find_id(root, expected[i].id));
        if (box == NULL || box->x != expected[i].x
            || box->y != expected[i].y
            || (expected[i].width >= 0
                && box->width != expected[i].width)) {
            fprintf(stderr, "grid track %s: got %d,%d w%d, want %d,%d w%d\n",
                    expected[i].id, box ? box->x : -1, box ? box->y : -1,
                    box ? box->width : -1, expected[i].x, expected[i].y,
                    expected[i].width);
            failures++;
        }
    }
    layout_destroy(&layout);
    stylesheet_destroy(&sheet);
    document_destroy(&document);
    CHECK(budget.current == 0u && budget_uninstall_lexbor(&budget));
    CHECK(failures == 0);
    return 0;
}

static int test_grid_zero_height_fixed_rows(void)
{
    puts("test: fixed zero-height grid rows do not grow to fit content");
    static const char page[] =
        "<!doctype html><style>body{margin:0}"
        ".grid{display:grid;grid-template-columns:40px 40px;row-gap:3px}"
        ".grid>div{height:20px}div.probe{height:1px}"
        "#explicit{grid-template-rows:0px 0px 4px}"
        "#implicit{grid-auto-rows:0px 4px}"
        ".span{grid-row:1/3;grid-column:2}</style>"
        "<div id=explicit class=grid><div></div><div class=span></div>"
        "<div class=probe id=e2 style='grid-row:2;grid-column:1'></div>"
        "<div class=probe id=e3 style='grid-row:3;grid-column:1'></div></div>"
        "<div id=implicit class=grid><div></div>"
        "<div class=probe id=i2 style='grid-row:2;grid-column:1'></div></div>";
    static const GridTrackExpectation expected[] = {
        {"e2", 0, 3, 40}, {"e3", 0, 6, 40},
        {"implicit", 0, 10, 480}, {"i2", 0, 13, 40}
    };
    return check_grid_track_page(page, 480, expected,
                                 sizeof(expected) / sizeof(expected[0]));
}

static int test_grid_overlapping_row_spans(void)
{
    puts("test: equal overlapping grid row spans share a sizing baseline");
    static const char page[] =
        "<!doctype html><style>body{margin:0}"
        ".grid{display:grid;grid-template-columns:40px 40px 40px;"
        "grid-template-rows:auto auto auto}.span{height:40px}"
        ".a{grid-row:1/3;grid-column:1}.b{grid-row:2/4;grid-column:2;height:60px}"
        ".probe{grid-column:3}</style>"
        "<div class=grid><div class='span a'></div><div class='span b'></div>"
        "<div class=probe id=a2 style='grid-row:2'></div>"
        "<div class=probe id=a3 style='grid-row:3'></div></div>"
        "<div class=grid><div class='span b'></div><div class='span a'></div>"
        "<div class=probe id=b2 style='grid-row:2'></div>"
        "<div class=probe id=b3 style='grid-row:3'></div></div>"
        "<div id=after></div>";
    static const GridTrackExpectation expected[] = {
        {"a2", 80, 20, 40}, {"a3", 80, 50, 40},
        {"b2", 80, 100, 40}, {"b3", 80, 130, 40},
        {"after", 0, 160, 480}
    };
    return check_grid_track_page(page, 480, expected,
                                 sizeof(expected) / sizeof(expected[0]));
}

/* grid-auto-rows/columns size every implicit track, cycling through the
   track list (CSS Grid 7.6), and an auto-fill/auto-fit minmax() floor
   resolves its percentage against the grid container's inline size. */
static int test_grid_implicit_tracks_and_repeat_floors(void)
{
    static const char implicit_page[] =
        "<!doctype html><style>body{margin:0}div{margin:0}"
        ".g{display:grid;width:300px;height:auto}"
        ".g i{display:block;height:20px;width:20px}"
        "#rows-one{grid-auto-rows:100px}"
        "#rows-two{grid-auto-rows:100px 50px}"
        "#rows-same{grid-auto-rows:100px 100px}"
        "#cols-one{grid-auto-flow:column;grid-auto-columns:100px}"
        "#cols-two{grid-auto-flow:column;grid-auto-columns:100px 50px}"
        "#overflow{grid-auto-flow:column;grid-auto-columns:10px;"
        "grid-auto-rows:100px;justify-content:center}"
        "</style>"
        "<div id=rows-one class=g><i id=ro1></i><i id=ro2></i>"
        "<i id=ro3></i></div>"
        "<div id=rows-two class=g><i id=rt1></i><i id=rt2></i>"
        "<i id=rt3></i></div>"
        "<div id=rows-same class=g><i id=rs1></i><i id=rs2></i>"
        "<i id=rs3></i></div>"
        "<div id=cols-one class=g><i id=co1></i><i id=co2></i>"
        "<i id=co3></i></div>"
        "<div id=cols-two class=g><i id=ct1></i><i id=ct2></i>"
        "<i id=ct3></i></div>"
        "<div id=overflow class=g>"
        "<i></i><i></i><i></i><i></i><i></i><i></i><i></i><i></i><i></i><i></i><i></i><i></i><i></i><i></i><i></i>"
        "<i></i><i></i><i></i><i></i><i></i><i></i><i></i><i></i><i></i><i></i><i></i><i></i><i></i><i></i><i></i></div>"
        "<div id=after-overflow></div>";
    static const GridTrackExpectation implicit_expected[] = {
        { "rows-one", 0, 0, 300 },
        { "ro1", 0, 0, -1 }, { "ro2", 0, 100, -1 }, { "ro3", 0, 200, -1 },
        { "rows-two", 0, 300, 300 },
        { "rt1", 0, 300, -1 }, { "rt2", 0, 400, -1 }, { "rt3", 0, 450, -1 },
        { "rows-same", 0, 550, 300 },
        { "rs1", 0, 550, -1 }, { "rs2", 0, 650, -1 }, { "rs3", 0, 750, -1 },
        { "cols-one", 0, 850, 300 },
        { "co1", 0, 850, -1 }, { "co2", 100, 850, -1 },
        { "co3", 200, 850, -1 },
        { "cols-two", 0, 870, 300 },
        { "ct1", 0, 870, -1 }, { "ct2", 100, 870, -1 },
        { "ct3", 150, 870, -1 },
        /* More column-flow items than the bounded track table: the extra
           items share the overflow cell in the last placement row. The
           rows they skip are not tracks and must not take 100px each
           (amazon's review carousel grew by 6,200px). */
        { "after-overflow", 0, 890 + 100 + 20, -1 },
    };
    CHECK(check_grid_track_page(
        implicit_page, 480, implicit_expected,
        sizeof(implicit_expected) / sizeof(implicit_expected[0])) == 0);

    /* 25% of the container is four columns at any width (it was read as
       25px: sixteen or thirty-two columns, capped at the six items). A
       mixed floor, min(100%, 20rem), is 320px in a 700px container. */
    static const char floor_page[] =
        "<!doctype html><style>body{margin:0}div{margin:0}"
        ".g{display:grid}.g i{display:block;height:20px}"
        "#fill-400{width:400px;"
        "grid-template-columns:repeat(auto-fill,minmax(25%,1fr))}"
        "#fill-800{width:800px;"
        "grid-template-columns:repeat(auto-fill,minmax(25%,1fr))}"
        "#fit-400{width:400px;"
        "grid-template-columns:repeat(auto-fit,minmax(25%,1fr))}"
        "#fill-gap{width:410px;column-gap:10px;"
        "grid-template-columns:repeat(auto-fill,minmax(30%,1fr))}"
        "#mixed-700{width:700px;"
        "grid-template-columns:repeat(auto-fill,minmax(min(100%,20rem),1fr))}"
        "#mixed-300{width:300px;"
        "grid-template-columns:repeat(auto-fill,minmax(min(100%,20rem),1fr))}"
        "</style>"
        "<div id=fill-400 class=g><i id=a1></i><i id=a2></i><i id=a3></i>"
        "<i id=a4></i><i id=a5></i><i id=a6></i></div>"
        "<div id=fill-800 class=g><i id=b1></i><i id=b2></i><i id=b3></i>"
        "<i id=b4></i><i id=b5></i><i id=b6></i></div>"
        "<div id=fit-400 class=g><i id=c1></i><i id=c2></i><i id=c3></i>"
        "<i id=c4></i><i id=c5></i><i id=c6></i></div>"
        "<div id=fill-gap class=g><i id=d1></i><i id=d2></i><i id=d3></i>"
        "<i id=d4></i></div>"
        "<div id=mixed-700 class=g><i id=e1></i><i id=e2></i>"
        "<i id=e3></i></div>"
        "<div id=mixed-300 class=g><i id=f1></i><i id=f2></i></div>";
    static const GridTrackExpectation floor_expected[] = {
        { "a1", 0, 0, 100 }, { "a2", 100, 0, 100 }, { "a4", 300, 0, 100 },
        { "a5", 0, 20, 100 }, { "a6", 100, 20, 100 },
        { "b1", 0, 40, 200 }, { "b2", 200, 40, 200 },
        { "b4", 600, 40, 200 }, { "b5", 0, 60, 200 },
        { "c1", 0, 80, 100 }, { "c4", 300, 80, 100 },
        { "c5", 0, 100, 100 },
        { "d1", 0, 120, 130 }, { "d2", 140, 120, 130 },
        { "d3", 280, 120, 130 }, { "d4", 0, 140, 130 },
        { "e1", 0, 160, 350 }, { "e2", 350, 160, 350 },
        { "e3", 0, 180, 350 },
        { "f1", 0, 200, 300 }, { "f2", 0, 220, 300 },
    };
    CHECK(check_grid_track_page(
        floor_page, 1000, floor_expected,
        sizeof(floor_expected) / sizeof(floor_expected[0])) == 0);
    return 0;
}

/* Auto-placed grids keep stacking rows past 64: a list or card grid with
   more items used to paint every item from the 65th row on in one cell.
   A full-width item (grid-column: 1 / -1) every sixth item exercises the
   definite-column search as well as plain auto-placement. */
static int test_grid_rows_past_placement_window(void)
{
    enum { ITEMS = 200, GROUPS = 25 };
    static char page[ITEMS * 40 + GROUPS * 48 + 512];
    static char ids[ITEMS * 2 + GROUPS * 6 + 2][8];
    static GridTrackExpectation expected[ITEMS * 2 + GROUPS * 6 + 2];
    size_t used = (size_t) snprintf(page, sizeof(page),
        "<!doctype html><style>body{margin:0}div{margin:0}"
        ".g{display:grid;width:200px;grid-template-columns:1fr 1fr;"
        "gap:4px}.g i{display:block;height:10px}"
        ".full{grid-column:1 / -1}</style><div id=list class=g>");
    size_t count = 0;
    for (int i = 0; i < ITEMS; i++) {
        used += (size_t) snprintf(page + used, sizeof(page) - used,
                                  "<i id=l%d></i>", i);
        snprintf(ids[count], sizeof(ids[count]), "l%d", i);
        expected[count] = (GridTrackExpectation) {
            ids[count], (i % 2) * 102, (i / 2) * 14, 98 };
        count++;
    }
    int list_height = (ITEMS / 2) * 14 - 4;
    used += (size_t) snprintf(page + used, sizeof(page) - used,
                              "</div><div id=cards class=g>");
    for (int g = 0; g < GROUPS; g++) {
        for (int j = 0; j < 6; j++) {
            used += (size_t) snprintf(page + used, sizeof(page) - used,
                j == 0 ? "<i class=full id=c%d_%d></i>" : "<i id=c%d_%d></i>",
                g, j);
            snprintf(ids[count], sizeof(ids[count]), "c%d_%d", g, j);
            int row = j == 0 ? 4 * g : 4 * g + 1 + (j - 1) / 2;
            expected[count] = (GridTrackExpectation) {
                ids[count], j == 0 ? 0 : ((j - 1) % 2) * 102,
                list_height + row * 14, j == 0 ? 200 : 98 };
            count++;
        }
    }
    int cards_height = (4 * GROUPS) * 14 - 4;
    snprintf(page + used, sizeof(page) - used,
             "</div><div id=after></div>");
    expected[count++] = (GridTrackExpectation) {
        "after", 0, list_height + cards_height, -1 };
    CHECK(check_grid_track_page(page, 480, expected, count) == 0);

    /* The row table is optional: a refusal at any allocation leaves the
       budget as it was, whether the build fails or keeps to the window. */
    used = (size_t) snprintf(page, sizeof(page),
        "<!doctype html><style>.g{display:grid;gap:2px}"
        ".g i{display:block;height:4px}</style><div class=g>");
    for (int i = 0; i < 100; i++)
        used += (size_t) snprintf(page + used, sizeof(page) - used,
                                  "<i></i>");
    used += (size_t) snprintf(page + used, sizeof(page) - used, "</div>");
    Budget budget;
    budget_init(&budget, 4u * MIB);
    CHECK(budget_install_lexbor(&budget));
    PocDocument document;
    Stylesheet sheet;
    LayoutDocument layout = {0};
    CHECK(document_parse(&document, &budget, page, used, 42)
          && stylesheet_build(&sheet, &budget, &document, 480)
          && layout_build(&layout, &budget, &document, &sheet,
                          NULL, NULL, 480));
    layout_destroy(&layout);
    size_t warmed = budget.current;
    bool completed = false;
    for (size_t refused_after = 0;
         refused_after < 4096u && !completed; refused_after++) {
        budget_inject_failure_after(&budget, refused_after);
        bool built = layout_build(&layout, &budget, &document, &sheet,
                                  NULL, NULL, 480);
        completed = built && budget.failure_injection_enabled;
        budget_clear_failure_injection(&budget);
        layout_destroy(&layout);
        CHECK(budget.current == warmed);
    }
    CHECK(completed);
    stylesheet_destroy(&sheet);
    document_destroy(&document);
    CHECK(budget.current == 0u && budget_uninstall_lexbor(&budget));
    return 0;
}

/* A positioned grid child's lines are resolved against the tracks that
   layout built (at most 24). An in-flow item at line 60 made the
   unclamped implicit count 60, so lines 50-55 read past the 24-entry
   track arrays; they do not exist, so the area is the padding box. */
static int test_grid_positioned_lines_past_tracks(void)
{
    static const char page[] =
        "<!doctype html><style>body{margin:0}div{margin:0}"
        ".g{display:grid;position:relative;width:240px;"
        "grid-template-columns:repeat(4,60px)}"
        ".g i{display:block;height:10px}"
        "#far{position:absolute;grid-column:50 / 55;top:0;left:0;right:0;"
        "height:5px}"
        "#near{position:absolute;grid-column:2 / 4;top:0;left:0;right:0;"
        "height:5px}"
        "#center,#inset{position:absolute;justify-self:center;top:5px;"
        "width:40px;height:5px}#center{grid-column:1 / 2}#inset{left:5px}</style>"
        "<div class=g><i></i><i style='grid-column:60'></i>"
        "<b id=far></b><b id=near></b><b id=center></b><b id=inset></b></div>";
    static const GridTrackExpectation expected[] = {
        { "far", 0, 0, 240 },
        { "near", 60, 0, 120 },
        { "center", 100, 5, 40 },
        { "inset", 5, 5, 40 },
    };
    CHECK(check_grid_track_page(page, 480, expected,
                                sizeof(expected) / sizeof(expected[0])) == 0);
    return 0;
}

static int test_column_flex_minimum_height(void)
{
    const char *page =
        "<!doctype html><style>body{margin:0}"
        ".shell{display:flex;flex-direction:column;min-height:200px;gap:5px}"
        ".pane{flex:1 1 0px;display:flex;flex-direction:column}"
        ".fixed{height:30px;flex:none}.board{flex:1 1 0px;min-height:0}"
        ".percent{height:50%;flex:none}.tall{height:240px;flex:none}"
        ".row{display:flex;flex-grow:1}.measured{flex:none;min-height:30px}"
        ".measured i{display:block;height:10px}"
        ".mount{height:100%;width:100%;position:relative;display:flex;"
        "align-items:center;justify-content:center}"
        ".overlay{position:absolute;width:20px;height:120%}"
        "</style><div class=shell><main class=pane id=pane><div class=fixed></div>"
        "<div class=board id=board></div></main></div>"
        "<div class=shell><div class=percent id=percent></div>"
        "<div class=tall id=tall></div></div>"
        "<div class=shell><div class=pane><div class=row><div class=pane>"
        "<div class=measured><i></i><i></i></div><div class=board id=panel>"
        "<div class=mount><div class=overlay id=overlay></div></div></div>"
        "<div class=measured id=footer><i></i><i></i></div></div></div></div></div>";
    Budget budget;
    budget_init(&budget, 4u * MIB);
    CHECK(budget_install_lexbor(&budget));
    PocDocument document = {0};
    Stylesheet sheet = {0};
    LayoutDocument layout = {0};
    CHECK(document_parse(&document, &budget, page, strlen(page), 17)
        && stylesheet_build(&sheet, &budget, &document, 200)
        && layout_build(&layout, &budget, &document, &sheet, NULL, NULL, 200));
    lxb_dom_node_t *root = lxb_dom_interface_node(document.html);
    const LayoutNodeBox *pane = layout_box_for_node(&layout, find_id(root, "pane"));
    const LayoutNodeBox *board = layout_box_for_node(&layout, find_id(root, "board"));
    const LayoutNodeBox *percent = layout_box_for_node(&layout, find_id(root, "percent"));
    const LayoutNodeBox *tall = layout_box_for_node(&layout, find_id(root, "tall"));
    CHECK(pane && pane->height == 200);
    CHECK(board && board->y == 30 && board->height == 170);
    CHECK(percent && percent->height == 0);
    CHECK(tall && tall->y == 205 && tall->height == 240);
    const LayoutNodeBox *panel = layout_box_for_node(&layout, find_id(root, "panel"));
    const LayoutNodeBox *overlay = layout_box_for_node(&layout, find_id(root, "overlay"));
    const LayoutNodeBox *footer = layout_box_for_node(&layout, find_id(root, "footer"));
    CHECK(panel && panel->y == 475 && panel->height == 140);
    CHECK(overlay && overlay->x == 90 && overlay->y == 461 && overlay->height == 168);
    CHECK(footer && footer->y == 615 && footer->height == 30);
    layout_destroy(&layout);
    stylesheet_destroy(&sheet);
    document_destroy(&document);
    CHECK(budget.current == 0 && budget_uninstall_lexbor(&budget));
    return 0;
}

/* Columns whose items have real content: the natural pass measures them and
   the free space is shared out afterwards. Heights show in the position of
   the item below. */
static int test_column_flex_shares_free_space(void)
{
    puts("test: a column shares its free space among growing items");
    static const char page[] =
        "<!doctype html><style>body{margin:0}i{display:block;height:20px}"
        ".c{display:flex;flex-direction:column;width:100px}.h{height:200px}"
        ".m{flex:1}.g{flex-grow:1}.row{display:flex}.s{overflow:auto}</style>"
        /* A sticky footer. */
        "<div class=c style='min-height:200px'><div><i></i></div>"
        "<div class=m><i></i></div><div id=footer><i></i></div></div>"
        /* Equal shares whatever the content, then shares of the surplus. */
        "<div class='c h'><div class=m><i></i></div>"
        "<div class=m id=equal><i></i><i></i></div></div>"
        "<div class='c h'><div class=g><i></i></div>"
        "<div class=g id=surplus><i></i><i></i></div></div>"
        /* A card stretched by its row pushes its button down. */
        "<div class=row><div class=c><div><i></i></div>"
        "<div class=g><i></i></div><div id=button><i></i></div></div>"
        "<div class=h></div></div>"
        /* Only the list gives way under a maximum height. */
        "<div class=c style='max-height:100px'><div><i></i></div>"
        "<div class=s><i></i><i></i><i></i><i></i><i></i><i></i></div>"
        "<div id=below><i></i></div></div>"
        /* A nested column shares what its own share gave it. */
        "<div class='c h'><div class='c m'><div><i></i></div>"
        "<div class=m><i></i></div><div class=m id=nested><i></i></div></div>"
        "<div id=last><i></i></div></div>"
        /* A panel among more siblings than a row lays out as one line. */
#define TEN(item) item item item item item item item item item item
        "<div class='c h'>" TEN(TEN("<b></b><b></b>"))
        "<div class='m s'><i></i></div><div id=many><i></i></div></div>";
#undef TEN
    static const GridTrackExpectation expected[] = {
        { "footer", 0, 180, -1 },
        { "equal", 0, 300, -1 },
        { "surplus", 0, 490, -1 },
        { "button", 0, 780, -1 },
        { "below", 0, 880, -1 },
        { "nested", 0, 1000, -1 },
        { "last", 0, 1080, -1 },
        { "many", 0, 1280, -1 },
    };
    return check_grid_track_page(page, 480, expected,
                                 sizeof(expected) / sizeof(expected[0]));
}

static int test_column_flex_scroller_height(void)
{
    CHECK(test_column_flex_shares_free_space() == 0);
    CHECK(test_column_flex_minimum_height() == 0);
    for (unsigned nested = 0; nested < 3; nested++) {
        if (nested == 0) {
            const char *page =
                    "<!doctype html><style>body{margin:0}"
                    "#shell{display:flex;flex-direction:column;width:200px;height:"
                    "200px;gap:5px}"
                    "#head{height:30px;flex-shrink:0}#foot{height:20px;flex-shrink:0}"
                    "#pane{flex:1;min-height:0;overflow:auto;background:#eee}"
                    "#long{height:500px}</style><div id=shell><div id=head>Header</div>"
                    "<div id=pane><div id=long>Content</div></div><div "
                    "id=foot>Footer</div></div>";
            Budget budget;
            budget_init(&budget, 4u * MIB);
            CHECK(budget_install_lexbor(&budget));
            PocDocument document = {0};
            Stylesheet sheet = {0};
            LayoutDocument layout = {0};
            CHECK(
                    document_parse(&document, &budget, page, strlen(page), 17) &&
                    stylesheet_build(&sheet, &budget, &document, 200) &&
                    layout_build(&layout, &budget, &document, &sheet, NULL, NULL, 200));
            lxb_dom_node_t *root = lxb_dom_interface_node(document.html);
            const LayoutNodeBox *pane =
                    layout_box_for_node(&layout, find_id(root, "pane"));
            const LayoutNodeBox *foot =
                    layout_box_for_node(&layout, find_id(root, "foot"));
            CHECK(pane != NULL && foot != NULL && pane->y == 35 &&
                        pane->height == 140 && pane->client_height == 140 &&
                        pane->content_height >= 500 && foot->y == 180);
            layout_destroy(&layout);
            stylesheet_destroy(&sheet);
            document_destroy(&document);
            CHECK(budget.current == 0 && budget_uninstall_lexbor(&budget));
            continue;
        }
        Budget budget;
        budget_init(&budget, 4u * MIB);
        CHECK(budget_install_lexbor(&budget));
        PocDocument document = {0};
        Stylesheet sheet = {0};
        LayoutDocument layout = {0};
        const char *tail =
                nested != 2
                        ? "<!doctype "
                            "html><style>body{margin:0}#shell{display:flex;flex-direction:"
                "column;height:200px;gap:5px}"
                            "#head{height:30px;flex-shrink:0}#pane{flex:1;min-height:0;"
                            "display:grid;grid-template-rows:minmax(0,1fr)}"
                            "#inner{overflow:auto;min-height:0}#long{height:500px}</style>"
                            "<div id=shell><div id=head>Header</div><div id=pane><div "
                            "id=inner><div "
                            "id=long>Content</div></div></div><div></div><div></div></div>"
                        : "<!doctype "
                            "html><style>body{margin:0}#shell{display:flex;flex-direction:"
                            "column;height:200px}"
                            "#head{height:30px;flex-shrink:0}#pane{flex:1;min-height:auto}#"
                            "long{height:500px}</style>"
                            "<div id=shell><div id=head>Header</div><div id=pane><div "
                            "id=long>Content</div></div></div>";
        CHECK(document_parse(&document, &budget, tail, strlen(tail), 17) &&
                    stylesheet_build(&sheet, &budget, &document, 200) &&
                    layout_build(&layout, &budget, &document, &sheet, NULL, NULL, 200));
        lxb_dom_node_t *root = lxb_dom_interface_node(document.html);
        const LayoutNodeBox *pane =
                layout_box_for_node(&layout, find_id(root, "pane"));
        CHECK(pane != NULL && pane->height == (nested != 2 ? 155 : 500));
        if (nested != 2) {
            const LayoutNodeBox *inner =
                    layout_box_for_node(&layout, find_id(root, "inner"));
            CHECK(inner != NULL && inner->height == 155 &&
                        inner->content_height >= 500);
        }
        layout_destroy(&layout);
        stylesheet_destroy(&sheet);
        document_destroy(&document);
        CHECK(budget.current == 0 && budget_uninstall_lexbor(&budget));
    }
    return 0;
}

static int test_individual_calc_translate(void)
{
    const char *page =
            "<!doctype html><style>body{margin:0}"
            "#pill{position:fixed;left:50%;top:20px;width:140px;height:40px;"
            "--shift:calc(calc(1 / 2 * 100%) * -1);translate:var(--shift) 0}"
            "#marker{position:absolute;left:100px;top:20px;width:20px;height:20px;"
            "transform:translate(50%,-50%) rotate(0) skewX(0) skewY(0) scaleX(1) scaleY(1)}"
            "</style><div id=pill>Pill</div><div id=marker></div>";
    Budget budget;
    budget_init(&budget, 4u * MIB);
    CHECK(budget_install_lexbor(&budget));
    PocDocument document = {0};
    Stylesheet sheet = {0};
    LayoutDocument layout = {0};
    CHECK(document_parse(&document, &budget, page, strlen(page), 17)
            && stylesheet_build(&sheet, &budget, &document, 480)
            && layout_build(&layout, &budget, &document, &sheet, NULL, NULL, 480));
    const LayoutNodeBox *pill = layout_box_for_node(&layout,
            find_id(lxb_dom_interface_node(document.html), "pill"));
    CHECK(pill != NULL && pill->x == 170 && pill->y == 0 && pill->width == 140
            && layout.fixed_count == 1 && layout.fixed_ranges[0].inset == 20);
    const LayoutNodeBox *marker = layout_box_for_node(&layout,
        find_id(lxb_dom_interface_node(document.html), "marker"));
    CHECK(marker && marker->x == 110 && marker->y == 10);
    layout_destroy(&layout);
    stylesheet_destroy(&sheet);
    document_destroy(&document);
    CHECK(budget.current == 0 && budget_uninstall_lexbor(&budget));
    return 0;
}

static int test_flex_row_work(void)
{
    Budget budget;
    budget_init(&budget, 12u * MIB);
    CHECK(budget_install_lexbor(&budget));
    for (unsigned mode = 0; mode < 3; mode++) {
        bool ordered = mode == 1;
        bool overflow = mode == 2; /* A single line beyond FLEX_MAIN_LIMIT. */
        char page[16384];
        int len = snprintf(page, sizeof(page),
            "<!doctype html><style>body{margin:0;display:flex;flex-wrap:wrap;"
            "width:%dpx;align-items:baseline}div{flex:0 0 %dpx;height:40px;"
            "min-width:0;box-sizing:border-box;line-height:20px}"
            "div:nth-child(even){padding-top:15px}</style>", overflow ? 256 : 120,
            overflow ? 1 : 60);
        for (unsigned i = 0; i < 256; i++) {
            CHECK(len > 0 && (size_t)len + 64 < sizeof(page));
            len += snprintf(page + len, sizeof(page) - (size_t)len,
                "<div id=i%u style='order:%u'>X</div>", i, ordered ? i % 32 : 0);
        }
        PocDocument doc = {0};
        Stylesheet sheet = {0};
        LayoutDocument layout = {0};
        CHECK(document_parse(&doc, &budget, page, (size_t)len, 17)
              && stylesheet_build(&sheet, &budget, &doc, 480)
              && layout_build(&layout, &budget, &doc, &sheet, NULL, NULL, 480));
        const LayoutNodeBox *last = layout_box_for_node(&layout,
            find_id(lxb_dom_interface_node(doc.html), "i255"));
        if (overflow) CHECK(last && last->x == 255 && last->y == 0);
        else CHECK(last && last->x == 60 && last->y == 127 * (ordered ? 40 : 55));
        CHECK(layout.performance.flat_iterator_yields < 256u * 20);
        layout_destroy(&layout);
        stylesheet_destroy(&sheet);
        document_destroy(&doc);
        CHECK(!budget.current);
    }
    CHECK(budget_uninstall_lexbor(&budget));
    return 0;
}

static int test_container_placement(void)
{
    static const char page[] = "<!doctype html><style>body{margin:0}"
        ".outer{position:relative;width:300px;height:200px}"
        ".abs{position:absolute;bottom:0;width:100%;height:50%}"
        ".grid{display:grid;grid-template-columns:150px 150px}"
        ".flex{display:flex;width:300px;flex-wrap:wrap;align-items:center}"
        ".flex>*{height:20px;flex:1 1 100px}</style>"
        "<div class=outer><div class=grid style='height:50px'>"
        "<div class=abs id=g></div><a href='/a' style='position:fixed;top:0;left:0;width:100px;height:30px'>Continue</a>"
        "</div><div style='display:flex;height:50px'><div class=abs id=f></div></div></div>"
        "<div class=flex><div style='max-width:110px'></div><div id=grow></div></div>"
        "<div class=flex style='justify-content:space-between'>"
        "<div style='flex:.2 0 50px'></div><div id=part style='flex:.2 0 50px'></div></div>"
        "<div class=flex><div id=offset style='position:relative;top:5px'></div>"
        "<div id=tall style='height:80px'></div></div>"
        "<div id=row class=grid style='grid-template-rows:100px;align-items:end'>"
        "<div id=edge style='height:20px;margin:10px 0 20px auto;width:40px;position:relative;left:10px'></div></div>"
        "<div class=flex style='flex-wrap:nowrap'><div style='max-width:110px'></div><div id=single></div></div>"
        "<div class=flex style='width:84px'><span id=wide style='flex:0 0 40px'>LONGWORDLONGWORD</span>"
        "<span id=next style='flex:0 0 40px'>X</span></div>";
    Budget budget;
    budget_init(&budget, 8u * MIB);
    CHECK(budget_install_lexbor(&budget));
    PocDocument doc = {0};
    Stylesheet sheet = {0};
    LayoutDocument layout = {0};
    CHECK(document_parse(&doc, &budget, page, sizeof(page)-1, 17)
          && stylesheet_build(&sheet, &budget, &doc, 480)
          && layout_build(&layout, &budget, &doc, &sheet, NULL, NULL, 480));
#define BOX(id) layout_box_for_node(&layout, find_id(lxb_dom_interface_node(doc.html), id))
    CHECK(layout.link_count == 1 && layout.fixed_count == 1);
    CHECK(BOX("g") && BOX("g")->height == 100 && BOX("g")->y == 100);
    CHECK(BOX("f") && BOX("f")->height == 100 && BOX("f")->y == 100);
    CHECK(BOX("grow") && BOX("grow")->width == 190 && BOX("grow")->x == 110);
    CHECK(BOX("single") && BOX("single")->width == BOX("grow")->width
          && BOX("single")->x == BOX("grow")->x);
    CHECK(BOX("wide") && BOX("next") && BOX("wide")->width > 40
          && BOX("next")->y > BOX("wide")->y);
    CHECK(BOX("part") && BOX("part")->x == 210);
    CHECK(BOX("offset") && BOX("tall") && BOX("offset")->y == BOX("tall")->y + 35);
    CHECK(BOX("edge") && BOX("row") && BOX("edge")->y == BOX("row")->y + 60
          && BOX("edge")->x == 120);
#undef BOX
    layout_destroy(&layout);
    stylesheet_destroy(&sheet);
    document_destroy(&doc);
    CHECK(!budget.current && budget_uninstall_lexbor(&budget));
    return 0;
}

static int test_auto_grid_block_alignment(void)
{
    for (unsigned end = 0; end < 2; end++) {
        for (unsigned reversed = 0; reversed < 2; reversed++) {
            Budget budget;
            budget_init(&budget, 4u * MIB);
            CHECK(budget_install_lexbor(&budget));
            char page[1024];
            int length = snprintf(page, sizeof(page),
                "<!doctype html><style>body{margin:0}.grid{display:grid;"
                "grid-template-columns:50px 50px;align-items:%s}"
                ".grid>*{display:block;box-sizing:border-box;padding:0;border:0}"
                "#short{height:20px;margin:4px 0 6px}#tall{height:60px;margin:0}"
                "</style><div class=grid>%s%s</div>",
                end ? "end" : "center",
                reversed ? "<button id=tall>T</button>" : "<a id=short href='/x'>S</a>",
                reversed ? "<a id=short href='/x'>S</a>" : "<button id=tall>T</button>");
            CHECK(length > 0 && (size_t) length < sizeof(page));
            PocDocument document = {0};
            Stylesheet sheet = {0};
            LayoutDocument layout = {0};
            CHECK(document_parse(&document, &budget, page, (size_t) length, 17)
                  && stylesheet_build(&sheet, &budget, &document, 100)
                  && layout_build(&layout, &budget, &document, &sheet,
                                  NULL, NULL, 100));
            const LayoutNodeBox *short_box = layout_box_for_node(&layout,
                find_id(lxb_dom_interface_node(document.html), "short"));
            const LayoutNodeBox *tall_box = layout_box_for_node(&layout,
                find_id(lxb_dom_interface_node(document.html), "tall"));
            CHECK(short_box != NULL && tall_box != NULL
                  && short_box->height == 20 && tall_box->height == 60
                  && tall_box->y == 0 && short_box->y == (end ? 34 : 19));
            CHECK(layout.link_count != 0 && layout.control_count != 0);
            layout_destroy(&layout);
            stylesheet_destroy(&sheet);
            document_destroy(&document);
            CHECK(budget.current == 0 && budget_uninstall_lexbor(&budget));
        }
    }
    return 0;
}

static int test_style_cache_preserves_layout_workspace(void)
{
    Budget budget;
    budget_init(&budget, 8u * MIB);
    CHECK(budget_install_lexbor(&budget));
    static const char html[] = "<!doctype html><style>div{width:80px;color:#123456}"
        "</style><div>Readable</div>";
    PocDocument document = {0};
    Stylesheet sheet = {0};
    ViewportContext viewport;
    CHECK(document_parse(&document, &budget, html, sizeof(html) - 1u, 19)
        && viewport_context_init(&viewport, 480, 272, 480, 272)
        && stylesheet_build_context(&sheet, &budget, &document, &viewport));
    LayoutReuseCache *cache = layout_reuse_cache_create(&budget);
    CHECK(cache != NULL);
    layout_reuse_cache_prepare(cache, &sheet, NULL, NULL, 480);
    lxb_dom_node_t *node = document_body_node(&document)->first_child;
    CHECK(node != NULL);
    ComputedStyle parent = layout_initial_root_style(), first, second;
    size_t limit = budget.limit, failures = budget.failure_count;
    budget.limit = budget.current + 896u * 1024u;
    CHECK(!layout_reuse_cache_resolve_style(cache, &sheet, NULL, node,
        &parent, &first));
    CHECK(first.width == 80 && first.color == 0x123456
        && cache->style_payload_count == 0 && budget.failure_count == failures);
    CHECK(!layout_reuse_cache_resolve_style(cache, &sheet, NULL, node,
        &parent, &second) && memcmp(&first, &second, sizeof(first)) == 0);
    budget.limit = limit;
    CHECK(!layout_reuse_cache_resolve_style(cache, &sheet, NULL, node,
        &parent, &second) && cache->style_payload_count != 0);
    CHECK(layout_reuse_cache_resolve_style(cache, &sheet, NULL, node,
        &parent, &second) && memcmp(&first, &second, sizeof(first)) == 0);
    layout_reuse_cache_destroy(cache);
    stylesheet_destroy(&sheet);
    document_destroy(&document);
    CHECK(budget.current == 0 && budget_uninstall_lexbor(&budget));
    return 0;
}

/* Viewport-fixed bars stacked over more than half the viewport are laid
   out as scrolling with the page; a page that already unpinned keeps them
   so down to 40%, and a footer goes only when it alone covers half. */
static int unpin_build(const char *html, uint8_t previous, uint8_t *state,
                       size_t *fixed_count, int *second_y)
{
    Budget budget;
    budget_init(&budget, 32u * MIB);
    CHECK(budget_install_lexbor(&budget));
    PocDocument document = {0};
    Stylesheet sheet = {0};
    ViewportContext viewport;
    CHECK(document_parse(&document, &budget, html, strlen(html), 17)
          && viewport_context_init(&viewport, 480, 272, 480, 272)
          && stylesheet_build_context(&sheet, &budget, &document, &viewport));
    LayoutReuseCache *cache = layout_reuse_cache_create(&budget);
    CHECK(cache != NULL);
    cache->fixed_unpin_state = previous;
    LayoutDocument layout = {0};
    CHECK(layout_build_context_reuse(&layout, &budget, &document, &sheet,
                                     NULL, NULL, &viewport, cache));
    *state = cache->fixed_unpin_state;
    /* Bars of no height still record an empty range; count the real ones. */
    *fixed_count = 0;
    for (size_t i = 0; i < layout.fixed_count; ++i) {
        if (layout.fixed_ranges[i].height > 0)
            ++*fixed_count;
    }
    const LayoutNodeBox *box = layout_box_for_node(
        &layout, find_id(lxb_dom_interface_node(document.html), "second"));
    *second_y = box == NULL ? INT_MIN : box->y;
    layout_destroy(&layout);
    layout_reuse_cache_destroy(cache);
    stylesheet_destroy(&sheet);
    document_destroy(&document);
    CHECK(budget.current == 0 && budget_uninstall_lexbor(&budget));
    return 0;
}

static int test_unpin_tall_fixed_stacks(void)
{
    puts("test: fixed bars covering most of the viewport scroll with "
         "the page, with hysteresis");
    /* Two top bars and a footer of the given heights (a bar of no height
       is left out of the count), placed in flow after a
       long page so their static position is far from where they show. */
    static const char shape[] =
        "<!doctype html><style>body{margin:0}#long{height:2000px}"
        "#first,#second,#foot{position:fixed;left:0;right:0;"
        "background:#036}#first{top:0;height:%dpx}"
        "#second{top:%dpx;height:%dpx}#foot{bottom:0;height:%dpx}</style>"
        "<div id=long>Story</div><div id=first></div><div id=second></div>"
        "<div id=foot></div>";
    char html[1024];
    uint8_t state = 0;
    size_t fixed = 0;
    int second_y = 0;
    /* 60 + 80 = 140 of 272 (51%): unpinned, the second bar at y 60. */
    snprintf(html, sizeof(html), shape, 60, 60, 80, 0);
    CHECK(unpin_build(html, 0, &state, &fixed, &second_y) == 0);
    CHECK(state == 1u && fixed == 0u && second_y == 60);
    /* 60 + 60 = 120 (44%): pinned for a new page, unpinned for one that
       already was. */
    snprintf(html, sizeof(html), shape, 60, 60, 60, 0);
    CHECK(unpin_build(html, 0, &state, &fixed, &second_y) == 0);
    CHECK(state == 0u && fixed == 2u && second_y != 60);
    CHECK(unpin_build(html, 1, &state, &fixed, &second_y) == 0);
    CHECK(state == 1u && fixed == 0u && second_y == 60);
    /* 60 + 40 = 100 (37%): pinned again either way. */
    snprintf(html, sizeof(html), shape, 60, 60, 40, 0);
    CHECK(unpin_build(html, 1, &state, &fixed, &second_y) == 0);
    CHECK(state == 0u && fixed == 2u);
    /* A 50 px footer under the 100 px top stack: 150 together, so the top
       stack goes and the footer, 18% alone, stays pinned. */
    snprintf(html, sizeof(html), shape, 60, 60, 40, 50);
    CHECK(unpin_build(html, 0, &state, &fixed, &second_y) == 0);
    CHECK(state == 1u && fixed == 1u && second_y == 60);
    /* A footer alone over half the viewport (140 px) is unpinned and sits
       at the bottom of the first screen. */
    snprintf(html, sizeof(html), shape, 0, 0, 0, 140);
    CHECK(unpin_build(html, 0, &state, &fixed, &second_y) == 0);
    CHECK(state == 2u && fixed == 0u);
    return 0;
}

static int test_oversized_style_cache_scan(void)
{
    Budget budget;
    budget_init(&budget, 32u * MIB);
    CHECK(budget_install_lexbor(&budget));
    static char html[200000];
    const char *prefix = "<!doctype html><style>body{margin:0}"
        "div{height:1px;background:#123456}.changed{background:#abcdef}</style>";
    size_t length = strlen(prefix);
    memcpy(html, prefix, length);
    for (unsigned i = 0; i < 6500; i++) {
        const char *element = "<div></div>";
        size_t bytes = strlen(element);
        CHECK(bytes < sizeof(html) - length);
        memcpy(html + length, element, bytes);
        length += bytes;
    }
    PocDocument document = {0};
    Stylesheet sheet = {0};
    ViewportContext viewport;
    CHECK(document_parse(&document, &budget, html, length, 17)
          && viewport_context_init(&viewport, 480, 272, 480, 272)
          && stylesheet_build_context(&sheet, &budget, &document, &viewport));
    LayoutReuseCache *cache = layout_reuse_cache_create(&budget);
    CHECK(cache != NULL);
    LayoutDocument retained = {0}, fresh = {0};
    for (unsigned pass = 0; pass < 3; pass++) {
        CHECK(layout_build_context_reuse(&retained, &budget, &document,
            &sheet, NULL, NULL, &viewport, cache));
        layout_destroy(&retained);
    }
    LayoutReuseStats before, after;
    layout_reuse_cache_stats(cache, &before);
    CHECK(layout_build_context_reuse(&retained, &budget, &document,
        &sheet, NULL, NULL, &viewport, cache));
    layout_reuse_cache_stats(cache, &after);
    CHECK(after.style_hits - before.style_hits > 3000
          && after.style_misses - before.style_misses < 4000);
    CHECK(layout_build_context(&fresh, &budget, &document, &sheet,
                              NULL, NULL, &viewport));
    CHECK(commands_equal(&retained, &fresh));
    layout_destroy(&fresh);
    layout_destroy(&retained);
    lxb_dom_node_t *node = document_body_node(&document)->first_child;
    CHECK(node != NULL && lxb_dom_element_set_attribute(
        lxb_dom_interface_element(node), (const lxb_char_t *) "class", 5,
        (const lxb_char_t *) "changed", 7) != NULL);
    layout_reuse_cache_invalidate_tree(cache, node, false);
    CHECK(layout_build_context_reuse(&retained, &budget, &document,
        &sheet, NULL, NULL, &viewport, cache)
        && layout_build_context(&fresh, &budget, &document, &sheet,
                                NULL, NULL, &viewport)
        && commands_equal(&retained, &fresh));
    layout_destroy(&fresh);
    layout_destroy(&retained);
    layout_reuse_cache_destroy(cache);
    stylesheet_destroy(&sheet);
    document_destroy(&document);
    CHECK(budget.current == 0 && budget_uninstall_lexbor(&budget));
    return 0;
}

static int test_grid_column_metadata_refusal(void)
{
    Budget budget;
    budget_init(&budget, 64u * 1024u);
    LayoutDocument layout = {.budget = &budget};
    lxb_dom_node_t nodes[129] = {0};
    const int tracks[] = {120, 230};
    const int *widths = NULL;
    unsigned origin = 0;
    budget_inject_failure_after(&budget, 0);
    layout_record_grid_columns(&layout, &nodes[0], tracks, 2, 0);
    CHECK(layout_grid_columns_for_node(&layout, &nodes[0], &widths, &origin) == 0
          && widths == NULL && layout.grid_columns_refused);
    budget_clear_failure_injection(&budget);
    layout_destroy(&layout);
    layout.budget = &budget;
    for (size_t i = 0; i < 129; i++)
        layout_record_grid_columns(&layout, &nodes[i], tracks, 2, 1);
    CHECK(layout.grid_column_count == 128);
    CHECK(layout_grid_columns_for_node(&layout, &nodes[127], &widths, &origin) == 2
          && widths[0] == 120 && widths[1] == 230 && origin == 1);
    CHECK(layout_grid_columns_for_node(&layout, &nodes[128], NULL, NULL) == 0);
    const int resized[] = {350};
    layout_record_grid_columns(&layout, &nodes[0], resized, 1, 0);
    CHECK(layout_grid_columns_for_node(&layout, &nodes[0], &widths, &origin) == 1
          && widths[0] == 350 && origin == 0);
    layout_destroy(&layout);
    CHECK(budget.current == 0 && budget.allocation_count == budget.free_count);
    return 0;
}

static int test_legacy_mobile_style_fallbacks(void)
{
    ParityPage page;
    CHECK(parity_page_load(&page,
        "<!doctype html><style>body{margin:0}div{width:30px;height:30px}"
        "#rounded{border-radius:8px;border-radius:0\\9}"
        "#icon{-webkit-filter:invert(100%)}"
        "#plain{filter:invert(100%);filter:none}"
        "</style><div id=rounded></div><div id=icon></div><div id=plain></div>"));
    lxb_dom_node_t *root = lxb_dom_interface_node(page.document.html);
    ComputedStyle rounded = style_for_node(&page.sheet, find_id(root, "rounded"), NULL);
    ComputedStyle icon = style_for_node(&page.sheet, find_id(root, "icon"), NULL);
    ComputedStyle plain = style_for_node(&page.sheet, find_id(root, "plain"), NULL);
    CHECK(rounded.border_radius == 8);
    CHECK(icon.has_filter && computed_style_filters_colors(&icon));
    CHECK(!plain.has_filter && !computed_style_filters_colors(&plain));
    CHECK(style_parse_length(&page.sheet, "2remnant", 8, -123, NULL) == -123);
    CHECK(style_parse_length(&page.sheet, "0\\9", 3, -123, NULL) == -123);
    CHECK(style_parse_length(&page.sheet, "2rem", 4, -123, NULL) == 32);
    CHECK(parity_page_destroy(&page));
    return 0;
}

/* Inline fragments (getClientRects) were recorded for every layout, about
   58 KB per article on the PSP, though only a script realm reads them; an
   element the 2,048-entry cap cut short kept the fragments of its first
   lines, so its client rect was too small. The table is now recorded only
   for a document a realm holds, trimmed when the layout finishes, and an
   element cut short keeps none (geometry falls back). */
static size_t fragment_chain_length(const LayoutDocument *layout,
                                    const lxb_dom_node_t *node)
{
    size_t length = 0;
    for (const LayoutInlineFragment *f = layout_inline_fragment_first(layout, node);
         f != NULL; f = layout_inline_fragment_next(layout, f)) length++;
    return length;
}

static int test_inline_fragments_follow_script_realm(void)
{
    enum { LINKS = 2040 };
    static char html[LINKS * 24 + 8192];
    for (int variant = 0; variant < 3; variant++) {
        int links = variant == 2 ? LINKS : 40;
        size_t used = (size_t) snprintf(html, sizeof(html),
            "<!doctype html><body><p>");
        for (int i = 0; i < links; i++)
            used += (size_t) snprintf(html + used, sizeof(html) - used,
                                      "<a href=#%d>w</a> ", i);
        used += (size_t) snprintf(html + used, sizeof(html) - used,
                                  "</p><p><span id=long>");
        for (int i = 0; i < 600; i++)
            used += (size_t) snprintf(html + used, sizeof(html) - used,
                                      "word ");
        used += (size_t) snprintf(html + used, sizeof(html) - used,
                                  "</span></p>");
        CHECK(used < sizeof(html));
        Budget budget;
        budget_init(&budget, 32 * MIB);
        CHECK(budget_install_lexbor(&budget));
        PocDocument document = {0};
        Stylesheet sheet = {0};
        LayoutDocument layout = {0};
        CHECK(document_parse(&document, &budget, html, used, 31));
        document.script_realm_bound = variant != 0;
        CHECK(stylesheet_build(&sheet, &budget, &document, 480)
              && layout_build(&layout, &budget, &document, &sheet,
                              NULL, NULL, 480));
        lxb_dom_node_t *root = lxb_dom_interface_node(document.html);
        lxb_dom_node_t *first = find_id(root, "long");
        lxb_dom_node_t *link = root;
        while (link != NULL && !(link->type == LXB_DOM_NODE_TYPE_ELEMENT
                                 && document_attribute(link, "href", NULL)))
            link = link->first_child != NULL ? link->first_child
                : link->next != NULL ? link->next : link->parent->next;
        CHECK(first != NULL && link != NULL);
        const LayoutInlineFragments *table = layout.inline_fragments;
        if (variant == 0) {
            /* No realm: nothing to read the table, so none is built. */
            CHECK(table == NULL && !layout_inline_fragments_complete(&layout));
        } else if (variant == 1) {
            CHECK(table != NULL && table->count == table->capacity
                  && !table->truncated
                  && layout_inline_fragments_complete(&layout)
                  && fragment_chain_length(&layout, link) == 1
                  && fragment_chain_length(&layout, first) > 8);
        } else {
            /* The cap fell inside #long: it had fragments, and lost them. */
            size_t recorded = 0;
            for (size_t i = 0; table != NULL && i < table->count; i++)
                if (table->entries[i].node == first) recorded++;
            if (table == NULL || !table->truncated || recorded == 0
                || fragment_chain_length(&layout, first) != 0
                || fragment_chain_length(&layout, link) != 1
                || layout_inline_fragments_complete(&layout))
                fprintf(stderr, "fragment cap: count %u truncated %d "
                        "recorded %zu chain %zu\n",
                        table == NULL ? 0u : table->count,
                        table != NULL && table->truncated, recorded,
                        fragment_chain_length(&layout, first));
            CHECK(table != NULL && table->truncated && recorded != 0
                  && fragment_chain_length(&layout, first) == 0
                  && fragment_chain_length(&layout, link) == 1
                  && !layout_inline_fragments_complete(&layout));
        }
        layout_destroy(&layout);
        stylesheet_destroy(&sheet);
        document_destroy(&document);
        CHECK(budget_uninstall_lexbor(&budget));
    }
    return 0;
}

/* An RTL inline inside LTR text is coalesced into one text command after
   its fragments were sealed, which left their command (the end of their
   content) past the display list. The next fragment then marked the table
   unordered for good, and every later line's fragment walk scanned the
   whole table. Commands now stay within the list and in order. */
static int test_rtl_coalesced_fragment_commands(void)
{
    static const char html[] =
        "<!doctype html><body><p>left <span id=rtl style=direction:rtl>"
        "ab<span id=inner>cd</span>ef</span> right</p>"
        "<p><a href=#>after</a> text</p>";
    Budget budget;
    budget_init(&budget, 16 * MIB);
    CHECK(budget_install_lexbor(&budget));
    PocDocument document = {0};
    Stylesheet sheet = {0};
    LayoutDocument layout = {0};
    CHECK(document_parse(&document, &budget, html, sizeof(html) - 1u, 31));
    document.script_realm_bound = true;
    CHECK(stylesheet_build(&sheet, &budget, &document, 480)
          && layout_build(&layout, &budget, &document, &sheet,
                          NULL, NULL, 480));
    lxb_dom_node_t *root = lxb_dom_interface_node(document.html);
    lxb_dom_node_t *rtl = find_id(root, "rtl");
    lxb_dom_node_t *inner = find_id(root, "inner");
    const LayoutInlineFragments *table = layout.inline_fragments;
    CHECK(rtl != NULL && inner != NULL && table != NULL && table->count >= 3
          && layout_inline_fragment_first(&layout, rtl) != NULL
          && layout_inline_fragment_first(&layout, inner) != NULL);
    /* "left", then the coalesced "abcdef": both fragments end there, not
       at "right" and "after", the commands laid out after the merge. */
    CHECK(layout.count > 2 && layout.commands[1].type == DRAW_TEXT
          && layout.commands[1].text_length == 6);
    uint32_t rtl_end = layout_inline_fragment_first(&layout, rtl)->command;
    uint32_t inner_end = layout_inline_fragment_first(&layout, inner)->command;
    if (rtl_end != 2 || inner_end != 2)
        fprintf(stderr, "rtl fragment ends: rtl %u inner %u\n", rtl_end,
                inner_end);
    CHECK(rtl_end == 2 && inner_end == 2);
    uint32_t previous = 0;
    for (size_t i = 0; i < table->count; i++) {
        const LayoutInlineFragment *f = &table->entries[i];
        if (f->command > layout.count || f->command < previous)
            fprintf(stderr, "rtl fragment %zu: command %u after %u, "
                    "%zu commands\n", i, f->command, previous, layout.count);
        CHECK(f->command <= layout.count && f->command >= previous);
        previous = f->command;
    }
    layout_destroy(&layout);
    stylesheet_destroy(&sheet);
    document_destroy(&document);
    CHECK(budget_uninstall_lexbor(&budget));
    return 0;
}

/* Lays `html` out at 480 px and scrolls the reader 60 px right from inside
   #c (from #i): an overflow-x:hidden #c keeps the reader from scrolling it
   and passes the whole delta on; any other scroller takes it. */
static int scroll_hidden_case(const char *label, const char *html,
                              bool hidden)
{
    Budget budget;
    budget_init(&budget, 8u * MIB);
    CHECK(budget_install_lexbor(&budget));
    PocDocument document = {0};
    Stylesheet sheet = {0};
    LayoutDocument layout = {0};
    CHECK(document_parse(&document, &budget, html, strlen(html), 61)
          && stylesheet_build(&sheet, &budget, &document, 480)
          && layout_build(&layout, &budget, &document, &sheet, NULL, NULL,
                          480));
    lxb_dom_node_t *root = lxb_dom_interface_node(document.html);
    lxb_dom_node_t *container = find_id(root, "c");
    lxb_dom_node_t *inner = find_id(root, "i");
    const LayoutNodeBox *box = layout_box_for_node(&layout, container);
    bool scrollable = box != NULL && box->clips_x && !box->clip_only_x
        && box->content_width > box->client_width;
    int index = -1;
    for (size_t i = 0; box != NULL && i < layout.scroll_container_count; i++)
        if (layout.scroll_containers[i].node_box_index
            == (uint32_t) (box - layout.node_boxes)) index = (int) i;
    /* Bit 10 of the container flags: overflow-x:hidden. */
    bool flagged = index >= 0
        && (layout.scroll_containers[index].flags & (1u << 10)) != 0;
    int remaining_x = 0, remaining_y = 0;
    if (inner != NULL)
        (void) layout_scroll_node_chain(&layout, inner, 60, 0,
                                        &remaining_x, &remaining_y);
    int scroll_x = box == NULL ? -1 : box->scroll_x;
    bool ok = scrollable && index >= 0 && inner != NULL
        && flagged == hidden
        && (hidden ? scroll_x == 0 && remaining_x == 60
                   : scroll_x == 60 && remaining_x == 0);
    if (!ok)
        fprintf(stderr, "scroll hidden %s: box=%d scrollable=%d container=%d "
                "flagged=%d scroll_x=%d remaining_x=%d (want hidden=%d)\n",
                label, box != NULL, scrollable, index, flagged, scroll_x,
                remaining_x, hidden);
    layout_destroy(&layout);
    stylesheet_destroy(&sheet);
    document_destroy(&document);
    CHECK(budget.current == 0u && budget_uninstall_lexbor(&budget));
    return ok ? 0 : 1;
}

static int test_scroll_hidden_x_from_flow(void)
{
    puts("test: overflow-x:hidden scrollers keep the reader out, from flow");
    static const char *const values[] = {"hidden", "auto"};
    char html[8192];
    int failures = 0;
    for (size_t v = 0; v < 2; v++) {
        const char *overflow = values[v];
        bool hidden = v == 0;
        /* A block, a flex item, an inline-block and a table cell. */
        snprintf(html, sizeof(html),
            "<!doctype html><style>body{margin:0}#c{width:100px;height:40px;"
            "overflow-x:%s}#i{width:300px;height:10px}</style>"
            "<div id=c><div id=i>wide</div></div>", overflow);
        failures += scroll_hidden_case("block", html, hidden);
        snprintf(html, sizeof(html),
            "<!doctype html><style>body{margin:0}main{display:flex}"
            "#c{flex:none;width:100px;height:40px;overflow-x:%s}"
            "#i{width:300px;height:10px}</style>"
            "<main><div id=c><div id=i>wide</div></div><p>next</p></main>",
            overflow);
        failures += scroll_hidden_case("flex item", html, hidden);
        snprintf(html, sizeof(html),
            "<!doctype html><style>body{margin:0}#c{display:inline-block;"
            "width:100px;height:40px;overflow-x:%s}#i{display:block;"
            "width:300px;height:10px}</style>"
            "<p>before <span id=c><span id=i>wide</span></span> after</p>",
            overflow);
        failures += scroll_hidden_case("inline-block", html, hidden);
        snprintf(html, sizeof(html),
            "<!doctype html><style>body{margin:0}table{table-layout:fixed;"
            "width:100px;border-spacing:0}#c{width:100px;height:40px;"
            "padding:0;overflow-x:%s}#i{width:300px;height:10px}</style>"
            "<table><tr><td id=c><div id=i>wide</div></td></tr></table>",
            overflow);
        failures += scroll_hidden_case("table cell", html, hidden);
        /* An auto-basis flex item is measured, rolled back and laid out
           again; its scrolling sibling of the other kind is recorded
           between those attempts. */
        snprintf(html, sizeof(html),
            "<!doctype html><style>body{margin:0}main{display:flex;"
            "width:200px}main>div{flex:1 1 auto;min-width:0;height:40px}"
            "#c{overflow-x:%s}#o{overflow-x:%s}"
            "#i,#j{width:300px;height:10px}</style>"
            "<main><div id=o><div id=j>other</div></div>"
            "<div id=c><div id=i>wide</div></div></main>",
            overflow, values[1u - v]);
        failures += scroll_hidden_case("measured flex item", html, hidden);
        /* Seventy display:contents wrappers between the scroller and the
           root, in two runs that a block between them keeps under flow's
           own display:contents depth bound: more element ancestors than
           the old ancestor cascade walked. With every wrapper
           `all:inherit`, the scroller's overflow comes from the top of the
           chain. */
        static const char *const chains[] = {"", "all:inherit"};
        for (size_t c = 0; c < 2; c++) {
            size_t used = (size_t) snprintf(html, sizeof(html),
                "<!doctype html><style>body{margin:0}"
                "#top{display:contents;width:100px;height:40px;"
                "overflow-x:%s}.d{display:contents;%s}.b{%s;display:block}"
                "#c{%s;display:block;width:100px;height:40px;%s%s}"
                "#i{width:300px;height:10px}</style><div id=top>",
                c == 0 ? "visible" : overflow, chains[c],
                c == 0 ? "margin:0" : "all:inherit",
                c == 0 ? "margin:0" : "all:inherit",
                c == 0 ? "overflow-x:" : "",
                c == 0 ? overflow : "");
            for (int depth = 0; depth < 70; depth++)
                used += (size_t) snprintf(html + used, sizeof(html) - used,
                                          depth == 35 ? "<div class=b>"
                                                      : "<div class=d>");
            used += (size_t) snprintf(html + used, sizeof(html) - used,
                                      "<div id=c><div id=i>wide</div></div>");
            for (int depth = 0; depth < 70; depth++)
                used += (size_t) snprintf(html + used, sizeof(html) - used,
                                          "</div>");
            used += (size_t) snprintf(html + used, sizeof(html) - used,
                                      "</div>");
            CHECK(used + 1 < sizeof(html));
            failures += scroll_hidden_case(
                c == 0 ? "70 deep" : "70 deep, inherited", html, hidden);
        }
    }
    CHECK(failures == 0);
    return 0;
}

/* The overflow clip box and the empty clip-path marker share the node
   box's packed clip field; the scroll flags beside it leave them alone. */
static int test_packed_clip_box_values(void)
{
    puts("test: content-box overflow clips and empty clip-paths keep "
         "their packed clip values");
    static const char html[] =
        "<!doctype html><style>body{margin:0}div{width:60px;height:30px;"
        "padding:5px;border:2px solid}#content{overflow:clip;"
        "overflow-clip-margin:content-box 3px}#hidden{overflow-x:hidden;"
        "overflow-clip-margin:content-box}#empty{clip-path:inset(50%)}"
        "b{display:block;width:200px;height:10px}</style>"
        "<div id=content><b>a</b></div><div id=hidden><b>b</b></div>"
        "<div id=empty><b>c</b></div>";
    Budget budget;
    budget_init(&budget, 8u * MIB);
    CHECK(budget_install_lexbor(&budget));
    PocDocument document = {0};
    Stylesheet sheet = {0};
    LayoutDocument layout = {0};
    CHECK(document_parse(&document, &budget, html, sizeof(html) - 1, 62)
          && stylesheet_build(&sheet, &budget, &document, 480)
          && layout_build(&layout, &budget, &document, &sheet, NULL, NULL,
                          480));
    lxb_dom_node_t *root = lxb_dom_interface_node(document.html);
    const LayoutNodeBox *content = layout_box_for_node(
        &layout, find_id(root, "content"));
    const LayoutNodeBox *hidden = layout_box_for_node(
        &layout, find_id(root, "hidden"));
    const LayoutNodeBox *empty = layout_box_for_node(
        &layout, find_id(root, "empty"));
    CHECK(content != NULL && hidden != NULL && empty != NULL);
    int left = 0, top = 0, right = 0, bottom = 0;
    layout_node_box_clip_rect(content, 0, 0, &left, &top, &right, &bottom);
    /* Border 2 + padding 5 in from each side, then 3 out again. */
    bool content_ok = content->clips_x
        && layout_node_box_clip_box(content) == STYLE_OVERFLOW_CLIP_CONTENT_BOX
        && layout_node_box_clip_margin(content) == 3u
        && left == 4 && top == 4 && right - left == 66 && bottom - top == 36;
    bool hidden_ok = hidden->clips_x && !hidden->clip_only_x
        && layout_node_box_clip_box(hidden) == STYLE_OVERFLOW_CLIP_CONTENT_BOX;
    layout_node_box_clip_rect(empty, 10, 20, &left, &top, &right, &bottom);
    bool empty_ok = empty->clip_path_clip
        && empty->clip_flags_reserved == LAYOUT_NODE_CLIP_EMPTY
        && left == 10 && right == 10 && top == 20 && bottom == 20;
    if (!content_ok || !hidden_ok || !empty_ok)
        fprintf(stderr, "packed clip: content=%d (box %u margin %u rect "
                "%d,%d %dx%d) hidden=%d (box %u) empty=%d (field %u)\n",
                content_ok, (unsigned) layout_node_box_clip_box(content),
                layout_node_box_clip_margin(content), left, top,
                right - left, bottom - top, hidden_ok,
                (unsigned) layout_node_box_clip_box(hidden), empty_ok,
                (unsigned) empty->clip_flags_reserved);
    layout_destroy(&layout);
    stylesheet_destroy(&sheet);
    document_destroy(&document);
    CHECK(budget.current == 0u && budget_uninstall_lexbor(&budget));
    CHECK(content_ok && hidden_ok && empty_ok);
    return 0;
}

int main(int argc, char **argv)
{
    /* The reuse-invalidation cases, for the differential verifier gate
       (tests/run_invalidation_verify.py runs this with
       TILEFINCH_TRACE_INVALIDATION_VERIFY=1 and reads the verifier lines
       each case prints before its marker). */
    if (argc == 2 && strcmp(argv[1], "--invalidation-verify") == 0) {
        Budget budget;
        budget_init(&budget, 16 * MIB);
        budget_install_lexbor(&budget);
#define INVALIDATION_VERIFY_CASE(test, expect) \
        fprintf(stderr, "invalidation-verify-case %s expect=%s verdict=%d\n", \
                #test, expect, (int) (test)(&budget))
        INVALIDATION_VERIFY_CASE(test_invalidation_verifier_planted_miss,
                                 "miss");
        INVALIDATION_VERIFY_CASE(test_invalidation_verifier_streaming_miss,
                                 "streaming");
        INVALIDATION_VERIFY_CASE(test_invalidation_verifier_listless_miss,
                                 "miss");
        INVALIDATION_VERIFY_CASE(test_retained_matches_reuse, "clean");
        INVALIDATION_VERIFY_CASE(test_has_scoped_invalidation_matches_fresh,
                                 "clean");
        INVALIDATION_VERIFY_CASE(test_state_invalidation_matches_fresh,
                                 "clean");
        INVALIDATION_VERIFY_CASE(test_children_invalidation_scope, "clean");
        INVALIDATION_VERIFY_CASE(test_partial_identity_tests_flip, "clean");
        INVALIDATION_VERIFY_CASE(test_identity_presence_reaches, "clean");
        INVALIDATION_VERIFY_CASE(test_partial_identity_fallbacks, "clean");
        INVALIDATION_VERIFY_CASE(test_attribute_reach_by_kind_narrows,
                                 "clean");
        INVALIDATION_VERIFY_CASE(test_attribute_reach_by_kind_keeps,
                                 "clean");
        INVALIDATION_VERIFY_CASE(test_inner_html_has_probe, "clean");
#undef INVALIDATION_VERIFY_CASE
        return 0;
    }
    if (argc == 2 && strcmp(argv[1], "--text-measure-cache-only") == 0) {
        int keys = test_text_measure_cache_keys();
        int yields = test_text_measure_cache_yields();
        int layout = test_text_measure_cache_layout();
        int arabic = test_text_measure_cache_arabic();
        return keys != 0 || yields != 0 || layout != 0 || arabic != 0;
    }
    if (argc == 2 && strcmp(argv[1], "--scroll-hidden-only") == 0) {
        int flow = test_scroll_hidden_x_from_flow();
        int packed = test_packed_clip_box_values();
        return flow != 0 || packed != 0;
    }
    CHECK(test_scroll_hidden_x_from_flow() == 0);
    CHECK(test_packed_clip_box_values() == 0);
    if (argc == 2 && strcmp(argv[1], "--anchor-only") == 0)
        return test_layout_anchor_positioning();
    CHECK(test_layout_anchor_positioning() == 0);
    CHECK(test_text_measure_cache_keys() == 0);
    CHECK(test_text_measure_cache_yields() == 0);
    CHECK(test_text_measure_cache_layout() == 0);
    CHECK(test_text_measure_cache_arabic() == 0);
    if (argc == 2 && strcmp(argv[1], "--legacy-mobile-styles-only") == 0)
        return test_legacy_mobile_style_fallbacks();
    CHECK(test_legacy_mobile_style_fallbacks() == 0);
    if (argc == 2 && strcmp(argv[1], "--inline-fragments-only") == 0)
        return test_inline_fragments_follow_script_realm();
    CHECK(test_inline_fragments_follow_script_realm() == 0);
    if (argc == 2 && strcmp(argv[1], "--rtl-fragment-commands-only") == 0)
        return test_rtl_coalesced_fragment_commands();
    CHECK(test_rtl_coalesced_fragment_commands() == 0);
    if (argc == 2 && strcmp(argv[1], "--grid-columns-only") == 0)
        return test_grid_column_metadata_refusal();
    CHECK(test_grid_column_metadata_refusal() == 0);
    if (argc == 2 && strcmp(argv[1], "--individual-translate-only") == 0)
        return test_individual_calc_translate();
    if (argc == 2 && strcmp(argv[1], "--column-scroller-only") == 0)
        return test_column_flex_scroller_height();
    if (argc == 2 && strcmp(argv[1], "--grid-implicit-tracks-only") == 0)
        return test_grid_implicit_tracks_and_repeat_floors();
    CHECK(test_individual_calc_translate() == 0);
    CHECK(test_column_flex_scroller_height() == 0);
    CHECK(test_grid_implicit_tracks_and_repeat_floors() == 0);
    if (argc == 2 && strcmp(argv[1], "--grid-rows-only") == 0)
        return test_grid_rows_past_placement_window();
    CHECK(test_grid_rows_past_placement_window() == 0);
    if (argc == 2 && strcmp(argv[1], "--grid-zero-rows-only") == 0)
        return test_grid_zero_height_fixed_rows();
    if (argc == 2 && strcmp(argv[1], "--grid-overlapping-spans-only") == 0)
        return test_grid_overlapping_row_spans();
    CHECK(test_grid_zero_height_fixed_rows() == 0);
    CHECK(test_grid_overlapping_row_spans() == 0);
    if (argc == 2 && strcmp(argv[1], "--grid-positioned-lines-only") == 0)
        return test_grid_positioned_lines_past_tracks();
    if (argc == 2 && strcmp(argv[1], "--bidi-direction-values-only") == 0) {
        Budget budget;
        budget_init(&budget, 16 * MIB);
        budget_install_lexbor(&budget);
        return test_bidi_direction_change_values(&budget);
    }
    if (argc == 2 && strcmp(argv[1], "--has-anchor-placement-only") == 0) {
        Budget budget;
        budget_init(&budget, 16 * MIB);
        budget_install_lexbor(&budget);
        CHECK(test_has_sibling_subject_placed_by_anchor(&budget) == 0);
        CHECK(test_has_key_set_scope(&budget) == 0);
        CHECK(test_has_descendant_subject_and_fallback(&budget) == 0);
        return test_has_scoped_invalidation_matches_fresh(&budget);
    }
    if (argc == 2 && strcmp(argv[1], "--bidi-translate-only") == 0) {
        Budget budget;
        budget_init(&budget, 16 * MIB);
        budget_install_lexbor(&budget);
        return test_bidi_glyphs_follow_subtree_translation(&budget);
    }
    CHECK(test_grid_positioned_lines_past_tracks() == 0);
    setvbuf(stdout, NULL, _IONBF, 0);
    if (argc == 2 && strcmp(argv[1], "--page-font-leading-only") == 0)
        return test_page_font_normal_leading();
    if (argc == 2 && strcmp(argv[1], "--generated-padding-only") == 0)
        return test_generated_inline_padding();
    if (argc == 2 && strcmp(argv[1], "--positioned-percentage-only") == 0)
        return test_positioned_percentage_height_after_flow();
    if (argc == 2 && strcmp(argv[1], "--nowrap-boundary-only") == 0)
        return test_adjacent_nowrap_inline_boundaries();
    if (argc == 2 && strcmp(argv[1], "--inline-boundaries-only") == 0) {
        int icon = test_generated_icon_intrinsic_space();
        int nowrap = test_adjacent_nowrap_inline_boundaries();
        return icon != 0 || nowrap != 0;
    }
    if (argc == 2 && strcmp(argv[1], "--grid-ratio-margin-only") == 0)
        return test_grid_intrinsic_height_and_margin_alignment();
    if (argc == 2 && strcmp(argv[1], "--flex-separator-only") == 0)
        return test_generated_flex_intrinsic_separator();
    CHECK(test_grid_intrinsic_height_and_margin_alignment() == 0);
    CHECK(test_generated_flex_intrinsic_separator() == 0);
    if (argc == 2 && strcmp(argv[1], "--clamp-box-only") == 0)
        return test_clamp_requires_vertical_box();
    if (argc == 2 && strcmp(argv[1], "--negative-float-margin-only") == 0)
        return test_negative_margin_reaches_enclosing_floats();
    if (argc == 2 && strcmp(argv[1], "--empty-clip-only") == 0)
        return test_empty_clip_path_controls();
    if (argc == 2 && strcmp(argv[1], "--clip-path-border-box-only") == 0)
        return test_clip_path_border_box_reference();
    if (argc == 2 && strcmp(argv[1], "--system-font-family-only") == 0)
        return test_system_font_family_identity();
    if (argc == 2 && strcmp(argv[1], "--percentage-image-auto-only") == 0)
        return test_percentage_image_auto_height();
    if (argc == 2 && strcmp(argv[1], "--floating-generated-marker-only") == 0)
        return test_floating_generated_list_marker();
    if (argc == 2 && strcmp(argv[1], "--compact-background-only") == 0)
        return test_compact_background_geometry();
    if (argc == 2 && strcmp(argv[1], "--intrinsic-floats-only") == 0)
        return test_intrinsic_float_rows();
    if (argc == 2 && strcmp(argv[1], "--border-triangles-only") == 0)
        return test_border_color_triangles();
    if (argc == 2 && strcmp(argv[1], "--fractional-tracking-only") == 0)
        return test_fractional_tracking();
    if (argc == 2 && strcmp(argv[1], "--nested-flex-baseline-only") == 0)
        return test_nested_flex_baseline();
    if (argc == 2 && strcmp(argv[1], "--flex-row-baseline-only") == 0)
        return test_flex_row_baseline_line_height();
    if (argc == 2 && strcmp(argv[1], "--css-replacement-image-only") == 0)
        return test_css_replacement_image();
    if (argc == 2 && strcmp(argv[1], "--button-content-centering-only") == 0)
        return test_button_content_centering();
    if (argc == 2 && strcmp(argv[1], "--unknown-media-dimensions-only") == 0)
        return test_unknown_media_dimensions();
    if (argc == 2 && strcmp(argv[1], "--auto-grid-align-only") == 0)
        return test_auto_grid_block_alignment();
    if (argc == 2 && strcmp(argv[1], "--oversized-style-cache-only") == 0)
        return test_oversized_style_cache_scan();
    if (argc == 2 && strcmp(argv[1], "--unpin-fixed-only") == 0)
        return test_unpin_tall_fixed_stacks();
    if (argc == 2 && strcmp(argv[1], "--style-workspace-only") == 0)
        return test_style_cache_preserves_layout_workspace();
    if (argc == 2 && strcmp(argv[1], "--container-cache-only") == 0) {
        Budget budget;
        budget_init(&budget, 32u * 1024u * 1024u);
        budget_install_lexbor(&budget);
        return test_container_queries_one_pass(&budget);
    }
    if (argc == 2 && strcmp(argv[1], "--container-ratio-only") == 0) {
        Budget budget;
        budget_init(&budget, 32u * 1024u * 1024u);
        budget_install_lexbor(&budget);
        return test_container_ratio_features_layout(&budget);
    }
    if (argc == 2 && strcmp(argv[1], "--size-containment-only") == 0) {
        Budget budget;
        budget_init(&budget, 32u * 1024u * 1024u);
        budget_install_lexbor(&budget);
        return test_container_size_containment_layout(&budget);
    }
    if (argc == 2 && strcmp(argv[1], "--corrections-only") == 0)
        return test_layout_corrections();
    CHECK(test_layout_corrections() == 0);
    CHECK(test_container_placement() == 0);
    CHECK(test_flex_row_work() == 0);
    CHECK(test_auto_grid_block_alignment() == 0);
    CHECK(test_oversized_style_cache_scan() == 0);
    CHECK(test_unpin_tall_fixed_stacks() == 0);
    CHECK(test_style_cache_preserves_layout_workspace() == 0);
    if (argc == 3 && strcmp(argv[1], "--visual-regression") == 0) {
        unsigned selected = (unsigned) strtoul(argv[2], NULL, 10);
        if (selected >= 1 && selected <= 4)
            return test_compact_controls_and_generated_intrinsics(1u << (selected - 1));
        if (selected >= 5 && selected <= 6)
            return test_inline_badge_baseline_and_mask_size(1u << (selected - 5));
        if (selected == 7) return test_generated_rounded_border_sides();
        return 1;
    }
    CHECK(test_humanist_ink_fitting() == 0);
    CHECK(test_missing_symbol_from_other_face() == 0);
    puts("test: picture paints a replaced image through clipping");
    CHECK(test_picture_replaced_paint() == 0);
    CHECK(test_inline_border_command_parity() == 0);
    if (argc == 2 && strcmp(argv[1], "--column-order-refusal-only") == 0)
        return test_column_order_plan_refusal_release();
    CHECK(test_column_order_plan_refusal_release() == 0);
    CHECK(test_news_compat() == 0);
    CHECK(test_site_parity() == 0);
    CHECK(test_site_survey() == 0);
    return test_layout();
}

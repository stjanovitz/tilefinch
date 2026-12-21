/* The cache checkers' own cases (src/cache_verify.h), run by
   tests/run_invalidation_verify.py as `--cache-verify` with
   TILEFINCH_TRACE_INVALIDATION_VERIFY=1. A clean case reads through a cache
   across changes the engine reports, and must be served equal values; a
   planted case makes a change nothing reports (a native write no
   generation moves, or a kept value overwritten in place) and passes only
   when that cache's checker counts the difference. The runner judges the
   counts: a case itself fails only when its page did not behave. */

typedef struct {
    BrowserEngine *engine;
    NavigationSession *nav;
    DomBridge *bridge;
    lxb_dom_node_t *root;
} CacheVerifyPage;

static bool cache_verify_open(CacheVerifyPage *page, const char *html)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 24u * MIB;
    config.javascript.enabled = true;
    config.resources.enabled = false;
    char error[256] = {0};
    memset(page, 0, sizeof(*page));
    page->engine = browser_engine_create(&config, error, sizeof(error));
    if (page->engine == NULL
        || !browser_engine_commit_html(page->engine,
                                       "https://cache-verify.test/", html,
                                       strlen(html), true)) return false;
    page->nav = browser_engine_navigation(page->engine);
    if (page->nav == NULL || page->nav->page.runtime == NULL) return false;
    page->bridge = &page->nav->page.runtime->bridge;
    page->root = lxb_dom_interface_node(page->nav->page.document.html);
    script_runtime_set_synchronous_layout_callback(
        page->nav->page.runtime, geometry_records_flush, page->nav);
    ScriptResult result = {0};
    return script_runtime_evaluate_diagnostic(page->nav->page.runtime,
        "globalThis.read=(id,p)=>"
        "getComputedStyle(document.getElementById(id))[p];",
        "<cache-verify-read>", &result) && result.success;
}

static void cache_verify_close(CacheVerifyPage *page)
{
    if (page->engine != NULL) browser_engine_destroy(page->engine);
    page->engine = NULL;
}

/* Runs `source`, which leaves its answer in pocSummary; true when that is
   `expected` (NULL: whatever it is). */
static bool cache_verify_run(CacheVerifyPage *page, const char *source,
                             const char *expected)
{
    ScriptResult result = {0};
    bool ran = script_runtime_evaluate_diagnostic(
        page->nav->page.runtime, source, "<cache-verify>", &result)
        && result.success;
    if (!ran || (expected != NULL && strcmp(result.summary, expected) != 0))
        fprintf(stderr, "cache verify: `%s` gave `%s` (%s), wanted `%s`\n",
                source, result.summary, result.error,
                expected == NULL ? "" : expected);
    return ran && (expected == NULL || strcmp(result.summary, expected) == 0);
}

/* A class write behind the engine's back: no generation moves and no
   mutation is recorded. */
static bool cache_verify_plant_class(CacheVerifyPage *page, const char *id,
                                     const char *value)
{
    lxb_dom_node_t *node = test_reader_find_id(page->root, id);
    if (node == NULL) return false;
    document_style_quiet_begin();
    bool written = lxb_dom_element_set_attribute(
        lxb_dom_interface_element(node), (const lxb_char_t *) "class", 5,
        (const lxb_char_t *) value, strlen(value)) != NULL;
    document_style_quiet_end();
    return written;
}

#define CACHE_VERIFY_LEAVES_HTML \
    "<!doctype html><style>.leaf{color:rgb(0, 0, 0)}" \
    ".on .leaf{color:rgb(112, 0, 1)}</style><div id=host><div id=mid>" \
    "<p id=a class=leaf>a</p><p id=b class=leaf>b</p></div></div>"

/* The ring and the memo across a class change the bridge records. */
static int cache_verify_case_style_clean(CacheVerifyPage *page)
{
    CHECK(cache_verify_run(page,
        "pocSummary=[read('a','color'),read('a','color'),read('b','color'),"
        "read('a','color')].join('|')",
        "rgb(0, 0, 0)|rgb(0, 0, 0)|rgb(0, 0, 0)|rgb(0, 0, 0)"));
    CHECK(cache_verify_run(page,
        "document.getElementById('host').className='on';"
        "pocSummary=[read('a','color'),read('a','color'),read('b','color'),"
        "read('a','color')].join('|')",
        "rgb(112, 0, 1)|rgb(112, 0, 1)|rgb(112, 0, 1)|rgb(112, 0, 1)"));
    return 0;
}

/* The memo keeps `a`'s style across a class write nothing reports. */
static int cache_verify_case_memo_miss(CacheVerifyPage *page)
{
    CHECK(cache_verify_run(page, "pocSummary=read('a','color')",
                           "rgb(0, 0, 0)"));
    CHECK(cache_verify_plant_class(page, "host", "on"));
    CHECK(cache_verify_run(page, "pocSummary=read('a','color')",
                           "rgb(0, 0, 0)"));
    return 0;
}

/* So does the ring: `b` takes the memo, then `a` is read from its entry. */
static int cache_verify_case_ring_miss(CacheVerifyPage *page)
{
    CHECK(cache_verify_run(page,
        "pocSummary=[read('a','color'),read('b','color')].join('|')",
        "rgb(0, 0, 0)|rgb(0, 0, 0)"));
    CHECK(cache_verify_plant_class(page, "host", "on"));
    CHECK(cache_verify_run(page, "pocSummary=read('a','color')",
                           "rgb(0, 0, 0)"));
    return 0;
}

#define CACHE_VERIFY_GEOMETRY_HTML \
    "<!doctype html><style>body{margin:0}#root{width:400px;padding:0 5%}" \
    ".col{padding:0 10% 0 4%}" \
    ".leaf{width:50%;height:7px;padding:1px 10% 2px 5%}</style>" \
    "<div id=root><div class=col id=col><div class=leaf id=a></div>" \
    "<div class=leaf id=b></div><div class=leaf id=c></div></div></div>"
#define CACHE_VERIFY_GEOMETRY_READ \
    "pocSummary=['a','b','c','a','b','c'].map(id=>" \
    "read(id,'paddingLeft')+read(id,'width')).join('|')"

/* Used-geometry reads answered from the records equal the walk. */
static int cache_verify_case_geometry_clean(CacheVerifyPage *page)
{
    CHECK(cache_verify_run(page, CACHE_VERIFY_GEOMETRY_READ, NULL));
    CHECK(page->bridge->computed_style_cache.geometry_hits != 0);
    return 0;
}

/* Records stored with the right padding as the left one too (a host
   fault): the widths a read takes from them no longer equal the walk's. */
static int cache_verify_case_geometry_miss(CacheVerifyPage *page)
{
    tilefinch_test_faults()->geometry_record_mirrors_padding = true;
    bool read = cache_verify_run(page, CACHE_VERIFY_GEOMETRY_READ, NULL);
    tilefinch_test_faults()->geometry_record_mirrors_padding = false;
    CHECK(read);
    CHECK(page->bridge->computed_style_cache.geometry_hits != 0);
    return 0;
}

#define CACHE_VERIFY_CONTAINER_HTML \
    "<!doctype html><style>#box{container-type:inline-size;width:250px}" \
    "@container (min-width:100px){.q{border-top-color:rgb(1, 2, 3)}}" \
    "</style><div id=box><div id=x class=q><span id=y>y</span></div></div>" \
    "<div id=z>z</div>"

/* The container states' signature, kept for one container generation. */
static int cache_verify_case_signature_clean(CacheVerifyPage *page)
{
    CHECK(cache_verify_run(page,
        "pocSummary=[read('x','borderTopColor'),read('y','color'),"
        "read('z','color'),read('x','borderTopColor')].join('|')",
        "rgb(1, 2, 3)|rgb(0, 0, 0)|rgb(0, 0, 0)|rgb(1, 2, 3)"));
    return 0;
}

static int cache_verify_case_signature_miss(CacheVerifyPage *page)
{
    CHECK(cache_verify_run(page, "pocSummary=read('x','borderTopColor')",
                           "rgb(1, 2, 3)"));
    page->bridge->computed_style_container_signature ^= 1u;
    CHECK(cache_verify_run(page, "pocSummary=read('y','color')",
                           "rgb(0, 0, 0)"));
    return 0;
}

#define CACHE_VERIFY_ANCESTORS_HTML \
    "<!doctype html><style>.panel{opacity:1;transition:opacity 40ms}" \
    "</style><div id=host><div id=a class=panel>a</div>" \
    "<div id=b class=panel>b</div></div>"
#define CACHE_VERIFY_SNAPSHOT(id) \
    "pocSummary=String(!!__tilefinchTransitionSnapshot(" \
    "document.getElementById('" id "').__handle,['opacity'],false,false))"

/* Whether an element's ancestors render, kept for its siblings. */
static int cache_verify_case_ancestors_clean(CacheVerifyPage *page)
{
    CHECK(cache_verify_run(page, CACHE_VERIFY_SNAPSHOT("a"), "true"));
    CHECK(cache_verify_run(page, CACHE_VERIFY_SNAPSHOT("b"), "true"));
    return 0;
}

static int cache_verify_case_ancestors_miss(CacheVerifyPage *page)
{
    CHECK(cache_verify_run(page, CACHE_VERIFY_SNAPSHOT("a"), "true"));
    CHECK(page->bridge->transition_ancestors_memo.parent
          == test_reader_find_id(page->root, "host"));
    page->bridge->transition_ancestors_memo.rendered =
        !page->bridge->transition_ancestors_memo.rendered;
    CHECK(cache_verify_run(page, CACHE_VERIFY_SNAPSHOT("b"), "true"));
    return 0;
}

#define CACHE_VERIFY_VARIABLES_HTML \
    "<!doctype html><style>#host{--c:rgb(1, 2, 3)}" \
    "#host.on{--c:rgb(9, 9, 9)}.leaf{color:var(--c)}</style>" \
    "<div id=host><div id=mid><p id=a class=leaf>a</p>" \
    "<p id=b class=leaf>b</p><p id=c class=leaf>c</p></div></div>"

/* The var() lease across reads, and across a class change the bridge
   records on the element that declares the property. */
static int cache_verify_case_lease_clean(CacheVerifyPage *page)
{
    CHECK(cache_verify_run(page,
        "pocSummary=[read('a','color'),read('b','color')].join('|')",
        "rgb(1, 2, 3)|rgb(1, 2, 3)"));
    CHECK(cache_verify_run(page,
        "document.getElementById('host').className='on';"
        "pocSummary=[read('a','color'),read('b','color'),read('c','color')]"
        ".join('|')", "rgb(9, 9, 9)|rgb(9, 9, 9)|rgb(9, 9, 9)"));
    return 0;
}

/* The lease keeps the value `mid` inherits across a class write nothing
   reports: `b`, resolved after it, is served the old one. */
static int cache_verify_case_lease_miss(CacheVerifyPage *page)
{
    CHECK(cache_verify_run(page, "pocSummary=read('a','color')",
                           "rgb(1, 2, 3)"));
    CHECK(cache_verify_plant_class(page, "host", "on"));
    CHECK(cache_verify_run(page, "pocSummary=read('b','color')",
                           "rgb(1, 2, 3)"));
    return 0;
}

/* A layout build's var() table, begun and ended here around two leaves:
   clean as the page stands, and with the class write between them. */
static int cache_verify_table_case(CacheVerifyPage *page, bool plant)
{
    Stylesheet *sheet = &page->nav->page.stylesheet;
    lxb_dom_node_t *chain[5] = {
        page->root, test_reader_find_id(page->root, "host"),
        test_reader_find_id(page->root, "mid"),
        test_reader_find_id(page->root, "a"),
        test_reader_find_id(page->root, "b")
    };
    lxb_dom_node_t *body = chain[1] == NULL ? NULL : chain[1]->parent;
    CHECK(body != NULL && chain[2] != NULL && chain[3] != NULL
          && chain[4] != NULL);
    CHECK(style_variable_cache_begin(sheet, page->nav->budget));
    ComputedStyle html = style_for_node(sheet, chain[0], NULL);
    ComputedStyle outer = style_for_node(sheet, body, &html);
    ComputedStyle host = style_for_node(sheet, chain[1], &outer);
    ComputedStyle mid = style_for_node(sheet, chain[2], &host);
    ComputedStyle first = style_for_node(sheet, chain[3], &mid);
    CHECK(!plant || cache_verify_plant_class(page, "host", "on"));
    ComputedStyle second = style_for_node(sheet, chain[4], &mid);
    style_variable_cache_end(sheet);
    CHECK(first.color == second.color);
    return 0;
}

static int cache_verify_case_table_clean(CacheVerifyPage *page)
{
    return cache_verify_table_case(page, false);
}

static int cache_verify_case_table_miss(CacheVerifyPage *page)
{
    return cache_verify_table_case(page, true);
}

#define CACHE_VERIFY_FONT_CHAIN_HTML \
    "<!doctype html><style>" \
    "@property --w{syntax:'<length>';inherits:true;initial-value:0px}" \
    "#host{font-size:10px}#host.on{font-size:30px}" \
    ".comp{--w:2em}.leaf{width:var(--w)}</style>" \
    "<div id=host><div id=mid><div class=comp><p class=leaf id=a>a</p></div>" \
    "<div class=comp><p class=leaf id=b>b</p></div></div></div>"

/* Ancestor styles held for a registered length's font: the second
   component takes `mid`'s from the chain. */
static int cache_verify_case_font_chain_clean(CacheVerifyPage *page)
{
    CHECK(cache_verify_run(page,
        "pocSummary=[read('a','width'),read('b','width')].join('|')",
        "20px|20px"));
    return 0;
}

static int cache_verify_case_font_chain_miss(CacheVerifyPage *page)
{
    CHECK(cache_verify_run(page, "pocSummary=read('a','width')", "20px"));
    CHECK(cache_verify_plant_class(page, "host", "on"));
    CHECK(cache_verify_run(page, "pocSummary=read('b','width')", "20px"));
    return 0;
}

#define CACHE_VERIFY_NESTING_HTML \
    "<!doctype html><style>body{margin:0}:root{--s:0px}" \
    ".f{--o:calc(var(--s) + 10px)}" \
    ".m{--s:50px;--c:calc(var(--o) + 0px);--d2:var(--c)}" \
    ".x{--d1:var(--d2)}.y{--d0:var(--d1);padding-left:var(--d0)}" \
    ".z{padding-left:var(--c)}</style><div class=f><div class=m>" \
    "<div class=x><div class=y id=deep>deep</div></div>" \
    "<div class=z id=shallow><div id=inner>shallow</div></div>" \
    "<div class=z id=other>other</div></div></div>"

/* `--c` is declared on .m from `--o`, which .f declares from the `--s` it
   sees (0px, not .m's 50px): 10px wherever it is used. #deep reaches it
   through three more properties, so its expansion passes the nesting
   bound, where a declared value is substituted raw and its references
   expand where the expansion stands (.m: 60px). That value answers #deep
   alone: #shallow, resolved after it by the layout build and by the reads
   here, takes `--c` as declared. */
static int cache_verify_case_nesting_bound_clean(CacheVerifyPage *page)
{
    CHECK(cache_verify_run(page,
        "(()=>{const at=id=>document.getElementById(id)"
        ".getBoundingClientRect().left;"
        "pocSummary=String(at('inner')-at('shallow'))})()", "10"));
    CHECK(cache_verify_run(page,
        "read('deep','paddingLeft');"
        "pocSummary=[read('shallow','paddingLeft'),"
        "read('other','paddingLeft')].join('|')", "10px|10px"));
    return 0;
}

static void cache_verify_idle_listener(void *opaque,
                                       const lxb_dom_node_t *node)
{
    (void) opaque;
    (void) node;
}

/* A realm that finds every node-removal listener slot taken (the table is
   process-wide: document.c) keeps no ring. Its reads walk the chain and
   only the memo serves: values still follow a class change, a removal and
   a reinsertion. */
static int cache_verify_case_no_listener_clean(CacheVerifyPage *page)
{
    static int slots[16];
    size_t taken = 0;
    for (size_t i = 0; i < sizeof(slots) / sizeof(slots[0]); i++)
        taken += document_node_removal_listen(cache_verify_idle_listener,
                                              &slots[i]) ? 1u : 0u;
    bool read = cache_verify_run(page,
        "(()=>{const a=document.getElementById('a'),"
        "host=document.getElementById('host'),"
        "seen=[read('a','color'),read('a','color'),read('b','color')];"
        "host.className='on';seen.push(read('a','color'),read('a','color'));"
        "a.remove();seen.push(getComputedStyle(a).color);"
        "document.body.appendChild(a);seen.push(read('a','color'));"
        "pocSummary=seen.join('|')})()",
        "rgb(0, 0, 0)|rgb(0, 0, 0)|rgb(0, 0, 0)|rgb(112, 0, 1)|"
        "rgb(112, 0, 1)||rgb(0, 0, 0)");
    bool ringless = page->bridge->computed_style_cache.entries == NULL
        && !page->bridge->computed_style_cache.removal_listening;
    for (size_t i = 0; i < sizeof(slots) / sizeof(slots[0]); i++)
        document_node_removal_unlisten(cache_verify_idle_listener, &slots[i]);
    CHECK(taken != 0 && read && ringless);
    return 0;
}

/* A chain longer than a walk takes: the walk resolves its top without a
   parent style unless the ring holds an ancestor resolved from the whole
   chain, so a served style and a fresh walk can differ with nothing stale.
   The checkers leave such a node unjudged; shallower ones still check. */
static int cache_verify_case_deep_chain_clean(CacheVerifyPage *page)
{
    CHECK(cache_verify_run(page,
        "(()=>{let at=document.getElementById('mid');"
        "for(let i=1;i<=80;i++){at=at.appendChild("
        "document.createElement('div'));if(i==40)at.id='half'}at.id='deep';"
        "pocSummary=[read('half','color'),read('deep','color'),"
        "read('b','color'),read('deep','color'),read('deep','color'),"
        "read('a','color'),read('a','color')].join('|')})()",
        "rgb(0, 0, 9)|rgb(0, 0, 9)|rgb(0, 0, 0)|rgb(0, 0, 9)|rgb(0, 0, 9)|"
        "rgb(0, 0, 0)|rgb(0, 0, 0)"));
    CHECK(cache_verify_run(page,
        "document.getElementById('host').className='on';"
        "pocSummary=[read('half','color'),read('deep','color'),"
        "read('b','color'),read('deep','color'),read('a','color'),"
        "read('a','color')].join('|')",
        "rgb(112, 0, 1)|rgb(112, 0, 1)|rgb(0, 0, 0)|rgb(112, 0, 1)|"
        "rgb(0, 0, 0)|rgb(0, 0, 0)"));
    return 0;
}

/* `caches`: the checkers a clean case must exercise without a difference,
   or the ones a planted case must make report. */
int test_cache_verify_cases(void)
{
    static const struct {
        const char *name;
        const char *html;
        int (*run)(CacheVerifyPage *page);
        const char *expect;
        const char *caches;
    } cases[] = {
        { "style-clean", CACHE_VERIFY_LEAVES_HTML,
          cache_verify_case_style_clean, "clean", "ring,memo" },
        { "memo-miss", CACHE_VERIFY_LEAVES_HTML,
          cache_verify_case_memo_miss, "miss", "memo" },
        { "ring-miss", CACHE_VERIFY_LEAVES_HTML,
          cache_verify_case_ring_miss, "miss", "ring" },
        { "geometry-clean", CACHE_VERIFY_GEOMETRY_HTML,
          cache_verify_case_geometry_clean, "clean", "geometry" },
        { "geometry-miss", CACHE_VERIFY_GEOMETRY_HTML,
          cache_verify_case_geometry_miss, "miss", "geometry" },
        { "signature-clean", CACHE_VERIFY_CONTAINER_HTML,
          cache_verify_case_signature_clean, "clean",
          "container-signature" },
        { "signature-miss", CACHE_VERIFY_CONTAINER_HTML,
          cache_verify_case_signature_miss, "miss", "container-signature" },
        { "ancestors-clean", CACHE_VERIFY_ANCESTORS_HTML,
          cache_verify_case_ancestors_clean, "clean", "ancestors" },
        { "ancestors-miss", CACHE_VERIFY_ANCESTORS_HTML,
          cache_verify_case_ancestors_miss, "miss", "ancestors" },
        { "lease-clean", CACHE_VERIFY_VARIABLES_HTML,
          cache_verify_case_lease_clean, "clean", "variable-lease" },
        { "lease-miss", CACHE_VERIFY_VARIABLES_HTML,
          cache_verify_case_lease_miss, "miss", "variable-lease" },
        { "table-clean", CACHE_VERIFY_VARIABLES_HTML,
          cache_verify_case_table_clean, "clean", "variables" },
        { "table-miss", CACHE_VERIFY_VARIABLES_HTML,
          cache_verify_case_table_miss, "miss", "variables" },
        { "font-chain-clean", CACHE_VERIFY_FONT_CHAIN_HTML,
          cache_verify_case_font_chain_clean, "clean", "font-chain" },
        { "font-chain-miss", CACHE_VERIFY_FONT_CHAIN_HTML,
          cache_verify_case_font_chain_miss, "miss", "font-chain" },
        { "nesting-bound-clean", CACHE_VERIFY_NESTING_HTML,
          cache_verify_case_nesting_bound_clean, "clean", "variable-lease" },
        { "no-listener-clean", CACHE_VERIFY_LEAVES_HTML,
          cache_verify_case_no_listener_clean, "clean", "memo" },
        { "deep-chain-clean",
          "<!doctype html><style>html{color:rgb(0, 0, 9)}"
          ".leaf{color:rgb(0, 0, 0)}#host.on{color:rgb(112, 0, 1)}</style>"
          "<div id=host><div id=mid><p id=a class=leaf>a</p>"
          "<p id=b class=leaf>b</p></div></div>",
          cache_verify_case_deep_chain_clean, "clean", "ring,memo" }
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        CacheVerifyPage page;
        cache_verify_report();
        int verdict = cache_verify_open(&page, cases[i].html)
            ? cases[i].run(&page) : 2;
        cache_verify_close(&page);
        cache_verify_report();
        fprintf(stderr, "cache-verify-case %s expect=%s caches=%s "
                "verdict=%d\n", cases[i].name, cases[i].expect,
                cases[i].caches, verdict);
    }
    return 0;
}

/* What a page's scripts and the reader see of navigation, scrolling and
   geometry. Every expected value is what a desktop browser reports. */

#define PAGE_BEHAVIOUR_HEAD \
    "<!doctype html><meta name=viewport content='width=device-width'>"

#include "tilefinch/pixel_math.h"
#include "variable_font_fixture.inc"

/* Whether the pages of the next engines load what they name. */
static bool page_behaviour_resources;

static BrowserEngine *page_behaviour_engine(const char *html)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 24u * MIB;
    config.javascript.enabled = true;
    config.javascript.document_scripts_enabled = true;
    config.resources.enabled = page_behaviour_resources;
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(&config, error,
                                                  sizeof(error));
    if (engine == NULL) return NULL;
    if (!browser_engine_commit_html(engine, "https://behaviour.test/page",
                                    html, strlen(html), true)) {
        fprintf(stderr, "page behaviour: commit refused (%s)\n",
                browser_engine_last_error(engine));
        browser_engine_destroy(engine);
        return NULL;
    }
    return engine;
}

static void page_behaviour_run(BrowserEngine *engine, unsigned frames)
{
    for (unsigned i = 0; i < frames; i++)
        (void) browser_engine_advance_runtime(engine, 16u, 8u, NULL);
}

static void page_behaviour_load(BrowserEngine *engine, unsigned frames)
{
    NavigationSession *nav = browser_engine_navigation(engine);
    for (unsigned i = 0; i < frames; i++) {
        page_behaviour_run(engine, 1);
        if (navigation_background_resources_pending(nav))
            (void) navigation_run_background_resources(nav);
        usleep(1000);
    }
}

static bool page_behaviour_is(BrowserEngine *engine, const char *expression,
                              const char *expected)
{
    NavigationSession *nav = browser_engine_navigation(engine);
    char source[1024];
    int n = snprintf(source, sizeof(source),
                     "globalThis.pocSummary=String(%s)", expression);
    if (n < 0 || (size_t) n >= sizeof(source)) return false;
    bool ok = script_runtime_evaluate_diagnostic(
        nav->page.runtime, source, "<page-behaviour>",
        &nav->page.script_result);
    if (ok && strcmp(nav->page.script_result.summary, expected) == 0)
        return true;
    fprintf(stderr, "page behaviour: %s\n  is \"%s\" (%s), not \"%s\"\n",
            expression, nav->page.script_result.summary,
            nav->page.script_result.error, expected);
    return false;
}

static int page_behaviour_scroll(BrowserEngine *engine)
{
    return navigation_current(browser_engine_navigation(engine))->scroll_y;
}

/* overflow:hidden on the viewport stops the reader while the layer it is
   for covers the page; it never stops script, and hiding one axis or having
   no layer to close leaves the page readable. */
static int test_page_scroll_lock(void)
{
    puts("test: a covered page with a locked viewport does not scroll");
    BrowserEngine *engine = page_behaviour_engine(
        PAGE_BEHAVIOUR_HEAD "<style>body{margin:0}main{height:3000px}"
        "#veil{position:fixed;inset:0;background:#000a}</style>"
        "<body><main>text</main><div id=veil>dialog</div>");
    CHECK(engine != NULL && browser_engine_render_frame(engine, NULL));
    NavigationSession *nav = browser_engine_navigation(engine);
    CHECK(browser_engine_scroll_by(engine, 100)
          && page_behaviour_scroll(engine) == 100);
    static const struct { const char *style; bool locked; } cases[] = {
        {"document.body.style.overflow='hidden'", true},
        {"(document.body.style.overflow='',"
         "document.documentElement.style.overflow='hidden')", true},
        {"document.documentElement.style.overflow='clip visible'", false},
        {"(document.documentElement.style.overflow='',"
         "document.body.style.overflowX='hidden')", false},
        {"(document.body.style.overflow='hidden',veil.style.opacity=0)", false},
        {"(veil.remove(),0)", false},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        CHECK(script_runtime_evaluate_diagnostic(
                  nav->page.runtime, cases[i].style, "<lock>",
                  &nav->page.script_result)
              && navigation_relayout(nav)
              && navigation_set_scroll(nav, 100));
        (void) browser_engine_scroll_by(engine, 50);
        if ((page_behaviour_scroll(engine) == 100) != cases[i].locked)
            fprintf(stderr, "scroll lock case %zu: scroll %d\n", i,
                    page_behaviour_scroll(engine));
        CHECK((page_behaviour_scroll(engine) == 100) == cases[i].locked);
        if (cases[i].locked) {
            CHECK(browser_engine_scroll_to_edge(engine, true)
                  && page_behaviour_scroll(engine) == 100);
            CHECK(page_behaviour_is(engine, "(scrollTo(0,70),scrollY)", "70"));
        }
    }
    browser_engine_destroy(engine);
    return 0;
}

/* Content that grows above the screen does not move what is being read. */
static int test_page_scroll_anchoring(void)
{
    puts("test: a change above the screen keeps the reader's place");
    static const struct {
        const char *style;
        int scroll;
        const char *change;
        int expected;
    } cases[] = {
        {"", 600, "ad.style.height='90px'", 680},
        {"", 600, "ad.remove()", 590},
        {"", 0, "ad.style.height='90px'", 0},
        {"", 600, "after.style.height='90px'", 600},
        {"body{overflow-anchor:none}", 600, "ad.style.height='90px'", 600},
        {"", 600, "(ad.style.height='90px',scrollTo(0,640))", 640},
        /* A row put elsewhere, new rows, a transform, or a bar that leaves
           the flow is no reason to move. */
        {"", 600, "[...list.children].reverse().forEach(r=>list.append(r))",
         600},
        {"", 600, "(list.innerHTML='<b>new</b>'+list.innerHTML,0)", 600},
        {"#ad.on~#list{transform:translateY(40px)}", 600, "ad.className='on'",
         600},
        {"#ad{height:80px!important}#ad.on{position:fixed}", 600,
         "ad.className='on'", 600},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        char html[1024];
        snprintf(html, sizeof(html),
                 PAGE_BEHAVIOUR_HEAD "<style>body{margin:0}p{margin:0;height:50px}"
                 "%s</style><body><div id=ad style='height:10px'></div>"
                 "<div id=list></div><div id=after></div><script>"
                 "for(let i=0;i<60;i++)list.append(Object.assign("
                 "document.createElement('p'),{textContent:'row '+i}))"
                 "</script>", cases[i].style);
        BrowserEngine *engine = page_behaviour_engine(html);
        CHECK(engine != NULL);
        NavigationSession *nav = browser_engine_navigation(engine);
        CHECK(navigation_relayout(nav)
              && navigation_set_scroll(nav, cases[i].scroll));
        CHECK(script_runtime_evaluate_diagnostic(
                  nav->page.runtime, cases[i].change, "<anchor>",
                  &nav->page.script_result));
        page_behaviour_run(engine, 4);
        if (page_behaviour_scroll(engine) != cases[i].expected)
            fprintf(stderr, "scroll anchoring case %zu: scroll %d\n", i,
                    page_behaviour_scroll(engine));
        CHECK(page_behaviour_scroll(engine) == cases[i].expected);
        browser_engine_destroy(engine);
    }
    return 0;
}

/* Scroll containers: where script, new content and sticky boxes rest. */
static int test_page_scroller_positions(void)
{
    puts("test: scroll containers snap, keep their place and pin their boxes");
    static const struct {
        const char *body, *before, *test, *expected;
    } cases[] = {
        {"<style>#s{display:flex;width:200px;scroll-snap-type:x mandatory}"
         "#s i{flex:0 0 200px;height:20px;scroll-snap-align:start}</style>"
         "<div id=s><i></i><i></i><i></i></div>",
         "(s.scrollLeft=90,r=s.scrollLeft,s.scrollLeft=110,"
         "r+=','+s.scrollLeft,s.prepend(document.createElement('i')),0)",
         "r+','+s.scrollLeft", "0,200,400"},
        {"<style>#s{display:flex;width:200px;scroll-snap-type:x proximity}"
         "#s i{flex:0 0 200px;height:20px;scroll-snap-align:start}</style>"
         "<div id=s><i></i><i></i></div>", "0",
         "(s.scrollLeft=30,r=s.scrollLeft,s.scrollLeft=100,"
         "r+','+s.scrollLeft)", "0,100"},
        {"<div id=s><p>a<p>b<p>c<p>d</div>",
         "(s.scrollTop=60,s.prepend(document.createElement('p')),0)",
         "s.scrollTop", "110"},
        /* Content that no longer reaches a position moves the box for
           good. */
        {"<div id=s><p>a<p>b<p>c<p>d</div>",
         "(s.scrollTop=100,h=s.innerHTML,s.innerHTML='',s.scrollTop,"
         "s.innerHTML=h,0)", "s.scrollTop", "0"},
        {"<div id=s style='display:flex;flex-direction:column-reverse'>"
         "<p>a<p>b<p>c<p>d</div><style>p{flex:none}</style>",
         "(r=s.scrollTop,s.scrollTop=-50,r+=','+s.scrollTop,s.scrollTop=50,"
         "r+=','+s.scrollTop+','+s.scrollHeight,0)", "r", "0,-50,0,200"},
        /* A sticky box straight inside a scroller, in its padding box. */
        {"<div id=s style='padding:7px'><b id=t style='display:block;"
         "position:sticky;top:0;height:10px'></b><p>a<p>b<p>c<p>d</div>",
         "(s.scrollTop=150,0)", "t.getBoundingClientRect().y", "7"},
        {"<div id=s style='width:100px'><table style='border-spacing:0;"
         "width:300px'><thead style='position:sticky;top:0'><tr><td id=t "
         "style='height:10px'><tbody><tr><td id=c style='position:sticky;"
         "left:0;width:20px;height:300px'><td id=e style='position:sticky;"
         "right:0;width:20px'></table></div>",
         "(s.scrollTop=150,s.scrollLeft=60,0)",
         "[t.getBoundingClientRect().y,c.getBoundingClientRect().x,"
         "e.getBoundingClientRect().right]", "0,0,100"},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        char html[1536];
        snprintf(html, sizeof(html),
                 PAGE_BEHAVIOUR_HEAD "<style>body{margin:0}p{margin:0;"
                 "height:50px}td{padding:0}#s{height:100px;overflow:auto}"
                 "</style><body>%s<script>var r,h;</script>", cases[i].body);
        BrowserEngine *engine = page_behaviour_engine(html);
        CHECK(engine != NULL);
        NavigationSession *nav = browser_engine_navigation(engine);
        CHECK(navigation_relayout(nav)
              && script_runtime_evaluate_diagnostic(
                     nav->page.runtime, cases[i].before, "<scroller>",
                     &nav->page.script_result));
        page_behaviour_run(engine, 4);
        CHECK(page_behaviour_is(engine, cases[i].test, cases[i].expected));
        browser_engine_destroy(engine);
    }
    return 0;
}

/* Same-document navigation, smooth scrolling and scrollIntoView. */
static int test_page_script_scrolling(void)
{
    puts("test: fragments, smooth scrolls and scrollIntoView arrive");
    BrowserEngine *engine = page_behaviour_engine(
        PAGE_BEHAVIOUR_HEAD "<style>body{margin:0}main{height:900px}</style>"
        "<body><main>text</main><h2 id=part>Part</h2><main>text</main>"
        "<script>var seen=[];addEventListener('popstate',"
        "()=>seen.push('pop'+scrollY));addEventListener('hashchange',"
        "()=>seen.push('hash'));part.style.margin=0;</script>");
    CHECK(engine != NULL);
    CHECK(page_behaviour_is(engine, "(location.hash='part',location.hash)",
                            "#part"));
    page_behaviour_run(engine, 4);
    CHECK(page_behaviour_is(engine, "seen.join()+scrollY",
                            "pop0,hash900"));
    CHECK(strcmp(navigation_current(browser_engine_navigation(engine))->url,
                 "https://behaviour.test/page#part") == 0);
    CHECK(page_behaviour_is(
        engine, "(scrollTo({top:300,behavior:'smooth'}),scrollY!==300)",
        "true"));
    page_behaviour_run(engine, 90);
    CHECK(page_behaviour_is(engine, "scrollY", "300"));
    CHECK(page_behaviour_is(
        engine, "(part.scrollIntoView({block:'end'}),Math.round("
                "part.getBoundingClientRect().bottom)-innerHeight)", "0"));
    CHECK(page_behaviour_is(
        engine, "(part.scrollIntoView(),part.getBoundingClientRect().y)",
        "0"));
    CHECK(page_behaviour_is(
        engine, "document.documentElement.getBoundingClientRect().y"
                "+document.body.getBoundingClientRect().y", "-1800"));
    browser_engine_destroy(engine);
    return 0;
}

/* One expression on one page each. */
static int test_page_corner_answers(void)
{
    puts("test: forms, dialogs, named elements and selectors at their edges");
    static const struct { const char *body, *test, *expected; } cases[] = {
        /* A shrunk column item stops at its declared height. */
        {"<div style='display:flex;flex-direction:column;height:100px'>"
         "<div id=a style='height:100%'><p>a<p>a<p>a<p>a</div>"
         "<div id=b style='flex:none'>b</div></div>",
         "a.offsetHeight+','+b.offsetTop", "100,100"},
        /* Moving a modal dialog leaves the page usable. */
        {"<dialog id=d>d</dialog><button id=b>b</button><div id=to></div>",
         "(d.showModal(),to.append(d),b.focus(),d.open+','+d.matches(':modal')"
         "+','+document.activeElement.id)", "true,false,b"},
        {"<div popover id=d>d</div><div id=to></div>",
         "(d.showPopover(),to.append(d),d.matches(':popover-open'))", "false"},
        /* New content is no removal; content that goes, or a move that
           keeps its state, is told apart. */
        {"<div popover id=d>d</div><dialog id=m><p id=p>p</dialog>",
         "(o=e=>+e.matches(':popover-open'),d.showPopover(),"
         "d.innerHTML='x',r=[o(d)],d.textContent='y',r.push(o(d)),"
         "m.showModal(),m.innerHTML='z',r.push(+m.matches(':modal')),r+'')",
         "1,1,1"},
        {"<div id=w><div popover id=d>d</div></div>"
         "<div id=v><div popover id=e>e</div></div><div id=to></div>",
         "(o=e=>+e.matches(':popover-open'),k=d,k.showPopover(),"
         "w.textContent='',to.append(k),r=[o(k)],k.togglePopover(),r.push(o(k)),"
         "e.showPopover(),to.moveBefore(e,null),r.push(o(e)),r+'')",
         "0,1,1"},
        /* A disabled fieldset spares its first legend only: a new one moves
           the answers of what the other holds. (Read a color first: a width
           lays out.) */
        {"<style>input{color:rgb(0,0,1);width:20px;padding:0;border:0}"
         "input:disabled{color:rgb(0,0,2);width:80px}</style><fieldset "
         "disabled id=f><legend id=l><div><p><input id=i></p></div></legend>"
         "</fieldset>",
         "(w=()=>getComputedStyle(i).color.slice(-2,-1)+i.offsetWidth,r=[w()],"
         "n=f.insertBefore(document.createElement('legend'),l),r.push(w()),"
         "n.remove(),r.push(w()),r+'')",
         "120,280,120"},
        /* A select whose chosen option goes, comes back or moves away. */
        {"<style>option{color:rgb(0,0,1)}option:checked{color:rgb(0,0,2)}<"
         "/style><select id=s><option id=a selected>a<option id=b>b<option"
         " id=c>c</select><select id=t></select>",
         "(x=a,k=e=>getComputedStyle(e).color.slice(-2,-1),r=[k(b)],x.remo"
         "ve(),r.push(k(b)),s.insertBefore(x,b),r.push(k(b)),t.append(x),r"
         ".push(k(b)),r+'')",
         "1,2,1,2"},
        /* Peer option:checked updates through textContent, disabled/selected
           attributes, and non-optgroup wrappers inside <select>. Chromium
           keeps a default choice that is disabled later: its fourth is 1. */
        {"<style>option{color:rgb(0,0,1)}"
         "option:checked{color:rgb(0,0,2)}</style>"
         "<select id=s1><optgroup id=g><option id=a1 selected>a</option>"
         "</optgroup><option id=b1>b</option></select>"
         "<select id=s2><option id=a2>a</option><option id=b2>b</option></select>"
         "<select id=s3><div id=w><option id=a3 selected>a</option></div>"
         "<option id=b3>b</option></select>",
         "(k=e=>getComputedStyle(e).color.slice(-2,-1),"
         "r=[k(b1)],g.textContent='',r.push(k(b1)),"
         "r.push(k(b2)),a2.setAttribute('disabled',''),r.push(k(b2)),"
         "r.push(k(b3)),a3.remove(),r.push(k(b3)),r+'')",
         "1,2,1,2,1,2"},
        /* :has() with :checked across optgroups and :read-only inside a
           disabled fieldset's legend. */
        {"<style>.box{width:20px}.box:has(#b:checked),.box:has(#i:read-only)"
         "{width:80px}</style>"
         "<div id=d1 class=box><select><optgroup id=g1><option id=a selected>"
         "a</option></optgroup><optgroup id=g2><option id=b>b</option>"
         "</optgroup></select></div>"
         "<div id=d2 class=box><fieldset disabled id=f><legend id=l>"
         "<input id=i></legend></fieldset></div>",
         "(r=[d1.offsetWidth],a.remove(),r.push(d1.offsetWidth),"
         "r.push(d2.offsetWidth),f.insertBefore(document.createElement('legend'),l),"
         "r.push(d2.offsetWidth),r+'')",
         "20,80,20,80"},
        /* Slotted light-DOM elements keep shadow-wrapper inheritance after
           focus moves (must not bypass the flat tree). */
        {"<button id=btn>go</button><div id=host><span id=slotted>hi</span></div>"
         "<script>host.attachShadow({mode:'open'}).innerHTML="
         "'<div style=\"color:rgb(0,0,7)\"><slot></slot></div>';</script>",
         "(r=[getComputedStyle(slotted).color.slice(-2,-1)],btn.focus(),"
         "r.push(getComputedStyle(slotted).color.slice(-2,-1)),r+'')",
         "7,7"},
        /* A drop-down's default choice stays when it becomes a list. */
        {"<select id=s><option>a<option>b</select><select id=t><option>a<o"
         "ption>b</select><select id=u><option>a<option>b</select>",
         "(q=e=>[...e.options].map(o=>+o.selected).join('')+e.selectedInde"
         "x,s.multiple=true,t.size=4,u.selectedIndex=-1,u.multiple=true,r="
         "[q(s),q(t),q(u)],s.multiple=false,r.push(q(s)),r+'')",
         "100,100,00-1,100"},
        /* Transforms an animation ends on, whatever else the sheet sets. */
        {"<style>@keyframes k{to{scale:2}}#a{width:10px;height:10px;"
         "animation:k 0s forwards}</style><div id=a></div>",
         "a.getBoundingClientRect().width", "20"},
        {"<style>@keyframes k{to{scale:2}}#a{width:10px;height:10px;"
         "animation:k 0s forwards}u{rotate:3deg}</style><div id=a></div>",
         "a.getBoundingClientRect().width", "20"},
        /* Counting reads a slotted element's style before layout does. */
        {"<style>#c{counter-increment:n}#c::before{content:counter(n)}"
         "</style><p id=c></p><div id=h><p id=t style='margin:0'>x</p></div>",
         "(h.attachShadow({mode:'open'}).innerHTML='<div style=\"font-size:"
         "40px;line-height:1\"><slot></slot></div>',t.offsetHeight)", "40"},
        /* What a control's own attributes say about it, read from above. */
        {"<style>i{color:lime}i:has(:indeterminate){color:red}"
         "b{color:lime}b:has(:invalid){color:red}"
         "u{color:lime}u:has(:out-of-range){color:red}</style>"
         "<i id=i><progress id=p></progress></i>"
         "<b id=b><input id=n type=number value=5></b>"
         "<u id=u><input id=q type=number value=5></u>",
         "(c=e=>+(getComputedStyle(e).color==='rgb(255, 0, 0)'),"
         "r=[c(i)+c(b)+c(u)],p.setAttribute('value','.5'),r.push(c(i)),"
         "n.setAttribute('max','3'),r.push(c(b)),n.type='text',r.push(c(b)),"
         "q.setAttribute('min','7'),r.push(c(u)),r+'')", "1,0,1,0,1"},
        /* Ids are window properties once in the document's own tree. */
        {"<div id=a></div>",
         "(t=document.createElement('div'),t.innerHTML='<i id=late></i>',"
         "r='late' in window,a.append(t),r+','+(late.id)+','+("
         "a.attachShadow({mode:'open'}).innerHTML='<i id=deep></i>',"
         "'deep' in window))", "false,late,false"},
        {"<div id=a></div>",
         "(t=document.createElement('div'),t.innerHTML=[...Array(300).keys()]"
         ".map(i=>'<i id=n'+i+'></i>').join(''),a.innerHTML='<i id=x></i>',"
         "x.id)", "x"},
        /* A click that never reaches the link does not follow it. */
        {"<a href='#z'><b id=b>b</b></a>",
         "(b.dispatchEvent(new MouseEvent('click')),r=location.hash,"
         "b.dispatchEvent(new MouseEvent('click',{bubbles:true})),"
         "r+','+location.hash)", ",#z"},
        /* The whole radio group is required, and every reader follows. */
        {"<style>.s{color:red}form:valid .s{color:lime}"
         "input:invalid{color:red}input:valid{color:lime}</style>"
         "<form id=f><input type=radio name=g required id=a>"
         "<input type=radio name=g id=b><p class=s id=s>s</p></form>",
         "(c=e=>getComputedStyle(e).color.slice(4,7),r=c(s)+c(b),"
         "b.checked=true,r+=c(s)+c(b),b.remove(),r+c(s))",
         "255255" "0, 0, " "255"},
        /* The host as an option of :is(). */
        {"<div id=h class=on></div>",
         "(q=h.attachShadow({mode:'open'}),q.innerHTML='<style>"
         ":is(.no,:host) i{color:rgb(1,0,0)}"
         ":where(:host(.on)) b{color:rgb(2,0,0)}"
         ":is(.on,:host(.no)) u{color:rgb(3,0,0)}</style>"
         "<i>i</i><b>b</b><u>u</u>',[...q.querySelectorAll('i,b,u')]"
         ".map(e=>getComputedStyle(e).color[4]).join())", "1,2,0"},
        {"<style>q{quotes:none}</style><q id=a>x</q> <span id=b>x</span>",
         "a.offsetWidth===b.offsetWidth", "true"},
        {"<style>.a{background-clip:text}.b{background-color:transparent;"
         "background-image:linear-gradient(red,blue);background-size:auto;"
         "background-position:0 0;background-repeat:no-repeat  repeat}</style>"
         "<p id=p class='a b'>x</p>",
         "getComputedStyle(p).backgroundClip+','"
         "+getComputedStyle(p).backgroundRepeat+','"
         "+CSS.supports('background-repeat','repeat space')+','"
         "+CSS.supports('background-repeat','repeat-x repeat')",
         "text,repeat-y,true,false"},
        {"<ul style='list-style:none'><li><ol id=a style='list-style:revert'>"
         "<li>x</ol></ul>", "getComputedStyle(a).listStyleType", "decimal"},
        /* Values that pass to descendants, and the default sheet's. */
        {"<style>div{caption-side:bottom;text-align-last:right;"
         "accent-color:red}i{caption-side:unset;text-align-last:inherit;"
         "accent-color:inherit}</style><div><i id=i>x</i><a id=a href=x>"
         "<b id=b>x</b></a></div><input id=t><button id=u>x</button>"
         "<table id=w cellspacing=5></table>",
         "(c=e=>getComputedStyle(e),[c(i).captionSide,c(i).textAlignLast,"
         "c(i).accentColor,c(t).accentColor,c(b).cursor,c(t).cursor,"
         "c(u).cursor,c(w).borderSpacing].join())",
         "bottom,right,rgb(255, 0, 0),auto,pointer,text,default,5px"},
        {"<style>input::-webkit-input-placeholder{color:rgb(1,2,3)}"
         "b{font:italic 30px/2 serif}#b{font:menu}</style>"
         "<input id=t placeholder=a><b id=b>x</b>",
         "(s=getComputedStyle(b),[getComputedStyle(t,'::placeholder').color,"
         "s.fontSize,s.lineHeight,s.fontStyle,s.fontWeight,"
         "CSS.supports('font','menux')].join())",
         "rgb(1, 2, 3),16px,normal,normal,400,false"},
        /* Markup past what a document may hold leaves the old children. */
        {"<div id=a><b>old</b></div>",
         "(()=>{try{a.innerHTML='<i>x</i>'.repeat(40000)}"
         "catch(e){return e.name+a.children.length}})()", "Error1"},
        {"<div id=a><b>old</b></div>",
         "(()=>{a.innerHTML='<i>x</i>'.repeat(20000);"
         "try{a.innerHTML+='<i>x</i>'.repeat(20000)}"
         "catch(e){return e.name+a.children.length}})()", "Error20000"},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        char html[1536];
        snprintf(html, sizeof(html), PAGE_BEHAVIOUR_HEAD "<body>%s",
                 cases[i].body);
        BrowserEngine *engine = page_behaviour_engine(html);
        CHECK(engine != NULL);
        if (!page_behaviour_is(engine, cases[i].test, cases[i].expected)) {
            fprintf(stderr, "corner case %zu: %s\n", i,
                    browser_engine_navigation(engine)
                        ->page.script_result.summary);
            CHECK(false);
        }
        page_behaviour_run(engine, 2);
        CHECK(browser_engine_navigation(engine)->page.loaded);
        browser_engine_destroy(engine);
    }
    return 0;
}

/* The flat tree decides inheritance, boxes and hit testing. */
static int test_page_shadow_geometry(void)
{
    puts("test: slotted, hidden and shadow elements report their own boxes");
    BrowserEngine *engine = page_behaviour_engine(
        PAGE_BEHAVIOUR_HEAD "<body style='margin:0;color:#010203'>"
        "<div id=host><b id=slotted>slotted</b></div>"
        "<div style='display:none'><div style='position:relative'>"
        "<i id=hidden>x</i></div><div id=inner></div></div>"
        "<p id=shown>shown</p><script>"
        "var s=host.attachShadow({mode:'open'});s.innerHTML="
        "'<style>:host .k{opacity:.5}@keyframes in{to{opacity:.25}}"
        ".a{animation:in .1s forwards}</style>"
        "<div class=k style=\"height:40px;color:#0a0b0c\"><slot></slot></div>"
        "<u class=a>u</u>';"
        "inner.attachShadow({mode:'open'}).innerHTML="
        "'<div style=\"height:40px\"></div>';</script>");
    CHECK(engine != NULL);
    page_behaviour_run(engine, 60);
    CHECK(page_behaviour_is(engine, "getComputedStyle(slotted).color",
                            "rgb(10, 11, 12)"));
    CHECK(page_behaviour_is(
        engine, "(s.querySelector('.k').style.color='#0d0e0f',"
                "getComputedStyle(slotted).color)", "rgb(13, 14, 15)"));
    CHECK(page_behaviour_is(engine,
        "[hidden,shown].map(e=>e.offsetParent&&e.offsetParent.localName)",
        ",body"));
    CHECK(page_behaviour_is(engine,
        "inner.getBoundingClientRect().height+'/'+inner.offsetHeight",
        "0/0"));
    CHECK(page_behaviour_is(engine,
        "s.elementsFromPoint(300,20).map(e=>e.className||e.localName)",
        "k,div,body,html"));
    CHECK(page_behaviour_is(engine,
        "document.elementFromPoint(300,20)===host"
        "&&s.elementFromPoint(300,20)===s.querySelector('.k')", "true"));
    CHECK(page_behaviour_is(engine,
        "s.querySelectorAll(':host .k,:host').length+' '"
        "+s.querySelectorAll('.k:is(*)').length", "1 1"));
    CHECK(page_behaviour_is(engine,
        "getComputedStyle(s.querySelector('.a')).opacity", "0.25"));
    browser_engine_destroy(engine);
    return 0;
}

/* Style text a page got slightly wrong, and what script reads of it. */
static int test_page_style_recovery(void)
{
    puts("test: broken nested rules, document transitions and font faces");
    BrowserEngine *engine = page_behaviour_engine(
        PAGE_BEHAVIOUR_HEAD "<style>@font-face{font-family:Face;src:url(a.woff2)}"
        "#before{color:#010203}"
        "#one{color:#040506;&:nosuch(((x){color:red}}"
        "#fade{opacity:1;transition:opacity 40ms}#fade.off{opacity:0}</style>"
        "<body><p id=before>a<p id=one>b<p id=two>c<p id=fade>d"
        "<style>#two{color:#070809;& b{color:red</style>"
        "<svg id=art width=20 height=20><rect id=box width=5 height=5>"
        "<animate id=grow attributeName=width to=20 dur=1s begin=indefinite "
        "fill=freeze></animate></rect></svg><script>var ended=0;"
        "document.addEventListener('transitionend',e=>ended+=e.propertyName)"
        "</script>");
    CHECK(engine != NULL);
    page_behaviour_run(engine, 4);
    CHECK(page_behaviour_is(engine,
        "[before,one,two].map(e=>getComputedStyle(e).color).join('/')",
        "rgb(1, 2, 3)/rgb(4, 5, 6)/rgb(7, 8, 9)"));
    CHECK(page_behaviour_is(engine,
        "document.fonts.size+[...document.fonts][0].family",
        "1Face"));
    CHECK(page_behaviour_is(engine, "(fade.className='off',ended)", "0"));
    page_behaviour_run(engine, 12);
    CHECK(page_behaviour_is(engine, "ended", "0opacity"));
    CHECK(page_behaviour_is(engine,
        "(grow.beginElement(),box.getAttributeNames().join())",
        "id,width,height"));
    CHECK(navigation_relayout(browser_engine_navigation(engine))
          && browser_engine_render_frame(engine, NULL));
    browser_engine_destroy(engine);
    return 0;
}

/* Names, events and style rules a script adds after the page is built. */
static int test_page_late_script(void)
{
    puts("test: late ids, page transitions and shadow keyframes");
    BrowserEngine *engine = page_behaviour_engine(
        PAGE_BEHAVIOUR_HEAD "<body><div id=box></div><div id=host></div>"
        "<script>var shows=[],root=host.attachShadow({mode:'open'});"
        "addEventListener('pageshow',e=>shows.push(e.persisted,"
        "e instanceof PageTransitionEvent,document.readyState));"
        "root.innerHTML='<style></style><b>x</b>'</script>");
    CHECK(engine != NULL);
    page_behaviour_run(engine, 4);
    CHECK(page_behaviour_is(engine, "shows", "false,true,complete"));
    CHECK(page_behaviour_is(engine,
        "(box.innerHTML='<i id=inner></i>',inner===box.firstChild)", "true"));
    CHECK(page_behaviour_is(engine,
        "(box.insertAdjacentHTML('beforeend','<i id=added></i>'),"
        "added===box.lastChild)", "true"));
    CHECK(page_behaviour_is(engine,
        "(s=root.firstChild.sheet,s.insertRule('@keyframes k{from{opacity:.25}"
        "to{opacity:.25}}'),s.insertRule('b{animation:k 9s infinite}',1),"
        "s.cssRules.length)", "2"));
    page_behaviour_run(engine, 4);
    CHECK(page_behaviour_is(engine,
        "getComputedStyle(root.lastChild).opacity", "0.25"));
    browser_engine_destroy(engine);
    return 0;
}

/* A page that waits for its fonts measures with them once it is told they
   are there, whether a rule or script brought them, and is always told. */
static int test_page_fonts(void)
{
    puts("test: a page is told when its text is laid out with its fonts");
    static const char head[] = PAGE_BEHAVIOUR_HEAD
        "<style>i{font:32px sans-serif}</style><body><i id=rule style="
        "'font-family:Rule,sans-serif'>AVAVAV</i><br><i id=own style="
        "'font-family:Made,sans-serif'>AVAVAV</i><br><i id=plain>AVAVAV</i>"
        "<script>const hex='";
    static const char script[] = "';const bytes=new Uint8Array(hex.length/2);"
        "for(let i=0;i<bytes.length;i++)"
        "bytes[i]=parseInt(hex.slice(i*2,i*2+2),16);"
        "const at=e=>e.getBoundingClientRect().width,"
        "fonts=document.fonts,seen=[],style=document.createElement('style');"
        "for(const type of ['loading','loadingdone','loadingerror'])"
        "fonts.addEventListener(type,e=>seen.push(type"
        "+e.fontfaces.map(f=>f.family+f.status+(at(rule)!==at(plain)))));"
        "style.textContent='@font-face{font-family:Rule;src:url(data:font/ttf;"
        "base64,'+btoa(String.fromCharCode(...bytes))+')}"
        "@font-face{font-family:Lost;src:url(nowhere.ttf)}';"
        "document.head.append(style);"
        "const made=new FontFace('Made',bytes,{weight:'400'});"
        "var before,ready='',asked='';"
        "onload=()=>{before=[...fonts][1].status;"
        "fonts.ready.then(()=>{ready+=at(rule)!==at(plain);fonts.add(made)});"
        "fonts.load('32px Lost').then(()=>{asked='came'},"
        "e=>{asked=e.name})}</script>";
    char *page = malloc(sizeof(head) + 2u * sizeof(variable_font_fixture)
                        + sizeof(script));
    CHECK(page != NULL);
    memcpy(page, head, sizeof(head) - 1u);
    char *out = page + sizeof(head) - 1u;
    for (size_t i = 0; i < sizeof(variable_font_fixture); i++, out += 2)
        snprintf(out, 3, "%02x", variable_font_fixture[i]);
    memcpy(out, script, sizeof(script));
    page_behaviour_resources = true;
    BrowserEngine *engine = page_behaviour_engine(page);
    page_behaviour_resources = false;
    free(page);
    CHECK(engine != NULL);
    NavigationSession *nav = browser_engine_navigation(engine);
    CHECK(nav->web_fonts_enabled);
    page_behaviour_load(engine, 400);
    CHECK(page_behaviour_is(engine, "before+ready", "unloadedtrue"));
    CHECK(page_behaviour_is(engine, "at(own)===at(rule)&&at(own)!==at(plain)",
                            "true"));
    CHECK(page_behaviour_is(engine, "asked", "NetworkError"));
    CHECK(page_behaviour_is(engine,
        "seen.filter(s=>s.includes('Rule')).join('|')",
        "loadingdoneRuleloadedtrue"));
    CHECK(page_behaviour_is(engine,
        "[...fonts].map(f=>f.family+f.status)",
        "Ruleloaded,Losterror,Madeloaded"));
    /* Taken out again, the text goes back. */
    CHECK(page_behaviour_is(engine, "fonts.delete(made)", "true"));
    page_behaviour_load(engine, 8);
    CHECK(page_behaviour_is(engine, "[own,rule].map(e=>at(e)===at(plain))",
                            "true,false"));
    browser_engine_destroy(engine);
    return 0;
}

typedef struct {
    uint16_t x, y;
    uint32_t color;
} PageBehaviourPixel;

static bool page_behaviour_shows(BrowserEngine *engine,
                                 const PageBehaviourPixel *expected,
                                 size_t count)
{
    if (!browser_engine_render_frame(engine, NULL)) return false;
    size_t pixels = 0;
    const uint16_t *frame = browser_engine_framebuffer(engine, &pixels);
    bool ok = frame != NULL && pixels >= 480u * 272u;
    for (size_t i = 0; ok && i < count; i++) {
        uint32_t color = expected[i].color;
        uint16_t pixel = frame[expected[i].y * 480u + expected[i].x];
        uint16_t wanted = tilefinch_rgb565_pack_u8(
            color >> 16, color >> 8 & 255u, color & 255u);
        if (pixel == wanted) continue;
        fprintf(stderr, "page behaviour: %u,%u is %04x, not %04x\n",
                expected[i].x, expected[i].y, pixel, wanted);
        ok = false;
    }
    return ok;
}

/* Looks that stand in tables beside the draw commands, and pictures whose
   shape the page changes. */
static int test_page_painted_looks(void)
{
#define PICTURE(size, color) "\"data:image/svg+xml,<svg xmlns='http://www.w3.org/" \
    "2000/svg' " size "><rect width='20' height='20' fill='" \
    color "'/></svg>\""
    static const char page[] = PAGE_BEHAVIOUR_HEAD
        "<style>body{margin:0;background:#fff;height:2000px}"
        "div,img{position:absolute;left:0;width:40px;height:20px}"
        "#a{top:0;background:linear-gradient(90deg,#f00 50%,#00f 0)}"
        ".k #a{background:linear-gradient(90deg,#0f0 50%,#f00 0)}"
        "#b{top:20px;background:#fff;mix-blend-mode:difference}"
        ".k #b{mix-blend-mode:multiply}"
        "#c{top:40px;width:20px;transform-origin:0 0;transform:scale(2,.5)}"
        "#d{top:80px;height:auto;width:80px}"
        "#d p{position:sticky;left:0;margin:0;height:20px;background:#00f}"
        "#e{position:fixed;inset:0;width:auto;height:auto;z-index:-1;"
        "background:url(" PICTURE("viewBox='0 0 20 20'", "red") ") center/cover}"
        "</style><div id=e></div><div id=a></div><div id=b></div>"
        "<img id=c src=" PICTURE("viewBox='0 0 20 20' width='20' height='20'",
                              "lime") ">"
        "<div id=d><p></p></div>";
#undef PICTURE
    static const PageBehaviourPixel before[] = {
        {5, 5, 0xff0000}, {35, 5, 0x0000ff}, {5, 30, 0x00ffff},
        {5, 45, 0x00ff00}, {38, 45, 0x00ff00},
        {5, 90, 0x0000ff}, {75, 90, 0x0000ff},
        {479, 0, 0xff0000}, {479, 271, 0xff0000}
    };
    static const PageBehaviourPixel after[] = {
        {5, 5, 0x00ff00}, {35, 5, 0xff0000}, {5, 30, 0xff0000}
    };
    static const PageBehaviourPixel scrolled[] = {
        {5, 30, 0x0000ff}, {479, 0, 0xff0000}, {0, 271, 0xff0000}
    };
    puts("test: looks beside the draw commands, stretched pictures, sticky "
         "columns and fixed backgrounds");
    page_behaviour_resources = true;
    BrowserEngine *engine = page_behaviour_engine(page);
    page_behaviour_resources = false;
    CHECK(engine != NULL);
    page_behaviour_load(engine, 60);
    CHECK(page_behaviour_shows(engine, before,
                               sizeof(before) / sizeof(before[0])));
    CHECK(page_behaviour_is(engine, "document.body.className='k'", "k"));
    page_behaviour_run(engine, 20);
    CHECK(page_behaviour_shows(engine, after,
                               sizeof(after) / sizeof(after[0])));
    CHECK(page_behaviour_is(engine, "scrollTo(0,60)", "undefined"));
    page_behaviour_run(engine, 10);
    CHECK(page_behaviour_shows(engine, scrolled,
                               sizeof(scrolled) / sizeof(scrolled[0])));
    browser_engine_destroy(engine);
    return 0;
}

/* An icon that joins the page later in a box of another shape, letters placed
   one by one in a picture inside a picture, and animations that never end. */
static int test_page_late_icons(void)
{
#define ICON "<svg viewBox='0 0 20 20'><rect width='20' height='20' " \
    "fill='#0f0'/></svg>"
    static const char page[] = PAGE_BEHAVIOUR_HEAD
        "<style>body{margin:0;background:#fff}"
        "div{position:absolute;left:0;top:0;width:120px;height:40px}"
        "svg{display:block;width:100%;height:100%}"
        "#t{top:60px;overflow:hidden;white-space:nowrap}"
        "#t p{display:inline-block;margin:0;padding-left:100%;"
        "animation:t 9s linear infinite}"
        "@keyframes t{0%,from,0%,from,0%{transform:translate(0,0);color:#000}"
        "to,100%,100%{transform:translate(-100%,0);color:#111}}"
        "</style><div>" ICON "</div><div id=t><p>news</p></div>"
        "<svg style='position:absolute;top:120px;width:120px;height:40px'>"
        "<image width='120' height='40' href=\"data:image/svg+xml,"
        "<svg xmlns='http://www.w3.org/2000/svg' width='120' height='40'>"
        "<text x='10 40 70 100' y='20'>a<tspan>b</tspan>cd</text></svg>\"/>"
        "</svg><script>function late(){const e=document.createElement('div');"
        "e.style.cssText='left:200px;width:40px';e.innerHTML=\"" ICON "\";"
        "document.body.append(e);return 1}</script>";
#undef ICON
    static const PageBehaviourPixel before[] = {
        {30, 20, 0xffffff}, {60, 20, 0x00ff00}, {90, 20, 0xffffff}
    };
    static const PageBehaviourPixel after[] = {
        {60, 20, 0x00ff00}, {202, 2, 0x00ff00}, {237, 37, 0x00ff00}
    };
    puts("test: an icon added later, letters placed in a nested picture and "
         "a ticker at rest");
    page_behaviour_resources = true;
    BrowserEngine *engine = page_behaviour_engine(page);
    page_behaviour_resources = false;
    CHECK(engine != NULL);
    page_behaviour_load(engine, 60);
    CHECK(page_behaviour_shows(engine, before,
                               sizeof(before) / sizeof(before[0])));
    CHECK(page_behaviour_is(engine, "late()", "1"));
    page_behaviour_load(engine, 60);
    CHECK(page_behaviour_shows(engine, after,
                               sizeof(after) / sizeof(after[0])));
    CHECK(page_behaviour_is(engine,
        "(r=>r.left>=0&&r.left<60&&r.width<120)"
        "(t.firstChild.getBoundingClientRect())", "true"));
    browser_engine_destroy(engine);
    return 0;
}

static int test_page_behaviour(void)
{
    if (test_page_painted_looks() != 0) return 1;
    if (test_page_late_icons() != 0) return 1;
    if (test_page_fonts() != 0) return 1;
    if (test_page_scroll_lock() != 0) return 1;
    if (test_page_scroll_anchoring() != 0) return 1;
    if (test_page_scroller_positions() != 0) return 1;
    if (test_page_script_scrolling() != 0) return 1;
    if (test_page_corner_answers() != 0) return 1;
    if (test_page_shadow_geometry() != 0) return 1;
    if (test_page_late_script() != 0) return 1;
    return test_page_style_recovery();
}

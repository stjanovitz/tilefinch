/* Presses, focus and top-layer content together, as a page and its reader
   see them. Each step presses at (x,y) and releases at (to_x,to_y), or runs
   a script, and then checks the clicked, focused and outlined elements. */

typedef struct {
    const char *label;
    const char *script;     /* NULL: a press */
    int x, y, to_x, to_y;
    const char *expected;   /* clicks "/" document.activeElement "/" log */
    int outline_y;          /* the outline's y, or -1 for none */
} PageFocusStep;

static bool page_focus_steps(const char *url, const char *html, size_t length,
                             const PageFocusStep *steps, size_t count)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    if (!browser_config_apply_psp_app_defaults(&config)) return false;
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(&config, error,
                                                  sizeof(error));
    if (engine == NULL
        || !browser_engine_commit_html(engine, url, html, length, true))
        return false;
    ScriptRuntime *runtime = browser_engine_navigation(engine)->page.runtime;
    bool all = true;
    for (size_t i = 0; i < count; i++) {
        const PageFocusStep *step = &steps[i];
        ScriptResult result = {0};
        bool ok = true, activate = false, changed = false;
        if (step->script != NULL)
            ok = script_runtime_evaluate_diagnostic(
                runtime, step->script, step->label, &result);
        else
            ok = browser_engine_pointer_event(engine, CONTROLLER_POINTER_DOWN,
                     step->x, step->y, &activate, &changed)
                && browser_engine_pointer_event(engine, CONTROLLER_POINTER_UP,
                       step->to_x, step->to_y, &activate, &changed)
                && (!activate || browser_engine_pointer_commit_click(engine));
        for (unsigned tick = 0; ok && tick < 4; tick++)
            (void) browser_engine_advance_runtime(engine, 20, 16, NULL);
        ok = ok && script_runtime_evaluate_diagnostic(runtime,
            "pocSummary=clicks.splice(0).join()+'/'"
            "+(document.activeElement.id||'body')+'/'+log.splice(0).join()",
            "<page-focus>", &result);
        int x = 0, y = -1, width = 0, height = 0;
        if (!browser_engine_focus_indicator_rect(engine, &x, &y, &width,
                                                 &height)) y = -1;
        if (!ok || strcmp(result.summary, step->expected) != 0
            || y != step->outline_y) {
            fprintf(stderr, "%s:\n  want %s outline %d\n  got  %s outline %d"
                    " %s\n", step->label, step->expected, step->outline_y,
                    result.summary, y, result.error);
            all = false;
        }
    }
    browser_engine_destroy(engine);
    return all;
}

#define PAGE_FOCUS_HEAD \
    "<!doctype html><meta name=viewport content='width=device-width'>" \
    "<style>body{margin:0}button,a,div{display:block;box-sizing:border-box;" \
    "width:200px;height:30px;margin:0;border:0;padding:0}" \
    "dialog{margin:0;border:0;padding:0;left:240px;top:60px;width:200px;" \
    "height:60px}[popover]{margin:0;border:0;padding:0;left:240px;top:60px}" \
    "</style><script>var clicks=[],log=[],$=id=>document.getElementById(id);" \
    "addEventListener('click',e=>clicks.push(e.target.id||e.target.localName))" \
    "</script>"

/* What a field paints after a script or the reader changed its value, next
   to other changes of the same turn, is what a page that starts there does. */
static bool field_frame(const char *value, const char *script,
                        const char *typed, uint64_t *checksum)
{
    char html[768];
    int length = snprintf(html, sizeof(html),
        "<!doctype html><meta name=viewport content='width=device-width'>"
        "<style>body{margin:0}*{outline:0}</style><input id=a value='%s' "
        "style='width:200px;height:40px;caret-color:transparent'>"
        "<p id=p style='margin-top:120px'>%s</p><script>"
        "a.addEventListener('input',()=>p.textContent='changed')</script>",
        value, typed == NULL && script == NULL ? "changed" : "before");
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    char error[256] = {0};
    BrowserEngine *engine = browser_config_apply_psp_app_defaults(&config)
        ? browser_engine_create(&config, error, sizeof(error)) : NULL;
    bool ok = engine != NULL && length > 0 && (size_t) length < sizeof(html)
        && browser_engine_commit_html(engine, "https://field.test/", html,
                                      (size_t) length, true)
        && browser_engine_render_frame(engine, NULL);
    const char *steps[] = {script, "a.focus()", typed, "a.blur()"};
    for (size_t i = 0; ok && i < 4; i++) {
        ScriptResult result = {0};
        if (steps[i] != NULL)
            ok = i == 2 ? browser_engine_insert_text(
                      engine, steps[i], strlen(steps[i]))
                : script_runtime_evaluate_diagnostic(
                      browser_engine_navigation(engine)->page.runtime,
                      steps[i], "<field>", &result);
        for (unsigned tick = 0; ok && tick < 4; tick++)
            (void) browser_engine_advance_runtime(engine, 20, 16, NULL);
        ok = ok && browser_engine_render_frame(engine, NULL);
    }
    size_t count = 0;
    const uint16_t *pixels = ok ? browser_engine_framebuffer(engine, &count)
                                : NULL;
    if (pixels != NULL) *checksum = frame_checksum(pixels, count);
    if (engine != NULL) browser_engine_destroy(engine);
    return pixels != NULL;
}

static int test_field_value_repaint(void)
{
    uint64_t expected = 0, set = 0, typed = 0, before = 0;
    CHECK(field_frame("22222", NULL, NULL, &expected));
    CHECK(field_frame("11111", "a.value='22222';p.textContent='changed'",
                      NULL, &set) && set == expected);
    CHECK(field_frame("", NULL, "22222", &typed) && typed == expected);
    CHECK(field_frame("11111", NULL, NULL, &before) && before != expected);
    return 0;
}

/* The reader's own fragment navigation moves :target, and lays out what
   its rules change, on a page without scripts too. */
static int test_fragment_target(void)
{
    static const char html[] = "<!doctype html><style>body{margin:0}"
        "p{margin:0;height:10px}a{display:block;height:10px}"
        ":target{height:50px}</style><p id=o>one</p><p id='a b'>two</p><a name=n>three</a>"
        "<p id=last>last</p>";
    static const struct { const char *url; int y; } cases[] = {
        {"https://target.test/#o", 70}, {"https://target.test/#a%20b", 70},
        {"https://target.test/#none", 30}, {"https://target.test/#n", 70},
        {"https://target.test/#last", 30}, {"https://target.test/#", 30}
    };
    BrowserConfig config;
    CHECK(browser_config_init_psp(&config, BROWSER_PSP_MEMORY_REALISTIC));
    char error[256] = "";
    BrowserEngine *engine = browser_engine_create(&config, error,
                                                  sizeof(error));
    CHECK(engine != NULL && browser_engine_commit_html(
        engine, "https://target.test/", html, sizeof(html) - 1u, true));
    NavigationSession *nav = browser_engine_navigation(engine);
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        bool moved = navigation_commit_same_document_url(nav, cases[i].url);
        const LayoutNodeBox *box = layout_box_for_node(
            &nav->page.layout, test_reader_find_id(lxb_dom_interface_node(
                nav->page.document.html), "last"));
        if (!moved || box == NULL || box->y != cases[i].y)
            fprintf(stderr, "%s: moved %d, last at %d\n", cases[i].url,
                    moved, box == NULL ? -1 : box->y);
        CHECK(moved && box != NULL && box->y == cases[i].y);
    }
    browser_engine_destroy(engine);
    return 0;
}

static int test_page_focus(void)
{
    static const char focus[] = PAGE_FOCUS_HEAD
        "<a id=a href='#a'>a</a><button id=b><b id=l>left</b> "
        "<i id=r>right</i></button><div id=box tabindex=0>box</div>"
        "<div id=plain>plain</div><div style='height:900px'></div>"
        "<button id=far>far</button>";
    static const PageFocusStep focus_steps[] = {
        {"script focus shows its outline", "$('a').focus()", 0, 0, 0, 0,
         "/a/", 0},
        {"and blur takes it away", "$('a').blur()", 0, 0, 0, 0, "/body/", -1},
        {"focus without a scroll", "$('far').focus({preventScroll:true});"
         "log.push(scrollY)", 0, 0, 0, 0, "/far/0", 1020},
        {"blur out of view", "$('far').blur()", 0, 0, 0, 0, "/body/", -1},
        {"focus scrolls into view", "$('far').focus();"
         "setTimeout(()=>{log.push(scrollY>700);scrollTo(0,0);"
         "$('far').blur()},30)", 0, 0, 0, 0, "/body/true", -1},
        {"a press focuses the box around it", NULL, 10, 70, 10, 70,
         "box/box/", 60},
        {"a press on nothing focusable blurs", NULL, 10, 100, 10, 100,
         "plain/body/", 90},
        {"a drag clicks the shared ancestor", NULL, 10, 70, 10, 100,
         "body/box/", -1},
        {"a captured pointer keeps its click",
         "$('plain').addEventListener('pointerdown',e=>"
         "$('plain').setPointerCapture(e.pointerId))", 0, 0, 0, 0,
         "/box/", -1},
        {"wherever it is released", NULL, 10, 100, 10, 70, "plain/body/", -1},
    };
    static const char modal[] = PAGE_FOCUS_HEAD
        "<button id=open>open</button><button id=behind>behind</button>"
        "<dialog id=d><button id=hidden style='display:none'>x</button>"
        "<button id=ok>ok</button></dialog><script>"
        "$('open').onclick=()=>$('d').showModal();"
        "$('d').addEventListener('close',()=>log.push('close'))</script>";
    static const PageFocusStep modal_steps[] = {
        {"a modal focuses what it shows", NULL, 10, 10, 10, 10,
         "open/ok/", -1},
        {"a press outside reaches the dialog only", NULL, 10, 40, 10, 40,
         "d/d/", 60},
        {"focus cannot leave it", "$('behind').focus()", 0, 0, 0, 0,
         "/d/", 60},
        {"closing returns the focus, then says so",
         "$('d').close();log.push('sync')", 0, 0, 0, 0, "/open/sync,close",
         -1},
        {"and the page behind works again", NULL, 10, 40, 10, 40,
         "behind/behind/", 30},
        {"an inert page takes no focus",
         "$('open').setAttribute('inert','');$('open').focus()", 0, 0, 0, 0,
         "/behind/", 30},
    };
    /* A page may open a dialog from any part of a press. */
    static const char opened[] = PAGE_FOCUS_HEAD
        "<button id=up>up</button><button id=down>down</button>"
        "<dialog id=d><button id=ok autofocus>ok</button></dialog><script>"
        "$('up').addEventListener('pointerup',()=>$('d').showModal());"
        "$('down').addEventListener('pointerdown',()=>$('d').showModal());</script>";
    static const PageFocusStep opened_steps[] = {
        {"a dialog opened on release leaves the click", NULL, 10, 10, 10, 10,
         "up/ok/", -1},
        {"close it", "$('d').close()", 0, 0, 0, 0, "/up/", -1},
        {"one opened on press takes it from both", NULL, 10, 40, 10, 40,
         "body/ok/", -1},
        {"close it again", "$('d').close()", 0, 0, 0, 0, "/up/", -1},
    };
    static const char popover[] = PAGE_FOCUS_HEAD
        "<button id=one popovertarget=p>one</button><div id=p popover>p</div>"
        "<div id=m popover=manual>m</div><script>for(const id of ['p','m'])"
        "$(id).addEventListener('toggle',e=>log.push(id+e.newState))</script>";
    static const PageFocusStep popover_steps[] = {
        {"its button opens a popover", NULL, 10, 10, 10, 10,
         "one/one/popen", 0},
        {"and closes it again", NULL, 10, 10, 10, 10, "one/one/pclosed", 0},
        {"a press inside keeps it", "$('p').showPopover()", 0, 0, 0, 0,
         "/one/popen", 0},
        {"open", NULL, 250, 70, 250, 70, "p/body/", 60},
        {"a press elsewhere closes it", NULL, 10, 200, 10, 200,
         "html/body/pclosed", 0},
        {"a manual one stays", "$('m').showPopover()", 0, 0, 0, 0,
         "/body/mopen", 0},
        {"open still", NULL, 10, 200, 10, 200, "html/body/", 0},
    };
    /* Which of the things painted at a point a press reaches. */
    static const char covers[] = PAGE_FOCUS_HEAD
        "<style>#o{position:absolute;left:0;top:0;width:100px;height:60px}"
        "#h{position:fixed;left:300px;top:0;width:100px;height:40px}"
        "#n{position:absolute;left:0;top:180px;pointer-events:none}"
        "#c{position:relative;height:120px}#t{position:relative;z-index:2}"
        "#s{display:inline}#s::after{content:'';position:absolute;inset:0}"
        "</style><a id=a href='#'>a</a><button id=b>b</button>"
        "<div id=o>o</div><div id=h>h</div><div id=c><a id=s href='#'>link</a>"
        "<button id=t>t</button><button id=u>u</button></div>"
        "<a id=x href='#'>x</a><div id=n>n</div>"
        "<a id=y href='#' style='margin:300px 0 900px 300px'>y</a>";
    static const PageFocusStep covers_steps[] = {
        {"a box over a link", NULL, 10, 10, 10, 10, "o/body/", 0},
        {"and over a button", NULL, 10, 40, 10, 40, "o/body/", 0},
        {"beside the box", NULL, 150, 10, 150, 10, "a/a/", 0},
        {"a stretched link takes its card", NULL, 10, 170, 10, 170,
         "s/s/", 60},
        {"and the flow under it", NULL, 10, 130, 10, 130, "s/s/", 60},
        {"but not what is above it", NULL, 10, 100, 10, 100, "t/t/", 74},
        {"a box that takes no presses", NULL, 10, 190, 10, 190, "x/x/", 180},
        {"a fixed box over a scrolled link", "$('x').blur();scrollTo(0,510)",
         0, 0, 0, 0, "/body/", -1},
        {"is what the press reaches", NULL, 310, 10, 310, 10, "h/body/", 510},
    };
    static const char inside[] = PAGE_FOCUS_HEAD
        "<a id=a href='#t'><b id=a1>one</b> <i id=a2>two</i></a>"
        "<button id=b><b id=b1>one</b></button><div id=h></div>"
        "<div id=m tabindex=-1>moved</div><div style='height:600px'></div>"
        "<div id=card style='position:relative;width:300px;height:auto'>"
        "card<br><a id=k href='#t' style='position:static;height:auto'>k"
        "</a><style>#k::after{content:'';position:absolute;inset:0}</style>"
        "</div><script>addEventListener('pointerdown',e=>"
        "log.push('d'+e.target.id));$('a').onclick=e=>e.preventDefault();"
        "$('h').attachShadow({mode:'open'}).innerHTML='<button id=in "
        "style=\"width:90px;height:30px\">in</button>';"
        "addEventListener('focusin',e=>log.push('f'+e.target.id+"
        "(e.relatedTarget?'<'+e.relatedTarget.id:'')))</script>";
    static const PageFocusStep inside_steps[] = {
        {"a press reaches the innermost element", NULL, 5, 10, 5, 10,
         "a1/a/da1,fa", 0},
        {"in a button too", NULL, 95, 40, 95, 40, "b1/b/db1,fb<a", 30},
        {"focus in a shadow tree is its host's", NULL, 10, 70, 10, 70,
         "h/h/dh,fh<b", 60},
        {"focus on plain content scrolls to it",
         "scrollTo(0,400);$('m').focus();requestAnimationFrame(()=>"
         "requestAnimationFrame(()=>log.push(scrollY<100)))", 0, 0, 0, 0,
         "/m/fm<h,true", -1},
        {"a link stretched over its card", "scrollTo(0,700)", 0, 0, 0, 0,
         "/m/", -1},
    };
    static const char fragments[] = PAGE_FOCUS_HEAD
        "<a id=a href='#t'>a</a><a id=n href='#'>n</a>"
        "<div style='height:500px'></div><div id=t>t</div>"
        "<div style='height:900px'></div><script>var H=history.length;"
        "addEventListener('popstate',e=>log.push('pop'+e.state));"
        "addEventListener('hashchange',()=>log.push('hash'));var say=()=>"
        "setTimeout(()=>log.push(location.hash,history.length-H,scrollY),30)"
        "</script>";
    static const PageFocusStep fragment_steps[] = {
        {"a script sets the fragment", "location.hash='t';say()", 0, 0, 0, 0,
         "/body/popnull,hash,#t,1,560", -1},
        {"the same again is nothing", "scrollTo(0,0);location.hash='t';say()",
         0, 0, 0, 0, "/body/#t,1,0", -1},
        {"a link to it scrolls, without an entry",
         "history.replaceState(7,'');$('a').click();say()", 0, 0, 0, 0,
         "a/body/popnull,#t,1,560", -1},
        {"and a bare # goes to the top", "$('n').click();say()", 0, 0, 0, 0,
         "n/body/popnull,hash,,2,0", -1},
        {"where the reader is too", NULL, 10, 10, 10, 10, "a/a/", 0},
        {"back", "history.back();say()", 0, 0, 0, 0,
         "/a/pop7,hash,#t,2,560", 0},
    };
    /* A press shows no :focus-visible, nor does a script that moves the
       focus on from it; a text field, and a script without a press, do. */
    static const char visible[] = PAGE_FOCUS_HEAD
        "<style>input{display:block;box-sizing:border-box;width:200px;"
        "height:30px;margin:0}:target{color:red}:target+a{color:blue}"
        "div:has(:target){color:lime}</style><button id=b>b</button>"
        "<button id=c>c</button><input id=i><a id=u href='#t'>u</a>"
        "<div id=w><i id=t>t</i><a id=n>n</a></div><script>"
        "var say=()=>log.push(document.activeElement.matches("
        "':focus-visible')),aim=()=>setTimeout(()=>log.push("
        "$('t').matches(':target'),...['t','n','w'].map(i=>"
        "getComputedStyle($(i)).color.match(/\\d+/g).join('-'))),20);"
        "addEventListener('click',say)</script>";
    static const PageFocusStep visible_steps[] = {
        {"a pressed button", NULL, 10, 10, 10, 10, "b/b/false", 0},
        {"focus passed on from it", "$('c').focus();say()", 0, 0, 0, 0,
         "/c/false", -1},
        {"focus a script gives", "$('c').blur();$('b').focus();say()",
         0, 0, 0, 0, "/b/true", -1},
        {"a pressed field", NULL, 10, 70, 10, 70, "i/i/true", 60},
        {"no target yet", "aim()", 0, 0, 0, 0,
         "/i/false,0-0-0,0-0-0,0-0-0", 60},
        {"a fragment link names it", "$('u').click();aim()", 0, 0, 0, 0,
         "u/i/true,true,255-0-0,0-0-255,0-255-0", 60},
        {"a script takes it away", "location.hash='';aim()", 0, 0, 0, 0,
         "/i/false,0-0-0,0-0-0,0-0-0", 60},
        {"or gives it", "location.hash='t';aim()", 0, 0, 0, 0,
         "/i/true,255-0-0,0-0-255,0-255-0", 60},
    };
#define PAGE_FOCUS_RUN(url, page, steps) \
    page_focus_steps(url, page, sizeof(page) - 1u, steps, \
                     sizeof(steps) / sizeof(steps[0]))
    bool focused = PAGE_FOCUS_RUN("https://focus.test/", focus, focus_steps);
    bool modals = PAGE_FOCUS_RUN("https://modal.test/", modal, modal_steps)
        && PAGE_FOCUS_RUN("https://opened.test/", opened, opened_steps);
    bool popovers = PAGE_FOCUS_RUN("https://popover.test/", popover, popover_steps);
    bool covered = PAGE_FOCUS_RUN("https://covers.test/", covers, covers_steps);
    bool insides = PAGE_FOCUS_RUN("https://inside.test/", inside, inside_steps);
    bool moves = PAGE_FOCUS_RUN("https://fragment.test/", fragments,
                                fragment_steps);
    bool shown = PAGE_FOCUS_RUN("https://visible.test/", visible,
                                visible_steps);
#undef PAGE_FOCUS_RUN
    CHECK(focused && modals && popovers && covered && insides && moves
          && shown);
    return 0;
}

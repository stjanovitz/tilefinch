/* :hover and :active: which elements take them, and when. The pointer goes
   through the engine's own input calls, and page time through its runtime
   turn, on a page with scripts and on the same page without. */

#define HOVER_PAGE \
    "<!doctype html><meta name=viewport content='width=device-width'>" \
    "<style>body{margin:0;font:12px/20px sans-serif}" \
    "ul{margin:0;padding:0;list-style:none}" \
    ".bar>li{position:absolute;top:0;width:100px;height:20px}" \
    "li ul{display:none}li:hover>ul{display:block}a{display:block}" \
    "a:hover{color:red}#k{position:absolute;top:100px;width:60px;" \
    "height:20px}#k:active{width:90px}#p{position:absolute;top:200px}" \
    "</style><ul class=bar><li><a href='https://menu.test/one'>One</a>" \
    "<ul id=s1><li><a href='https://menu.test/deep'>Deep</a></ul>" \
    "<li style='left:100px'><a href='#'>Two</a>" \
    "<ul id=s2><li><a href='https://menu.test/two'>Second</a></ul></ul>" \
    "<div id=k>press</div><p id=p>text</p>"

typedef struct {
    char what;        /* 'm'ove, 'd'own, 'u'p, 'c'lick, 't'ime in ms (x) */
    int x, y;
    const char *shown;   /* the menus that have a box after it */
    int layouts;         /* how many it costs, -1 for any */
    const char *address; /* where a click goes, or NULL */
} HoverStep;

static BrowserEngine *hover_engine(bool scripts, const char *html,
                                   size_t length)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    if (!browser_config_apply_psp_app_defaults(&config)) return NULL;
    config.javascript.enabled = config.javascript.document_scripts_enabled =
        scripts;
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(&config, error,
                                                  sizeof(error));
    return engine != NULL && browser_engine_commit_html(
        engine, "https://menu.test/", html, length, true) ? engine : NULL;
}

static const LayoutNodeBox *hover_box(BrowserEngine *engine, const char *id)
{
    NavigationPage *page = &browser_engine_navigation(engine)->page;
    lxb_dom_node_t *node = test_reader_find_id(
        lxb_dom_interface_node(page->document.html), id);
    return node == NULL ? NULL : layout_box_for_node(&page->layout, node);
}

static bool hover_step(BrowserEngine *engine, const HoverStep *step,
                       ControllerAction *action)
{
    bool activate = false, changed = false;
    memset(action, 0, sizeof(*action));
    if (step->what == 't') {
        for (int left = step->x; left > 0; left -= 20)
            if (!browser_engine_advance_runtime(engine, 20, 16, NULL))
                return false;
        return true;
    }
    if (step->what != 'c')
        return browser_engine_pointer_event(
            engine, step->what == 'm' ? CONTROLLER_POINTER_MOVE
                : step->what == 'd' ? CONTROLLER_POINTER_DOWN
                : CONTROLLER_POINTER_UP, step->x, step->y, &activate, &changed);
    return browser_engine_pointer_event(engine, CONTROLLER_POINTER_DOWN,
               step->x, step->y, &activate, &changed)
        && browser_engine_pointer_event(engine, CONTROLLER_POINTER_UP,
               step->x, step->y, &activate, &changed)
        && (!activate || browser_engine_activate(engine, action));
}

static int test_hover_menu(bool scripts)
{
    static const char html[] = HOVER_PAGE;
    static const HoverStep steps[] = {
        /* Moving costs no layout, and neither does passing over. */
        {'m', 50, 10, "", 0, NULL}, {'t', 240, 0, "", 0, NULL},
        {'m', 52, 10, "", 0, NULL}, {'t', 240, 0, "", 0, NULL},
        /* Resting opens the menu, once. */
        {'t', 60, 0, "s1", 1, NULL}, {'t', 400, 0, "s1", 0, NULL},
        /* It stays open under the pointer, and its link can be pressed. */
        {'m', 50, 30, "s1", 0, NULL}, {'t', 360, 0, "s1", -1, NULL},
        {'c', 50, 30, "s1", 0, "https://menu.test/deep"},
        /* A press elsewhere closes it; one on plain text costs nothing. */
        {'c', 300, 180, "", 1, NULL}, {'c', 300, 190, "", 0, NULL},
        /* A link to a page is followed, not used up by the menu. */
        {'c', 50, 10, "", 0, "https://menu.test/one"},
        /* One that goes nowhere opens its menu. */
        {'c', 150, 10, "s2", -1, NULL},
        {'c', 150, 30, "s2", -1, "https://menu.test/two"},
        {'c', 300, 180, "", -1, NULL},
        /* A tap lays nothing out for :active. */
        {'c', 30, 110, "", 0, NULL},
    };
    BrowserEngine *engine = hover_engine(scripts, html, sizeof(html) - 1);
    CHECK(engine != NULL);
    NavigationSession *nav = browser_engine_navigation(engine);
    /* The tint is dropped where the style sheet is read. */
    for (size_t i = 0; i < nav->page.stylesheet.count; i++)
        CHECK(strcmp(nav->page.stylesheet.rules[i].selector, "a:hover") != 0);
    bool all = true;
    for (size_t i = 0; i < sizeof(steps) / sizeof(steps[0]); i++) {
        const HoverStep *step = &steps[i];
        size_t before = nav->incremental_relayouts;
        ControllerAction action;
        bool ok = hover_step(engine, step, &action);
        int layouts = (int) (nav->incremental_relayouts - before);
        char shown[8] = "";
        if (hover_box(engine, "s1") != NULL) strcat(shown, "s1");
        if (hover_box(engine, "s2") != NULL) strcat(shown, "s2");
        const char *address = action.type == CONTROLLER_ACTION_NAVIGATE
            ? action.url : "";
        if (!ok || strcmp(shown, step->shown) != 0
            || (step->layouts >= 0 && layouts != step->layouts)
            || strcmp(address, step->address == NULL ? "" : step->address)) {
            fprintf(stderr, "hover step %zu (scripts %d): ok %d, shows '%s'"
                    " for '%s', %d layouts for %d, goes to '%s'\n", i, scripts,
                    ok, shown, step->shown, layouts, step->layouts, address);
            all = false;
        }
    }
    CHECK(all);
    /* A press that is held shows as pressed until it ends. */
    ControllerAction action;
    CHECK(hover_step(engine, &(HoverStep) {'d', 30, 110, "", 0, NULL}, &action)
          && hover_step(engine, &(HoverStep) {'t', 60, 0, "", 0, NULL}, &action)
          && hover_box(engine, "k")->width == 60
          && hover_step(engine, &(HoverStep) {'t', 60, 0, "", 0, NULL}, &action)
          && hover_box(engine, "k")->width == 90
          && hover_step(engine, &(HoverStep) {'u', 30, 110, "", 0, NULL},
                        &action)
          && hover_box(engine, "k")->width == 60);
    browser_engine_destroy(engine);
    return 0;
}

/* What page script and other selectors see of it. */
static int test_hover_script(void)
{
    static const char html[] = HOVER_PAGE
        "<style>i{display:none}body:has(#p:hover) .has,"
        "#p:not(:hover)~.not,.bar:hover~.bar i{display:block}</style>"
        "<i id=has class=has>1</i><i id=not class=not>2</i><script>"
        "var one=document.querySelector('.bar>li');"
        "function state(){return [one.matches(':hover'),"
        "document.documentElement.matches(':hover'),"
        "document.querySelector('#p').matches(':hover'),"
        "getComputedStyle(document.querySelector('#s1')).display,"
        "getComputedStyle(document.querySelector('#has')).display,"
        "getComputedStyle(document.querySelector('#not')).display].join()}"
        "</script>";
    static const struct {
        HoverStep step;
        const char *script, *expected;
    } steps[] = {
        {{'t', 20, 0, "", 0, NULL}, "pocSummary=state()",
         "false,false,false,none,none,block"},
        {{'m', 50, 10, "", 0, NULL}, "pocSummary=state()",
         "false,false,false,none,none,block"},
        {{'t', 320, 0, "", 0, NULL}, "pocSummary=state()",
         "true,true,false,block,none,block"},
        /* The marks are the engine's: not in markup, nor on a copy. */
        {{'t', 20, 0, "", 0, NULL},
         "var copy=one.cloneNode(true);copy.id='copy';copy.style.left='300px';"
         "one.parentNode.append(copy);"
         "pocSummary=[copy.matches(':hover'),one.matches(':hover'),"
         "one.attributes.length,/tilefinch/.test(one.outerHTML),"
         "getComputedStyle(copy.querySelector('ul')).display].join()",
         "false,true,0,false,none"},
        {{'c', 10, 220, "", 0, NULL}, "pocSummary=state()",
         "false,true,true,none,block,none"},
        /* An element taken out while it hovers comes back without it. */
        {{'c', 160, 10, "", 0, NULL},
         "var two=one.nextElementSibling,at=two.nextSibling;"
         "var was=two.matches(':hover');two.remove();"
         "pocSummary=was+','+state()",
         "true,false,true,false,none,none,block"},
        {{'c', 10, 220, "", 0, NULL},
         "one.parentNode.insertBefore(two,at);"
         "pocSummary=two.matches(':hover')+','+state()",
         "false,false,true,true,none,block,none"},
    };
    BrowserEngine *engine = hover_engine(true, html, sizeof(html) - 1);
    CHECK(engine != NULL);
    NavigationSession *nav = browser_engine_navigation(engine);
    bool all = true;
    for (size_t i = 0; i < sizeof(steps) / sizeof(steps[0]); i++) {
        ControllerAction action;
        ScriptResult result = {0};
        bool ok = hover_step(engine, &steps[i].step, &action)
            && script_runtime_evaluate_diagnostic(nav->page.runtime,
                   steps[i].script, "<hover>", &result);
        if (!ok || strcmp(result.summary, steps[i].expected) != 0) {
            fprintf(stderr, "hover script %zu: got %s, expected %s %s\n", i,
                    result.summary, steps[i].expected, result.error);
            all = false;
        }
        /* The page hears of what its script did before the next step. */
        (void) browser_engine_advance_runtime(engine, 20, 16, NULL);
    }
    CHECK(all);
    browser_engine_destroy(engine);

    /* Without a rule that shows something, nothing follows the pointer. */
    static const char plain[] =
        "<!doctype html><style>a:hover{color:red}b:active{top:0;color:red}"
        "a:visited{top:0}</style><a href='#'>a</a><script></script>";
    engine = hover_engine(true, plain, sizeof(plain) - 1);
    CHECK(engine != NULL);
    nav = browser_engine_navigation(engine);
    CHECK(nav->page.stylesheet.has_pointer_rules);
    browser_engine_destroy(engine);
    static const char tint[] =
        "<!doctype html><style>a:hover{color:red}a:visited{top:0}"
        "b:active{color:red}</style><a href='#'>a</a><script></script>";
    engine = hover_engine(true, tint, sizeof(tint) - 1);
    CHECK(engine != NULL);
    nav = browser_engine_navigation(engine);
    ControllerAction action;
    CHECK(!nav->page.stylesheet.has_pointer_rules
          && hover_step(engine, &(HoverStep) {'m', 12, 14, "", 0, NULL},
                        &action)
          && !browser_engine_pointer_state_due(engine));
    browser_engine_destroy(engine);
    return 0;
}

/* Text that is a flex or grid item of its own is no event target. */
static int test_pointer_target_is_element(void)
{
    static const char html[] =
        "<!doctype html><meta name=viewport content='width=device-width'>"
        "<style>body{margin:0;font:12px/20px sans-serif}*{height:20px}"
        "</style><div id=f style='display:flex'>flex</div>"
        "<div id=g style='display:grid'>grid</div>"
        "<a id=a href='#a' style='display:flex'>link</a><script>var hits=[];"
        "addEventListener('click',e=>{hits.push(e.target.id)})</script>";
    BrowserEngine *engine = hover_engine(true, html, sizeof(html) - 1);
    CHECK(engine != NULL);
    for (int i = 0; i < 3; i++) {
        ControllerAction action;
        CHECK(hover_step(engine, &(HoverStep) {'c', 10, 10 + 20 * i, "", 0,
                                               NULL}, &action));
    }
    ScriptResult result = {0};
    CHECK(script_runtime_evaluate_diagnostic(
              browser_engine_navigation(engine)->page.runtime,
              "pocSummary=hits.join()", "<targets>", &result)
          && strcmp(result.summary, "f,g,a") == 0);
    browser_engine_destroy(engine);
    return 0;
}

static int test_hover(void)
{
    return test_hover_menu(true) || test_hover_menu(false)
        || test_hover_script() || test_pointer_target_is_element();
}

/* Drive the same UI-to-engine route as the PSP frontend, not script-created
   mouse events. Cross is down while the physical stick changes the cursor. */
static int test_dynamic_map_nub_drag(BrowserEngine *engine)
{
    PspUiState ui;
    psp_ui_init(&ui);
    PspUiInput sample = {.analog_x = 0, .analog_y = 128, .elapsed_ms = 20};
    for (unsigned frame = 0; frame < 20; ++frame) {
        if (frame == 1) {
            sample.analog_x = 128;
            sample.pressed = sample.held = PSP_UI_BUTTON_CONFIRM;
        } else if (frame < 19 && frame >= 2) {
            sample.pressed = 0;
            sample.analog_x = 255;
        } else if (frame == 19) {
            sample.held = 0;
            sample.analog_x = 128;
        }
        PspUiIntent intent = psp_ui_update(&ui, &sample);
        const PspUiPointerPhase expected = frame == 1 ? PSP_UI_POINTER_DOWN
            : frame == 19 ? PSP_UI_POINTER_UP : PSP_UI_POINTER_MOVE;
        bool activate = false, changed = false;
        CHECK(intent.pointer_phase == expected
            && browser_engine_pointer_event(engine,
                (ControllerPointerPhase) intent.pointer_phase,
                intent.pointer_x, intent.pointer_y, &activate, &changed));
    }
    return 0;
}

/* CSS UI: a box hidden from sight takes no press, but a descendant that is
   visible again does, and so does the box once it is shown. */
static int test_hidden_layer_passes_presses(void)
{
    static const char html[] =
        "<!doctype html><meta name=viewport content='width=device-width'>"
        "<style>body{margin:0}#mask{position:absolute;inset:0;z-index:2;"
        "visibility:hidden}#shown{position:absolute;left:100px;top:0;"
        "width:50px;height:50px;visibility:visible}#under{width:200px;"
        "height:60px}</style><div id=mask><div id=shown></div></div>"
        "<div id=under></div><script>var hits=[];"
        "document.addEventListener('click',e=>{hits.push(e.target.id)})"
        "</script>";
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    CHECK(browser_config_apply_psp_app_defaults(&config));
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
    CHECK(engine != NULL && browser_engine_commit_html(engine,
        "https://hidden-layer.test/", html, sizeof(html) - 1, true));
    NavigationSession *nav = browser_engine_navigation(engine);
    static const char *const expected[] = {
        "under", "under/shown", "under/shown/mask"
    };
    for (unsigned i = 0; i < 3; ++i) {
        bool activate = false, changed = false;
        int x = i == 1 ? 120 : 30, y = 20;
        ScriptResult result = {0};
        if (i == 2) {
            CHECK(script_runtime_evaluate_diagnostic(nav->page.runtime,
                "document.getElementById('mask').style.visibility='visible';"
                "pocSummary='done'", "<show-layer>", &result));
            CHECK(browser_engine_advance_runtime(engine, 20, 16, NULL));
        }
        CHECK(browser_engine_pointer_event(engine, CONTROLLER_POINTER_DOWN,
            x, y, &activate, &changed)
            && browser_engine_pointer_event(engine, CONTROLLER_POINTER_UP,
                x, y, &activate, &changed)
            && browser_engine_pointer_commit_click(engine));
        CHECK(script_runtime_evaluate_diagnostic(nav->page.runtime,
            "pocSummary=hits.join('/')", "<layer-hits>", &result));
        if (strcmp(result.summary, expected[i]) != 0)
            fprintf(stderr, "layer hits: got %s, expected %s\n",
                    result.summary, expected[i]);
        CHECK(strcmp(result.summary, expected[i]) == 0);
    }
    browser_engine_destroy(engine);
    return 0;
}

static int test_pointer_transparent_map_layer(void)
{
    static const char html[] =
        "<!doctype html><meta name=viewport content='width=device-width'>"
        "<style>body{margin:0} #stage{position:relative;"
        "width:200px;height:160px} #tile,#overlay,#pin,#layer{position:absolute;inset:0}"
        "#tile,#layer{pointer-events:none} #layer{z-index:2} #pin{left:24px;top:24px;"
        "width:48px;height:48px;pointer-events:auto;background:red;z-index:1}"
        "#overlay{right:auto;bottom:auto;width:80px;height:80px;z-index:1}"
        "</style><div id=stage><div id=tile>Tile</div><div id=overlay>Overlay</div><div id=layer>"
        "<div id=pin>Pin</div></div></div>"
        "<script>var hits=[],pin=document.getElementById('pin');"
        "document.getElementById('stage').addEventListener('click',e=>"
        "{if(e.isTrusted) hits.push(e.target.id)})</script>";
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    CHECK(browser_config_apply_psp_app_defaults(&config));
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
    CHECK(engine != NULL && browser_engine_commit_html(engine,
        "https://drawing.test/", html, sizeof(html) - 1, true));
    NavigationSession *nav = browser_engine_navigation(engine);
    for (unsigned i = 0; i < 3; ++i) {
        bool activate = false, changed = false;
        int x = i == 1 ? 100 : 52, y = x;
        ScriptResult result = {0};
        if (i == 2) {
            CHECK(script_runtime_evaluate_diagnostic(nav->page.runtime,
                "pin.style.pointerEvents='inherit';pocSummary='done'",
                "<pointer-style>", &result));
            CHECK(browser_engine_advance_runtime(engine, 20, 16, NULL));
        }
        CHECK(browser_engine_pointer_event(engine, CONTROLLER_POINTER_DOWN,
            x, y, &activate, &changed)
            && browser_engine_pointer_event(engine, CONTROLLER_POINTER_UP,
                x, y, &activate, &changed)
            && activate && browser_engine_pointer_commit_click(engine));
        CHECK(script_runtime_evaluate_diagnostic(nav->page.runtime,
            "pocSummary=hits.join('/')", "<pointer-hits>", &result));
        const char *expected = i == 0 ? "pin" : i == 1 ? "pin/stage" : "pin/stage/overlay";
        if (strcmp(result.summary, expected) != 0)
            fprintf(stderr, "pointer hits: got %s, expected %s\n", result.summary, expected);
        CHECK(strcmp(result.summary, expected) == 0);
    }
    /* A fixed application pane can put a dialog after the pane's page
       contents without using pointer-events:none anywhere. */
    static const char dialog[] =
        "<style>main{position:fixed;inset:0}section{position:absolute;inset:0;"
        "z-index:10;background:white}div{height:50px}</style>"
        "<main><div id=under>behind</div><section><div id=close>close</div></section></main>"
        "<script>var clicked='';document.addEventListener('click',e=>clicked=e.target.id)</script>";
    CHECK(browser_engine_commit_html(engine, "https://drawing.test/dialog",
        dialog, sizeof(dialog) - 1, true));
    bool activate = false, changed = false;
    ScriptResult hit = {0};
    CHECK(browser_engine_pointer_event(engine, CONTROLLER_POINTER_DOWN, 22, 18,
              &activate, &changed)
          && browser_engine_pointer_event(engine, CONTROLLER_POINTER_UP, 22, 18,
              &activate, &changed)
          && activate && browser_engine_pointer_commit_click(engine)
          && script_runtime_evaluate_diagnostic(nav->page.runtime,
              "pocSummary=clicked", "<dialog-hit>", &hit)
          && strcmp(hit.summary, "close") == 0);
    CHECK(browser_engine_shutdown(engine));
    browser_engine_destroy(engine);
    return 0;
}

static int test_dynamic_map_surface(void)
{
    static const char html[] =
        "<!DOCTYPE html><meta name=viewport content='width=device-width'>"
        "<style>html,body{margin:0}.map{width:100%;height:200px;background:white;"
        "position:relative;overflow:hidden}.hit{position:absolute;top:120px;"
        "width:480px;height:200px}"
        ".parent{width:300px;height:120px;border:3px solid;padding:6px}"
        ".middle{width:50%;height:50%;padding:5px}"
        ".inner{width:50%;height:50%;box-sizing:border-box;padding:2px;border:1px solid}"
        ".half{width:50%;height:50%}</style>"
        "<main class=map id=surface><div class=hit></div></main>"
        "<section class=parent><section class=middle><div class=inner id=nested></div>"
        "</section></section>"
        "<section hidden><div class=half id=hidden></div></section>"
        "<section><div class=half id=indefinite></div></section>"
        "<script>"
        "var surface=document.getElementById('surface'),n=document.getElementById('nested'),"
        "hiddenBox=document.getElementById('hidden'),"
        "indefinite=document.getElementById('indefinite'),detached=document.createElement('div');"
        "detached.style.width='50%';var box=n.getBoundingClientRect();"
        "var sizes=[surface.clientWidth,surface.clientHeight,n.clientWidth,n.clientHeight,"
        "box.width,box.height,hiddenBox.clientWidth,hiddenBox.clientHeight,"
        "detached.clientWidth,indefinite.clientHeight].join('/');"
        "document.title=sizes;"
        "var ns='http://www.w3.org/2000/svg',svg=document.createElementNS(ns,'svg'),"
        "group=document.createElementNS(ns,'g'),line=document.createElementNS(ns,'path');"
        "var svgFactory=svg.createSVGRect,rect=svgFactory.call(svg),borrowRejected=false;"
        "var detachedRoot=document.implementation.createDocument(ns,'svg:svg').documentElement;"
        "try{svgFactory.call(line)}catch(e){borrowRejected=e instanceof TypeError}"
        "if(!(rect instanceof DOMRect)||rect.width!==0||rect.height!==0||"
        "rect.x!==0||rect.y!==0||!borrowRejected||typeof line.createSVGRect!=='undefined'||"
        "!(detachedRoot instanceof SVGSVGElement)||detachedRoot.createSVGRect().width!==0)"
        "throw Error('invalid SVG root rectangle');"
        "rect.width=7;if(rect.width!==7||svg.createSVGRect().width!==0)throw Error('shared rect');"
        "svg.setAttribute('width','480');svg.setAttribute('height','200');"
        "line.setAttribute('stroke','red');line.setAttribute('stroke-width','8');"
        "line.setAttribute('d','M70 35 L200 35');group.appendChild(line);"
        "svg.appendChild(group);surface.appendChild(svg);"
        "var dragStart=-1,dragMoves=0,dragEnd=0;"
        "surface.addEventListener('mousedown',e=>{if(e.isTrusted&&e.buttons===1)dragStart=e.clientX});"
        "document.addEventListener('mousemove',e=>{if(e.isTrusted&&e.buttons===1&&dragStart>=0)"
        "dragMoves++});"
        "document.addEventListener('mouseup',e=>{if(e.isTrusted&&e.buttons===0&&"
        "e.clientX>dragStart+24&&dragMoves>2){dragEnd++;line.setAttribute('d','M70 85 L200 85')}});"
        "</script>";
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    CHECK(browser_config_apply_psp_app_defaults(&config));
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
    CHECK(engine != NULL && browser_engine_commit_html(engine,
        "https://drawing.test/", html, sizeof(html) - 1, true));
    NavigationSession *nav = browser_engine_navigation(engine);
    const NavigationEntry *entry = navigation_current(nav);
    if (entry != NULL && strcmp(entry->title, "480/200/73/28/75/30/0/0/0/0") != 0)
        fprintf(stderr, "startup geometry: %s\n", entry->title);
    CHECK(entry != NULL
        && strcmp(entry->title, "480/200/73/28/75/30/0/0/0/0") == 0
        && browser_engine_render_frame(engine, NULL));
    size_t count = 0;
    const uint16_t *pixels = browser_engine_framebuffer(engine, &count);
    CHECK(count == 480u * 272u);
    uint16_t red = pixels[35u * 480u + 120u];
    uint16_t background = pixels[85u * 480u + 120u];
    CHECK(red == 0xf800u && background == 0xffffu);
    CHECK(test_dynamic_map_nub_drag(engine) == 0);
    ScriptResult result = {0};
    CHECK(script_runtime_evaluate_diagnostic(nav->page.runtime,
        "pocSummary=dragEnd===1&&surface.scrollTop===0?'DRAG-OK':'DRAG-FAILED'",
        "<native-drag>", &result) && strcmp(result.summary, "DRAG-OK") == 0);
    CHECK(browser_engine_render_frame(engine, NULL));
    pixels = browser_engine_framebuffer(engine, &count);
    CHECK(pixels[35u * 480u + 120u] == background
        && pixels[85u * 480u + 120u] == red);
    CHECK(browser_engine_shutdown(engine));
    BrowserEngineMetrics metrics = {0};
    CHECK(browser_engine_metrics(engine, &metrics)
        && metrics.budget_current == 0 && metrics.budget_active_allocations == 0);
    browser_engine_destroy(engine);
    return 0;
}

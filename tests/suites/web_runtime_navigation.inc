    puts("test: bounded navigation lifecycle");
    static const char nav_a[] =
        "<!doctype html><title>A</title><style>p{color:#112233}</style>"
        "<body><p>ALPHA PAGE</p></body>";
    static const char nav_b[] =
        "<!doctype html><title>B</title><style>p{color:#445566}</style>"
        "<body><p>BETA PAGE</p></body>";
    static NavigationSession navigation;
    CHECK(navigation_init(&navigation, &budget, 8));
    uint64_t cancelled_generation = navigation_begin(&navigation);
    navigation_cancel(&navigation, cancelled_generation);
    CHECK(!navigation_commit_html(&navigation, cancelled_generation,
                                  "https://example.test/cancelled", nav_a,
                                  strlen(nav_a), 480, NULL, NULL, true));
    size_t stable_navigation_bytes = 0;
    for (unsigned i = 0; i < 100; i++) {
        bool alternate = (i & 1u) != 0;
        uint64_t generation = navigation_begin(&navigation);
        CHECK(navigation_commit_html(
            &navigation, generation,
            alternate ? "https://example.test/b" : "https://example.test/a",
            alternate ? nav_b : nav_a,
            alternate ? strlen(nav_b) : strlen(nav_a),
            480, NULL, NULL, true));
        const NavigationEntry *current = navigation_current(&navigation);
        CHECK(current != NULL && strcmp(current->title,
                                        alternate ? "B" : "A") == 0);
        if (i == 20) stable_navigation_bytes = budget.current;
    }
    CHECK(navigation.history_count == 8
          && navigation.loads_started == 101
          && navigation.loads_committed == 100
          && navigation.loads_cancelled == 1
          && navigation.page_destroys == 99
          && budget.current <= stable_navigation_bytes + 1024);
    const NavigationEntry *history_entry = NULL;
    bool local = true;
    const NavigationEntry *origin = navigation_current(&navigation);
    CHECK(navigation_history_destination(&navigation, -5, &local)
          && !local && navigation_current(&navigation) == origin);
    CHECK(!navigation_move_history(&navigation, -8)
          && !navigation_move_history(&navigation, INT_MIN)
          && !navigation_move_history(&navigation, 0)
          && navigation_current(&navigation) == origin);
    CHECK(navigation_move_history(&navigation, -5) == &navigation.history[2]
          && navigation_move_history(&navigation, 5) == origin);
    CHECK(navigation_back(&navigation, &history_entry)
          && history_entry != NULL);
    navigation_set_scroll(&navigation, 123);
    CHECK(navigation_current(&navigation)->scroll_y == 123
          && navigation_forward(&navigation, &history_entry));
    navigation_set_scroll(&navigation, 321);
    CHECK(navigation_current(&navigation)->scroll_y == 321
          && navigation_back(&navigation, &history_entry)
          && navigation_current(&navigation)->scroll_y == 123
          && navigation_forward(&navigation, &history_entry)
          && navigation_current(&navigation)->scroll_y == 321);
    navigation_destroy(&navigation);
    CHECK(budget.current == 0);

    CHECK(test_image_rebuild_pressure() == 0);
    budget_install_lexbor(&budget);

    {
    puts("test: layout pressure retains exact selector results");
    static char pressure_html[96 * 1024];
    size_t pressure_length = (size_t) snprintf(pressure_html,
        sizeof(pressure_html), "<!doctype html><style>span{display:block}"
        ".item{color:#123456}");
    for (unsigned i = 0; i < 70; i++)
        pressure_length += (size_t) snprintf(pressure_html + pressure_length,
            sizeof(pressure_html) - pressure_length, ".unused%u{margin:0}", i);
    pressure_length += (size_t) snprintf(pressure_html + pressure_length,
        sizeof(pressure_html) - pressure_length, "</style><body>");
    /* Distinct values: equal styles share one payload, and reclaiming these
       must free what the pressure below asks for. */
    for (unsigned i = 0; i < 1400; i++)
        pressure_length += (size_t) snprintf(pressure_html + pressure_length,
            sizeof(pressure_html) - pressure_length,
            "<span class=item style=margin-top:%upx>row%u</span>", i, i);
    CHECK(pressure_length < sizeof(pressure_html));
    CHECK(navigation_init(&navigation, &budget, 2));
    CHECK(navigation_commit_static_html(&navigation, navigation_begin(&navigation),
        "https://pressure.test/", pressure_html, pressure_length,
        480, NULL, NULL, true)
          && navigation_complete_layout_sync(&navigation));
    LayoutReuseStats pressure_before = {0}, pressure_after = {0};
    layout_reuse_cache_stats(navigation.page.layout_reuse, &pressure_before);
    CHECK(pressure_before.matched_stores > 1000);
    uint64_t pressure_fingerprint = navigation.page.layout.text_fingerprint;
    int pressure_height = navigation.page.layout.height;
    size_t pressure_remaining = budget_remaining(&budget);
    CHECK(pressure_remaining > 768u * 1024u);
    void *pressure_charge = budget_malloc(&budget,
        pressure_remaining - 768u * 1024u);
    CHECK(pressure_charge != NULL && navigation_relayout(&navigation)
          && navigation_complete_layout_sync(&navigation));
    layout_reuse_cache_stats(navigation.page.layout_reuse, &pressure_after);
    CHECK(navigation.performance.layout_reuse_pressure_evictions == 0
        && pressure_after.matched_hits > pressure_before.matched_hits
        && navigation.page.layout.text_fingerprint == pressure_fingerprint
        && navigation.page.layout.height == pressure_height);
    budget_free(&budget, pressure_charge);
    CHECK(navigation_relayout(&navigation)
          && navigation_complete_layout_sync(&navigation));
    CHECK(navigation.page.layout.text_fingerprint == pressure_fingerprint);
    navigation_destroy(&navigation);
    CHECK(budget.current == 0);
    }

    puts("test: repeated fresh documents retain Worker lifecycle invariants");
    static const char repeated_realm_page[] =
        "<!doctype html><title>Realm lifecycle</title><body>"
        "<script>(()=>{pocSummary='pending';const ownerOrigin="
        "performance.timeOrigin,source=\"onmessage=event=>{const order=[];\"+"
        "\"addEventListener('probe',()=>{order.push('listener');\"+"
        "\"queueMicrotask(()=>order.push('micro'))});\"+"
        "\"dispatchEvent(new Event('probe'));order.push('after');\"+"
        "\"Promise.resolve().then(()=>postMessage({order:order.join(','),\"+"
        "\"clone:event.data instanceof Uint16Array&&event.data[0]===513,\"+"
        "\"realm:Object.getPrototypeOf(XMLHttpRequest)===Function.prototype\"+"
        "\"&&XMLHttpRequest instanceof Function,origin:performance.timeOrigin,\"+"
        "\"now:performance.now()}))}\",url=URL.createObjectURL(new Blob([source])),"
        "worker=new Worker(url);let retiredCallback=false;"
        "setTimeout(()=>retiredCallback=true,10000);worker.onmessage=event=>{"
        "const value=event.data,clock=Number.isFinite(value.origin)&&"
        "Number.isFinite(value.now)&&value.origin>=ownerOrigin&&value.now>=0;"
        "pocSummary=value.order==='listener,after,micro'&&value.clone&&"
        "value.realm&&clock&&!retiredCallback?'REALM-LIFECYCLE-OK':"
        "'REALM-LIFECYCLE-BAD';worker.terminate();URL.revokeObjectURL(url)};"
        "worker.postMessage(new Uint16Array([513]))})()</script>";
    static NavigationSession repeated_realm_navigation;
    CHECK(navigation_init(&repeated_realm_navigation, &budget, 2));
    navigation_enable_scripts(&repeated_realm_navigation, 4 * MIB, 1000);
    size_t repeated_realm_baseline = 0;
    for (size_t realm_generation_index = 0;
         realm_generation_index < 4; realm_generation_index++) {
        uint64_t generation = navigation_begin(&repeated_realm_navigation);
        bool committed = navigation_commit_html(
            &repeated_realm_navigation, generation,
            "https://realm-lifecycle.test/challenge",
            repeated_realm_page, strlen(repeated_realm_page), 480,
            NULL, NULL, true);
        if (!committed) {
            fprintf(stderr, "realm commit error=%s\n",
                    repeated_realm_navigation.last_error);
        }
        CHECK(committed);
        for (size_t turn = 0; turn < 8; turn++) {
            CHECK(navigation_advance_runtime(
                &repeated_realm_navigation, turn, 8));
        }
        if (strcmp(repeated_realm_navigation.page.script_result.summary,
                   "REALM-LIFECYCLE-OK") != 0) {
            fprintf(stderr,
                    "repeated realm generation=%zu summary=%s error=%s\n",
                    realm_generation_index + 1,
                    repeated_realm_navigation.page.script_result.summary,
                    repeated_realm_navigation.page.script_result.error);
        }
        CHECK(strcmp(repeated_realm_navigation.page.script_result.summary,
                     "REALM-LIFECYCLE-OK") == 0
              && repeated_realm_navigation.page.script_result.root_workers == 0u
              && repeated_realm_navigation.page.script_result
                     .root_worker_terminations == 1u);
        if (realm_generation_index == 1)
            repeated_realm_baseline = budget.current;
        if (realm_generation_index > 1)
            CHECK(budget.current <= repeated_realm_baseline + 1024u);
    }
    navigation_destroy(&repeated_realm_navigation);
    CHECK(budget.current == 0);

    puts("test: submit observes click geometry and microtasks");
    for (unsigned variant = 0; variant < 4; variant++) {
        static NavigationSession activation_navigation;
        static const char activation_page[] =
            "<!doctype html><body><form id=f><button id=send>Send</button></form>"
            "<div id=box style='width:100px'>BEFORE</div><script>"
            "var variant=0,order='';"
            "document.getElementById('send').onclick=function(e){"
            "order+='click';var b=document.getElementById('box');"
            "b.style.width='200px';b.textContent='AFTER';"
            "Promise.resolve().then(function(){order+=',micro'});"
            "if(variant===2)e.preventDefault();"
            "if(variant===3)this.remove();};"
            "document.getElementById('f').onsubmit=function(e){"
            "e.preventDefault();order+=',submit';"
            "if(variant===1)order+=','+document.getElementById('box').getBoundingClientRect().width;"
            "document.getElementById('box').textContent='SUBMITTED';};</script>";
        CHECK(navigation_init(&activation_navigation, &budget, 2));
        navigation_enable_scripts(&activation_navigation, 4 * MIB, 1000);
        CHECK(navigation_commit_html(&activation_navigation,
            navigation_begin(&activation_navigation), "https://example.test/activation",
            activation_page, strlen(activation_page), 480, NULL, NULL, true));
        char variant_script[32];
        snprintf(variant_script, sizeof(variant_script), "variant=%u", variant);
        CHECK(script_runtime_evaluate_diagnostic(activation_navigation.page.runtime,
            variant_script, "<activation-variant>", &activation_navigation.page.script_result));
        BrowserController activation_controller;
        CHECK(controller_init(&activation_controller, &activation_navigation));
        CHECK(controller_focus_node(&activation_controller, find_id(
            lxb_dom_interface_node(activation_navigation.page.document.html), "send")));
        size_t before = activation_navigation.incremental_relayouts;
        ControllerAction activation_action;
        CHECK(controller_activate(&activation_controller, &activation_action));
        CHECK(!script_runtime_has_pending_mutations(activation_navigation.page.runtime));
        CHECK(activation_navigation.incremental_relayouts == before + (variant < 2 ? 2u : 1u));
        CHECK(command_x(&activation_navigation.page.layout,
                        variant < 2 ? "SUBMITTED" : "AFTER") >= 0);
        CHECK(script_runtime_evaluate_diagnostic(activation_navigation.page.runtime,
            "pocSummary=order", "<activation-order>", &activation_navigation.page.script_result));
        CHECK(strcmp(activation_navigation.page.script_result.summary,
            variant == 0 ? "click,micro,submit" : variant == 1 ? "click,micro,submit,200"
                : "click,micro") == 0);
        navigation_destroy(&activation_navigation);
        CHECK(budget.current == 0);
    }

    puts("test: nonvisual head scripts preserve observable DOM without body layout");
    static const char *head_script_pages[] = {
        "<!doctype html><title>Head</title><style>p:empty{color:red}"
        ".card:has(script) p{color:blue}</style><body><p>PAGE</p>",
        "<!doctype html><title>Head</title><style>"
        "html:has(head>script) p{color:blue}</style><body><p>PAGE</p>",
        "<!doctype html><title>Head</title><style>head{display:block}"
        "script{display:block}</style><body><p>PAGE</p>",
        "<!doctype html><html><head></head><body><style>"
        "head:empty+body{color:blue}</style><p>PAGE</p>",
        "<!doctype html><title>Head</title><style>"
        ":is(html,body):has(script) p{color:blue}</style><body><p>PAGE</p>"
    };
    for (size_t head_case = 0; head_case < 5; head_case++) {
        static NavigationSession head_navigation;
        CHECK(navigation_init(&head_navigation, &budget, 2));
        navigation_enable_scripts(&head_navigation, 4 * MIB, 1000);
        CHECK(navigation_commit_html(
            &head_navigation, navigation_begin(&head_navigation),
            "https://example.test/head", head_script_pages[head_case],
            strlen(head_script_pages[head_case]), 480, NULL, NULL, true));
        CHECK(script_runtime_evaluate_diagnostic(
            head_navigation.page.runtime,
            "globalThis.headScript=document.createElement('script');"
            "headScript.type='application/json';headScript.textContent='{}';"
            "globalThis.headObserver=new MutationObserver(()=>{});"
            "headObserver.observe(document.head,{childList:true});"
            "document.head.appendChild(headScript);"
            "pocSummary=headObserver.takeRecords().length===1?'observed':'bad'",
            "<head-script-add>", &head_navigation.page.script_result)
            && strcmp(head_navigation.page.script_result.summary, "observed") == 0
            && script_runtime_consume_relayout(head_navigation.page.runtime)
            && navigation_relayout(&head_navigation)
            && head_navigation.incremental_relayouts == (head_case == 0 ? 0 : 1)
            && command_x(&head_navigation.page.layout, "PAGE") >= 0);
        CHECK(script_runtime_evaluate_diagnostic(
            head_navigation.page.runtime,
            "headScript.remove();"
            "pocSummary=headObserver.takeRecords().length===1?'observed':'bad';"
            "headObserver.disconnect();headScript=null;headObserver=null",
            "<head-script-remove>", &head_navigation.page.script_result)
            && strcmp(head_navigation.page.script_result.summary, "observed") == 0
            && script_runtime_consume_relayout(head_navigation.page.runtime)
            && navigation_relayout(&head_navigation)
            && head_navigation.incremental_relayouts == (head_case == 0 ? 0 : 2));
        if (head_case == 0) {
            CHECK(script_runtime_evaluate_diagnostic(
                head_navigation.page.runtime,
                "const mixed=document.createElement('script');"
                "mixed.type='application/json';document.head.appendChild(mixed);"
                "document.querySelector('p').textContent='CHANGED'",
                "<head-and-body-mutation>", &head_navigation.page.script_result)
                && script_runtime_consume_relayout(head_navigation.page.runtime)
                && navigation_relayout(&head_navigation)
                && head_navigation.incremental_relayouts == 1
                && command_x(&head_navigation.page.layout, "CHANGED") >= 0);
        }
        navigation_destroy(&head_navigation);
        CHECK(budget.current == 0);
    }

    puts("test: transient feature probes do not rebuild the connected page");
    static const char *transient_mutations[] = {
        "const f=document.createElement('fieldset');document.body.appendChild(f);"
        "f.id='probe';f.innerHTML='<input name=q>';f.setAttribute('disabled','');"
        "f.remove();const s=document.createElement('script');"
        "s.type='application/json';s.textContent='{}';"
        "document.head.appendChild(s);s.remove();",
        "document.getElementById('old').remove();",
        "const f=document.createElement('fieldset');document.body.appendChild(f);"
        "f.appendChild(document.getElementById('old'));f.remove();",
        "const f=document.createElement('fieldset');document.body.appendChild(f);",
        "const f=document.createElement('fieldset');document.body.appendChild(f);"
        "f.remove();document.getElementById('keep').textContent='CHANGED';",
        "const f=document.createElement('fieldset');"
        "f.appendChild(document.getElementById('old'));",
        "const f=document.createElement('fieldset');"
        "f.appendChild(document.getElementById('old'));"
        "document.body.appendChild(f);f.remove();"
    };
    for (size_t probe_case = 0; probe_case < 7; probe_case++) {
        static NavigationSession probe_navigation;
        static const char probe_page[] =
            "<!doctype html><title>Probe</title><style>"
            "html:has(fieldset) p{color:red}</style>"
            "<body><p id=keep>KEEP</p><p id=old>OLD</p>";
        CHECK(navigation_init(&probe_navigation, &budget, 2));
        navigation_enable_scripts(&probe_navigation, 4 * MIB, 1000);
        CHECK(navigation_commit_html(
            &probe_navigation, navigation_begin(&probe_navigation),
            "https://example.test/probe", probe_page, strlen(probe_page),
            480, NULL, NULL, true));
        CHECK(script_runtime_evaluate_diagnostic(
            probe_navigation.page.runtime,
            "globalThis.probeObserved=false;"
            "globalThis.probeObserver=new MutationObserver(()=>{probeObserved=true});"
            "probeObserver.observe(document.body,{childList:true,subtree:true});",
            "<observe-probe>", &probe_navigation.page.script_result));
        CHECK(script_runtime_evaluate_diagnostic(
            probe_navigation.page.runtime, transient_mutations[probe_case],
            "<transient-probe>", &probe_navigation.page.script_result));
        CHECK(script_runtime_evaluate_diagnostic(
            probe_navigation.page.runtime,
            "pocSummary=probeObserved||probeObserver.takeRecords().length>0?'observed':'lost'",
            "<probe-observed>", &probe_navigation.page.script_result));
        CHECK(strcmp(probe_navigation.page.script_result.summary,"observed")==0);
        CHECK(script_runtime_consume_relayout(probe_navigation.page.runtime));
        CHECK(navigation_relayout(&probe_navigation));
        CHECK(probe_navigation.incremental_relayouts == (probe_case == 0 ? 0 : 1));
        CHECK(command_x(&probe_navigation.page.layout,
                        probe_case == 4 ? "CHANGED" : "KEEP") >= 0);
        if (probe_case == 1 || probe_case == 2 || probe_case >= 5)
            CHECK(command_x(&probe_navigation.page.layout, "OLD") < 0);
        navigation_destroy(&probe_navigation);
        CHECK(budget.current == 0);
    }

    puts("test: persistent runtime and incremental relayout");
    static const char runtime_page[] =
        "<!doctype html><meta name=viewport content='width=device-width'>"
        "<title>Runtime</title><style>"
        "#status{display:block;color:#123456}"
        "#draw,#remove-on-down{display:block;width:120px;height:40px}"
        "[data-unrelated]{color:#654321}</style>"
        "<body onload=\"document.body.setAttribute('data-body-load',event.type)\">"
        "<p id=status class=ready>WAITING</p><div id=inline "
        "onclick=\"this.setAttribute('data-first',event.type);return false\"></div>"
        "<div id=draw tabindex=0></div>"
        "<div id=remove-on-down></div><a href='/next'>NEXT PAGE</a>"
        "<form action='/submit' method='post'><input id=edit name=q value='A'>"
        "<button id=go name=send value=Go>GO</button></form>"
        "<div id=prompt contenteditable=true data-placeholder='Ask anything'></div>"
        "<form id=search-form action='/search/?q='><input id=search name=q "
        "type=search value=PSP></form>"
        "<input id=password type=password value=secret>"
        "<input id=otp autocomplete='section-login one-time-code' value=123456>"
        "<script id=external src='/external.js'></script><script>"
        "localStorage.setItem('theme','psp');document.cookie='mode=reader';"
        "let ticks=0;const status=document.getElementById('status');"
        "status.addEventListener('load',()=>status.setAttribute('data-load','yes'));"
        "const edit=document.getElementById('edit');"
        "status.addEventListener('click',()=>status.setAttribute('data-pointer','yes'));"
        "const inline=document.getElementById('inline');"
        "status.setAttribute('data-inline-accepted',String(inline.dispatchEvent(new MouseEvent('click',{cancelable:true}))));"
        "inline.setAttribute('onclick',\"this.setAttribute('data-second',event.type)\");inline.dispatchEvent(new MouseEvent('click'));"
        "inline.onclick=function(event){this.setAttribute('data-third',event.type)};inline.dispatchEvent(new MouseEvent('click'));"
        "const draw=document.getElementById('draw'),drawEvents=[];"
        "for(const type of ['pointermove','mousemove','pointerdown','mousedown','focus','pointerup','mouseup','click'])draw.addEventListener(type,event=>{drawEvents.push(type==='focus'?'focus':type+':'+event.clientX+','+event.clientY+':'+event.buttons+':'+event.offsetX+','+event.offsetY);status.setAttribute('data-draw',drawEvents.join('|'))});"
        "const hoverEvents=[];for(const type of ['pointerover','pointerenter','pointerout','pointerleave','mouseover','mouseenter','mouseout','mouseleave'])draw.addEventListener(type,event=>{hoverEvents.push(type+':'+(event.relatedTarget?.id||'null'));status.setAttribute('data-hover',hoverEvents.join('|'))});"
        "document.getElementById('remove-on-down').addEventListener('pointerdown',event=>event.currentTarget.remove());"
        "const editActivation=[];for(const type of ['pointerdown','mousedown','focus','pointerup','mouseup','click'])edit.addEventListener(type,()=>{editActivation.push(type);status.setAttribute('data-edit-activation',editActivation.join('|'))});"
        "edit.addEventListener('beforeinput',event=>{status.setAttribute('data-before',event.constructor.name+':'+event.inputType+':'+event.data+':'+edit.value+':'+event.isTrusted);if(event.data==='X')event.preventDefault();});"
        "edit.addEventListener('textInput',event=>{status.setAttribute('data-text-input',event.constructor.name+':'+event.data+':'+edit.value+':'+event.isTrusted+':'+event.cancelable);if(event.data==='Y')event.preventDefault();});"
        "edit.addEventListener('input',event=>{status.setAttribute('data-value',edit.value);status.setAttribute('data-input',event.constructor.name+':'+event.inputType+':'+event.data+':'+edit.value+':'+event.isTrusted);});"
        "document.getElementById('prompt').addEventListener('input',()=>status.setAttribute('data-prompt','yes'));"
        "const go=document.getElementById('go'),activation=[];for(const type of ['pointerdown','mousedown','pointerup','mouseup','click'])go.addEventListener(type,event=>activation.push(type+':'+event.constructor.name+':'+event.isTrusted+(type==='click'?':'+event.detail+':'+event.pointerType:'')));go.addEventListener('click',()=>{status.textContent='CLICKED';status.setAttribute('data-activation',activation.join('|'));});edit.closest('form').addEventListener('submit',event=>status.setAttribute('data-submit',event.constructor.name+':'+(event.submitter===go)+':'+event.isTrusted));"
        "document.getElementById('search-form').addEventListener('submit',event=>status.setAttribute('data-search-submit',event.constructor.name+':'+(event.submitter===null)+':'+event.isTrusted));"
        "document.getElementById('external').addEventListener('load',()=>status.setAttribute('data-external','loaded'));"
        "setTimeout(()=>{ticks++;status.textContent='TIMER '+ticks;},10);"
        "</script></body>";
    static NavigationSession interactive;
    static BrowserSession browser_session;
    CHECK(browser_session_init(&browser_session, &budget, 256 * 1024));
    CHECK(navigation_init(&interactive, &budget, 4));
    navigation_attach_browser_session(&interactive, &browser_session);
    navigation_enable_scripts(&interactive, 4 * MIB, 1000);
    uint64_t runtime_generation = navigation_begin(&interactive);
    CHECK(navigation_commit_html(&interactive, runtime_generation,
                                 "https://example.test/runtime",
                                 runtime_page, strlen(runtime_page), 480,
                                 NULL, NULL, true));
    if (interactive.page.script_result.pending_tasks != 1
        || interactive.page.layout.control_count != 7) {
        lxb_dom_node_t *debug_prompt = find_id(
            lxb_dom_interface_node(interactive.page.document.html), "prompt");
        size_t debug_editable_length = 0;
        const char *debug_editable = document_attribute(
            debug_prompt, "contenteditable", &debug_editable_length);
        fprintf(stderr, "runtime pending=%zu controls=%zu error=%s\n",
                interactive.page.script_result.pending_tasks,
                interactive.page.layout.control_count,
                interactive.page.script_result.error);
        fprintf(stderr, "prompt=%p editable=%.*s length=%zu\n",
                (void *) debug_prompt, (int) debug_editable_length,
                debug_editable == NULL ? "" : debug_editable,
                debug_editable_length);
        for (size_t debug_i = 0;
             debug_i < interactive.page.layout.control_count; debug_i++) {
            fprintf(stderr, "control[%zu] type=%d node=%p\n", debug_i,
                    (int) interactive.page.layout.controls[debug_i].type,
                    (void *) interactive.page.layout.controls[debug_i].node);
        }
    }
    /* tabindex=0 makes #draw a stop beside the six controls. */
    CHECK(interactive.page.script_result.pending_tasks == 1
          && command_x(&interactive.page.layout, "WAITING") >= 0
          && interactive.page.layout.control_count == 7
          && interactive.performance.resource_fingerprint_scans == 1);
    const char *stored_theme = NULL;
    size_t stored_theme_length = 0;
    char cookie_header[128];
    CHECK(browser_session_storage_get(
              &browser_session, "https://example.test/runtime", true,
              "theme", &stored_theme, &stored_theme_length)
          && stored_theme_length == 3
          && memcmp(stored_theme, "psp", 3) == 0
          && browser_session_cookie_get(
              &browser_session, "https://example.test/runtime",
              cookie_header, sizeof(cookie_header))
          && strcmp(cookie_header, "mode=reader") == 0);
    CHECK(browser_session_cookie_set_http(
              &browser_session, "https://chatgpt.com/cdn-cgi/challenge",
              "__cf_bm=opaque; Domain=chatgpt.com; Path=/; Secure; "
              "HttpOnly; SameSite=None")
          && browser_session_cookie_get(
              &browser_session, "https://chatgpt.com/", cookie_header,
              sizeof(cookie_header))
          && cookie_header[0] == '\0'
          && browser_session_cookie_header(
              &browser_session, "https://chatgpt.com/", cookie_header,
              sizeof(cookie_header))
          && strcmp(cookie_header, "__cf_bm=opaque") == 0
          && browser_session_cookie_header(
              &browser_session, "http://chatgpt.com/", cookie_header,
              sizeof(cookie_header))
          && cookie_header[0] == '\0'
          && browser_session_cookie_header(
              &browser_session, "https://example.com/", cookie_header,
              sizeof(cookie_header))
          && cookie_header[0] == '\0');
    bool retry_set = browser_session_cookie_set_http(
              &browser_session, "https://chatgpt.com/", "retry=1; Path=/")
          && browser_session_cookie_set_http(
              &browser_session, "https://chatgpt.com/",
              "retry=gone; Path=/; Expires=Thu, 01 Jan 1970 00:00:00 GMT");
    bool retry_header = browser_session_cookie_header(
              &browser_session, "https://chatgpt.com/", cookie_header,
              sizeof(cookie_header));
    CHECK(retry_set && retry_header
          && strcmp(cookie_header, "__cf_bm=opaque") == 0
          && browser_session_cookie_set_http(
              &browser_session, "https://chatgpt.com/", "short=1; Max-Age=0")
          && browser_session_cookie_header(
              &browser_session, "https://chatgpt.com/", cookie_header,
              sizeof(cookie_header))
          && strcmp(cookie_header, "__cf_bm=opaque") == 0);
    CHECK(navigation_advance_runtime(&interactive, 5, 4)
          && interactive.page.script_result.timer_callbacks_run == 0
          && interactive.incremental_relayouts == 0);
    CHECK(navigation_dispatch_event(&interactive, "#status", "load")
          && interactive.incremental_relayouts == 1
          && interactive.performance.fast_relayouts == 1
          && interactive.performance.full_relayouts == 0
          && interactive.performance.mutation_fast_relayouts == 1
          && interactive.performance.mutation_conservative_scans == 0
          && interactive.performance.resource_fingerprint_scans == 1);
    lxb_dom_node_t *runtime_status = find_id(
        lxb_dom_interface_node(interactive.page.document.html), "status");
    size_t runtime_load_length = 0;
    const char *runtime_load = document_attribute(
        runtime_status, "data-load", &runtime_load_length);
    CHECK(runtime_load != NULL && runtime_load_length == 3
          && memcmp(runtime_load, "yes", 3) == 0);
    lxb_dom_node_t *inline_node = find_id(
        lxb_dom_interface_node(interactive.page.document.html), "inline");
    CHECK(inline_node != NULL);
    CHECK(attribute_equals(runtime_status, "data-inline-accepted", "false"));
    CHECK(attribute_equals(
        document_body_node(&interactive.page.document),
        "data-body-load", "load"));
    CHECK(attribute_equals(inline_node, "data-first", "click"));
    CHECK(attribute_equals(inline_node, "data-second", "click"));
    CHECK(attribute_equals(inline_node, "data-third", "click"));
    CHECK(script_runtime_evaluate_diagnostic(
              interactive.page.runtime,
              "(()=>{const event=new Event('probe'),descriptor="
              "Object.getOwnPropertyDescriptor(event,'isTrusted');"
              "let changed=false;try{Object.defineProperty(event,'isTrusted',"
              "{value:true})}catch(error){changed=error instanceof TypeError}"
              "pocSummary=!event.isTrusted&&descriptor.enumerable&&"
              "!descriptor.configurable&&typeof descriptor.get==='function'&&"
              "descriptor.set===undefined&&changed?'trusted-event-shape':'bad';})()",
              "<trusted-event-shape>", &interactive.page.script_result)
          && strcmp(interactive.page.script_result.summary,
                    "trusted-event-shape") == 0);
    CHECK(script_runtime_evaluate_diagnostic(
              interactive.page.runtime,
              "(()=>{const hidden=name=>typeof name!=='string'||"
              "!name.startsWith('__tilefinch');const ordinary={visible:1};"
              "pocSummary=Reflect.ownKeys(globalThis).every(hidden)&&"
              "Object.getOwnPropertyNames(globalThis).every(hidden)&&"
              "Reflect.ownKeys(Object.getOwnPropertyDescriptors(globalThis))"
              ".every(hidden)&&Reflect.ownKeys(ordinary).includes('visible')&&"
              "Object.getOwnPropertyNames(ordinary).includes('visible')?"
              "'private-global-shape':'bad';})()",
              "<private-global-shape>", &interactive.page.script_result)
          && strcmp(interactive.page.script_result.summary,
                    "private-global-shape") == 0);
    CHECK(script_runtime_evaluate_diagnostic(
              interactive.page.runtime,
              "document.getElementById('status').setAttribute("
              "'aria-label','ready')",
              "<semantic-attribute-mutation>",
              &interactive.page.script_result)
          && script_runtime_consume_relayout(interactive.page.runtime)
          && navigation_relayout(&interactive)
          && interactive.incremental_relayouts == 1
          && interactive.performance.fast_relayouts == 1
          && interactive.performance.semantic_relayout_skips == 1);
    CHECK(script_runtime_evaluate_diagnostic(
              interactive.page.runtime,
              "(()=>{const n=document.getElementById('status');"
              "const o=new MutationObserver(()=>{});"
              "o.observe(n,{attributes:true,attributeOldValue:true});"
              "for(let i=0;i<20;i++){n.setAttribute('id','status');"
              "n.setAttribute('class','ready');}"
              "const r=o.takeRecords();o.disconnect();"
              "pocSummary=r.length===40&&r.every(x=>x.oldValue==="
              "(x.attributeName==='id'?'status':'ready'))"
              "?'same-attribute-observed':'bad-observers';})()",
              "<unchanged-selector-attribute>",
              &interactive.page.script_result)
          && !script_runtime_consume_relayout(interactive.page.runtime)
          && strcmp(interactive.page.script_result.summary,
                    "same-attribute-observed") == 0);
    CHECK(navigation_advance_runtime(&interactive, 5, 4)
          && interactive.page.script_result.timer_callbacks_run == 1
          && interactive.page.script_result.runtime_ticks == 2
          && interactive.page.script_result.pending_tasks == 0
          && interactive.incremental_relayouts == 2
          && interactive.performance.fast_relayouts == 2
          && interactive.performance.mutation_fast_relayouts == 2
          /* Ordinary text replacement is typed layout-only: the second
             relayout does not repeat the whole-document resource walk. */
          && interactive.performance.resource_fingerprint_scans == 1
          && interactive.performance.relayout_us > 0
          && interactive.relayout_damage_valid
          && command_x(&interactive.page.layout, "TIMER") >= 0);
    CHECK(script_runtime_evaluate_diagnostic(
              interactive.page.runtime,
              "(()=>{const node=document.getElementById('status');"
              "node.style.color='#654321';node.style.whiteSpace='nowrap';"
              "node.style.overflowX='hidden';"
              "node.style.textOverflow='ellipsis';"
              "node.style.outline='2px dashed #123456';"
              "node.style.outlineOffset='-3px';"
              "node.style.clipPath='inset(7% round 4px)';"
              "node.style.filter='brightness(.5)';"
              "node.style.borderCollapse='collapse'})()",
              "<typed-style-mutation>", &interactive.page.script_result)
          && script_runtime_consume_relayout(interactive.page.runtime)
          && navigation_relayout(&interactive)
          && interactive.performance.fast_relayouts == 3
          && interactive.performance.full_relayouts == 0
          && interactive.performance.mutation_resource_rebuilds == 0
          && interactive.performance.resource_fingerprint_scans == 1
          && command_x(&interactive.page.layout, "TIMER") >= 0);
    CHECK(script_runtime_evaluate_diagnostic(
              interactive.page.runtime,
              "(()=>{const style=getComputedStyle("
              "document.getElementById('status')),actual=["
              "style.textOverflow,style.overflowX,style.outlineWidth,"
              "style.outlineStyle,style.outlineColor,style.outlineOffset,"
              "style.clipPath,style.filter,style.borderCollapse].join('|');"
              "globalThis.pocSummary=actual})()",
              "<compact-visual-cssom-native>",
              &interactive.page.script_result)
          && strcmp(interactive.page.script_result.summary,
                    "ellipsis|hidden|2px|dashed|rgb(18, 52, 86)|-3px|"
                    "inset(7% round 4px)|brightness(0.5)|collapse") == 0);
    /* An image-bearing inline declaration re-derives the image table
       alone; the sheet is untouched, so this is not a full rebuild. */
    CHECK(script_runtime_evaluate_diagnostic(
              interactive.page.runtime,
              "document.getElementById('status').style.backgroundImage="
              "'url(/background.png)'",
              "<typed-style-resource-mutation>",
              &interactive.page.script_result)
          && script_runtime_consume_relayout(interactive.page.runtime)
          && navigation_relayout(&interactive)
          && interactive.performance.fast_relayouts == 4
          && interactive.performance.full_relayouts == 0
          && interactive.performance.mutation_resource_rebuilds == 0
          && interactive.performance.resource_fingerprint_scans == 1);
    CHECK(script_runtime_evaluate_diagnostic(
              interactive.page.runtime,
              "const script=document.createElement('script');"
              "script.type='application/json';script.src='/data.json';"
              "document.body.appendChild(script);"
              "const anchor=document.createElement('a');"
              "anchor.href='/next';document.body.appendChild(anchor)",
              "<non-render-resource-mutations>",
              &interactive.page.script_result)
          && script_runtime_consume_relayout(interactive.page.runtime)
          && navigation_relayout(&interactive)
          && interactive.performance.fast_relayouts == 5
          && interactive.performance.full_relayouts == 0
          && interactive.performance.mutation_resource_rebuilds == 0);
    bool adopted_evaluated = script_runtime_evaluate_diagnostic(
        interactive.page.runtime,
        "(()=>{const target=document.createElement('p');"
        "target.className='constructed-native';"
        "target.textContent='ADOPTED';document.body.appendChild(target);"
        "const sheet=new CSSStyleSheet();"
        "sheet.replaceSync('.constructed-native{color:#0a1b2c}');"
        "document.adoptedStyleSheets=[sheet]})()",
        "<constructed-stylesheet-native>",
        &interactive.page.script_result);
    bool adopted_relayout_pending = adopted_evaluated
        && script_runtime_consume_relayout(interactive.page.runtime);
    bool adopted_relayout = adopted_relayout_pending
        && navigation_relayout(&interactive);
    /* The adopted sheet is a script-inserted <style>: it is appended to the
       page sheet in place rather than rebuilding it. */
    if (!adopted_relayout
        || interactive.performance.fast_relayouts != 6
        || interactive.performance.full_relayouts != 0
        || interactive.performance.mutation_resource_rebuilds != 0
        || interactive.performance.mutation_style_appends != 1
        || interactive.performance.resource_fingerprint_scans != 2) {
        fprintf(stderr,
                "constructed stylesheet native probe: eval=%d pending=%d "
                "relayout=%d fast=%zu full=%zu resource=%zu scans=%zu "
                "error=%s\n",
                adopted_evaluated, adopted_relayout_pending, adopted_relayout,
                interactive.performance.fast_relayouts,
                interactive.performance.full_relayouts,
                interactive.performance.mutation_resource_rebuilds,
                interactive.performance.resource_fingerprint_scans,
                interactive.page.script_result.error);
    }
    CHECK(adopted_relayout
          && interactive.performance.fast_relayouts == 6
          && interactive.performance.full_relayouts == 0
          && interactive.performance.mutation_resource_rebuilds == 0
          && interactive.performance.mutation_style_appends == 1
          && interactive.performance.resource_fingerprint_scans == 2);
    uint32_t adopted_text_color = UINT32_MAX;
    for (size_t command_at = 0;
         command_at < interactive.page.layout.count; command_at++) {
        const DrawCommand *command =
            &interactive.page.layout.commands[command_at];
        if (command->type == DRAW_TEXT && command->text_length == 7
            && memcmp(command->text, "ADOPTED", 7) == 0) {
            adopted_text_color = command->color;
            break;
        }
    }
    CHECK(adopted_text_color == 0x0a1b2c);
    CHECK(script_runtime_evaluate_diagnostic(
              interactive.page.runtime,
              "for(let i=0;i<40;i++)document.getElementById('status')."
              "textContent='JOURNAL '+i",
              "<mutation-journal-coalescing>",
              &interactive.page.script_result));
    CHECK(script_runtime_consume_relayout(interactive.page.runtime));
    CHECK(navigation_relayout(&interactive));
    CHECK(interactive.performance.mutation_journal_overflows == 0);
    CHECK(interactive.performance.mutation_conservative_scans == 0);
    CHECK(interactive.performance.resource_fingerprint_scans == 2);
    bool detached_image_evaluated = script_runtime_evaluate_diagnostic(
              interactive.page.runtime,
              "(()=>{const image=document.createElement('img');"
              "image.setAttribute('alt','DETACHED');image.className='card';"
              "image.setAttribute('loading','lazy');"
              "image.setAttribute('src','/first.png');"
              "image.setAttribute('width','80');"
              "image.setAttribute('height','40');"
              "document.body.appendChild(image)})()",
              "<detached-image-construction>",
              &interactive.page.script_result);
    bool detached_image_pending = detached_image_evaluated
        && script_runtime_consume_relayout(interactive.page.runtime);
    bool detached_image_relayout = detached_image_pending
        && navigation_relayout(&interactive);
    if (!detached_image_relayout
        || interactive.performance.fast_relayouts != 7
        || interactive.performance.full_relayouts != 1
        || interactive.performance.mutation_image_resource_scans != 0
        || interactive.performance.mutation_journal_overflows != 0
        || interactive.performance.resource_fingerprint_scans != 3) {
        fprintf(stderr,
                "detached image probe: eval=%d pending=%d relayout=%d "
                "fast=%zu full=%zu images=%zu overflow=%zu scans=%zu "
                "error=%s\n",
                detached_image_evaluated, detached_image_pending,
                detached_image_relayout,
                interactive.performance.fast_relayouts,
                interactive.performance.full_relayouts,
                interactive.performance.mutation_image_resource_scans,
                interactive.performance.mutation_journal_overflows,
                interactive.performance.resource_fingerprint_scans,
                interactive.page.script_result.error);
    }
    CHECK(detached_image_relayout
          && interactive.performance.fast_relayouts == 8
          && interactive.performance.full_relayouts == 0
          && interactive.performance.mutation_image_resource_scans == 0
          && interactive.performance.mutation_journal_overflows == 0
          && interactive.performance.resource_fingerprint_scans == 3);
    CHECK(script_runtime_evaluate_diagnostic(
              interactive.page.runtime,
              "(()=>{const image=document.querySelector('img.card');"
              "image.setAttribute('alt','CONNECTED');"
              "image.setAttribute('title','metadata');"
              "image.className='card ready'})()",
              "<non-resource-image-attributes>",
              &interactive.page.script_result)
          && script_runtime_consume_relayout(interactive.page.runtime)
          && navigation_relayout(&interactive)
          && interactive.performance.fast_relayouts == 9
          && interactive.performance.full_relayouts == 0
          && interactive.performance.mutation_image_resource_scans == 0
          && interactive.performance.resource_fingerprint_scans == 3);
    CHECK(script_runtime_evaluate_diagnostic(
              interactive.page.runtime,
              "document.querySelector('img.card').setAttribute("
              "'src','/second.png')",
              "<image-source-refresh>",
              &interactive.page.script_result)
          && script_runtime_consume_relayout(interactive.page.runtime)
          && navigation_relayout(&interactive)
          && interactive.performance.fast_relayouts == 10
          && interactive.performance.full_relayouts == 0
          && interactive.performance.mutation_resource_rebuilds == 0
          && interactive.performance.resource_fingerprint_scans == 4);
    CHECK(script_runtime_evaluate_diagnostic(
              interactive.page.runtime,
              "setTimeout(()=>{throw new Error('callback-probe')},0)",
              "https://example.test/callback-probe.js",
              &interactive.page.script_result)
          && navigation_advance_runtime(&interactive, 0, 4)
          && interactive.page.script_result.uncaught_callback_errors == 1
          && strstr(interactive.page.script_result.last_uncaught_callback_error,
                    "callback-probe") != NULL);
    CHECK(script_runtime_evaluate_diagnostic(
              interactive.page.runtime,
              "(()=>{const xhr=new XMLHttpRequest;let later=0;"
              "xhr.onreadystatechange=()=>{throw new Error('xhr-probe')};"
              "xhr.addEventListener('readystatechange',()=>later++);"
              "xhr.open('GET','/probe');globalThis.pocSummary="
              "'xhr-listener:'+later})()",
              "https://example.test/xhr-listener-probe.js",
              &interactive.page.script_result));
    CHECK(strcmp(interactive.page.script_result.summary,
                 "xhr-listener:1") == 0);
    CHECK(interactive.page.script_result.uncaught_callback_errors == 2);
    CHECK(strstr(interactive.page.script_result.last_uncaught_callback_error,
                 "event readystatechange") != NULL);
    CHECK(script_runtime_evaluate_diagnostic(
              interactive.page.runtime,
              "setTimeout(()=>{throw {toString(){throw Error('format refused')}}},0)",
              "https://example.test/unprintable-callback.js",
              &interactive.page.script_result)
          && navigation_advance_runtime(&interactive, 0, 4)
          && interactive.page.script_result.uncaught_callback_errors == 3);

    puts("test: controller focus, editing, and activation");
    BrowserController controller;
    CHECK(controller_init(&controller, &interactive));
    const LayoutNodeBox *pointer_box = layout_box_for_node(
        &interactive.page.layout, runtime_status);
    ControllerAction pointer_action;
    CHECK(pointer_box != NULL
          && controller_focus_at(&controller, pointer_box->x + 1,
                                 pointer_box->y + 1)
          && controller.focus_kind == CONTROLLER_FOCUS_POINTER
          && controller_activate(&controller, &pointer_action)
          && pointer_action.type == CONTROLLER_ACTION_CONTROL
          && attribute_equals(runtime_status, "data-pointer", "yes"));
    /* A detached pointer target can still have a live JS handle and a
       box in the previous layout. It must not supply a focus rectangle. */
    CHECK(controller_focused_rect(&controller, NULL, NULL, NULL, NULL));
    lxb_dom_node_t *status_parent = runtime_status->parent;
    lxb_dom_node_t *status_next = runtime_status->next;
    lxb_dom_node_remove(runtime_status);
    CHECK(!controller_focused_rect(&controller, NULL, NULL, NULL, NULL)
          && controller_focused_node(&controller) == NULL);
    if (status_next) lxb_dom_node_insert_before(status_next, runtime_status);
    else lxb_dom_node_insert_child(status_parent, runtime_status);
    CHECK(controller_focused_rect(&controller, NULL, NULL, NULL, NULL));

    lxb_dom_node_t *draw_node = find_id(
        lxb_dom_interface_node(interactive.page.document.html), "draw");
    const LayoutNodeBox *draw_box = layout_box_for_node(
        &interactive.page.layout, draw_node);
    CHECK(draw_box != NULL);
    int draw_x0 = draw_box->x + 4, draw_y0 = draw_box->y + 5;
    int draw_x1 = draw_box->x + 12, draw_y1 = draw_box->y + 15;
    bool pointer_activate = false;
    CHECK(controller_pointer_event(
              &controller, CONTROLLER_POINTER_MOVE,
              draw_x0, draw_y0, &pointer_activate)
          && !pointer_activate
          && controller_pointer_event(
              &controller, CONTROLLER_POINTER_DOWN,
              draw_x0, draw_y0, &pointer_activate)
          && !pointer_activate
          && controller_pointer_event(
              &controller, CONTROLLER_POINTER_MOVE,
              draw_x1, draw_y1, &pointer_activate)
          && !pointer_activate
          && controller_pointer_event(
              &controller, CONTROLLER_POINTER_UP,
              draw_x1, draw_y1, &pointer_activate)
          && pointer_activate);
    ControllerAction draw_action;
    CHECK(controller_activate(&controller, &draw_action)
          && draw_action.type == CONTROLLER_ACTION_CONTROL);
    char expected_draw[1024];
    snprintf(
        expected_draw, sizeof(expected_draw),
        "pointermove:%d,%d:0:4,5|mousemove:%d,%d:0:4,5|"
        "pointerdown:%d,%d:1:4,5|mousedown:%d,%d:1:4,5|focus|"
        "pointermove:%d,%d:1:12,15|mousemove:%d,%d:1:12,15|"
        "pointerup:%d,%d:0:12,15|mouseup:%d,%d:0:12,15|"
        "click:%d,%d:0:12,15",
        draw_x0, draw_y0, draw_x0, draw_y0,
        draw_x0, draw_y0, draw_x0, draw_y0,
        draw_x1, draw_y1, draw_x1, draw_y1,
        draw_x1, draw_y1, draw_x1, draw_y1,
        draw_x1, draw_y1);
    CHECK(attribute_equals(runtime_status, "data-draw", expected_draw));

    lxb_dom_node_t *remove_node = find_id(
        lxb_dom_interface_node(interactive.page.document.html),
        "remove-on-down");
    const LayoutNodeBox *remove_box = layout_box_for_node(
        &interactive.page.layout, remove_node);
    CHECK(remove_box != NULL);
    int remove_x = remove_box->x + 2, remove_y = remove_box->y + 2;
    bool hover_moved = controller_pointer_event(
        &controller, CONTROLLER_POINTER_MOVE,
        remove_x, remove_y, &pointer_activate);
    size_t hover_length = 0;
    const char *hover_value = document_attribute(
        runtime_status, "data-hover", &hover_length);
    static const char expected_hover[] =
        "pointerover:null|pointerenter:null|mouseover:null|mouseenter:null|"
        "pointerout:remove-on-down|pointerleave:remove-on-down|"
        "mouseout:remove-on-down|mouseleave:remove-on-down";
    if (!hover_moved || hover_value == NULL
        || hover_length != sizeof(expected_hover) - 1u
        || memcmp(hover_value, expected_hover, hover_length) != 0)
        fprintf(stderr, "hover move=%d value=%.*s relayout=%zu error=%s\n",
                hover_moved, (int) hover_length,
                hover_value == NULL ? "" : hover_value,
                interactive.incremental_relayouts,
                interactive.page.script_result.error);
    CHECK(hover_moved
          && attribute_equals(runtime_status, "data-hover", expected_hover));
    CHECK(controller_pointer_event(
              &controller, CONTROLLER_POINTER_DOWN,
              remove_x, remove_y, &pointer_activate)
          && controller_pointer_event(
              &controller, CONTROLLER_POINTER_UP,
              remove_x, remove_y, &pointer_activate)
          && !pointer_activate);

    const ControlRegion *edit_region = &interactive.page.layout.controls[1];
    int edit_x = edit_region->x + 1, edit_y = edit_region->y + 1;
    CHECK(controller_pointer_event(
              &controller, CONTROLLER_POINTER_DOWN,
              edit_x, edit_y, &pointer_activate)
          && controller_pointer_event(
              &controller, CONTROLLER_POINTER_UP,
              edit_x, edit_y, &pointer_activate)
          && pointer_activate
          && controller_commit_pointer_click(&controller)
          && attribute_equals(
              runtime_status, "data-edit-activation",
              "pointerdown|mousedown|focus|pointerup|mouseup|click"));

    /* A background relayout may leave a still-live old region owner while
       the new focus table represents the same link with another node. The
       retained URL must repair activation and d-pad movement in the same
       press; resolution failure must not erase that identity. */
    const LayoutDocument *stale_focus_layout = &interactive.page.layout;
    CHECK(stale_focus_layout->link_count != 0
          && stale_focus_layout->links[0].url_length != 0
          && stale_focus_layout->links[0].url_length
                 < sizeof(controller.focus_link_url));
    controller.focus_kind = CONTROLLER_FOCUS_LINK;
    controller.focus_index = 0;
    controller.focus_node = runtime_status;
    controller.focus_handle = 0;
    memcpy(controller.focus_link_url, stale_focus_layout->links[0].url,
           stale_focus_layout->links[0].url_length);
    controller.focus_link_url[stale_focus_layout->links[0].url_length] = '\0';
    controller.focus_link_url_length = stale_focus_layout->links[0].url_length;
    ControllerAction stale_link_action = {0};
    CHECK(controller_activate(&controller, &stale_link_action)
          && stale_link_action.type == CONTROLLER_ACTION_NAVIGATE
          && strcmp(stale_link_action.url,
                    "https://example.test/next") == 0);
    controller.focus_kind = CONTROLLER_FOCUS_LINK;
    controller.focus_index = 0;
    controller.focus_node = runtime_status;
    controller.focus_handle = 0;
    CHECK(controller_focus_direction(&controller, CONTROLLER_FOCUS_DOWN)
          && controller.focus_kind == CONTROLLER_FOCUS_CONTROL);

    edit_region = &interactive.page.layout.controls[1];
    CHECK(controller_focus_at(&controller, edit_region->x, edit_region->y));
    lxb_dom_node_t *edit_node = find_id(
        lxb_dom_interface_node(interactive.page.document.html), "edit");
    CHECK(edit_node && lxb_dom_element_set_attribute(lxb_dom_interface_element(edit_node),
        (const lxb_char_t *)"value", 5, (const lxb_char_t *)"A", 1));
    CHECK(controller_insert_text(&controller, "BC", 2));
    size_t edit_value_length = 0;
    const char *edit_value = document_control_value(
        edit_node, &edit_value_length);
    size_t edit_default_length = 0;
    const char *edit_default = document_attribute(
        edit_node, "value", &edit_default_length);
    CHECK(edit_value != NULL && edit_value_length == 3
          && memcmp(edit_value, "ABC", 3) == 0
          && edit_default != NULL && edit_default_length == 1u
          && memcmp(edit_default, "A", 1u) == 0
          && attribute_equals(runtime_status, "data-before",
                              "InputEvent:insertText:BC:A:true")
          && attribute_equals(runtime_status, "data-input",
                              "InputEvent:insertText:BC:ABC:true")
          && attribute_equals(runtime_status, "data-text-input",
                              "TextEvent:BC:A:true:true")
          && controller_backspace(&controller));
    edit_value = document_control_value(edit_node, &edit_value_length);
    CHECK(edit_value != NULL && edit_value_length == 2
          && memcmp(edit_value, "AB", 2) == 0
          && attribute_equals(runtime_status, "data-before",
                              "InputEvent:deleteContentBackward:null:ABC:true")
          && attribute_equals(runtime_status, "data-input",
                              "InputEvent:deleteContentBackward:null:AB:true"));
    CHECK(controller_insert_text(&controller, "X", 1));
    edit_value = document_control_value(edit_node, &edit_value_length);
    CHECK(edit_value != NULL && edit_value_length == 2
          && memcmp(edit_value, "AB", 2) == 0
          && attribute_equals(runtime_status, "data-before",
                              "InputEvent:insertText:X:AB:true")
          && attribute_equals(runtime_status, "data-input",
                              "InputEvent:deleteContentBackward:null:AB:true")
          && attribute_equals(runtime_status, "data-text-input",
                              "TextEvent:X:AB:true:true"));
    /* Cancelling textInput cancels the insertion before beforeinput. */
    CHECK(controller_insert_text(&controller, "Y", 1));
    edit_value = document_control_value(edit_node, &edit_value_length);
    CHECK(edit_value != NULL && edit_value_length == 2
          && memcmp(edit_value, "AB", 2) == 0
          && attribute_equals(runtime_status, "data-text-input",
                              "TextEvent:Y:AB:true:true")
          && attribute_equals(runtime_status, "data-before",
                              "InputEvent:insertText:X:AB:true"));

    /* A long value edits like a short one, at the caret after "AB", and a
       caller's short buffer is refused, not given a part of it. */
    char oversized[700], small[4] = "old";
    memset(oversized, 'x', sizeof(oversized));
    CHECK(document_control_value_set(&interactive.page.document, edit_node,
                                     oversized, sizeof(oversized))
          && !controller_text_value(&controller, small, sizeof(small), NULL)
          && !strcmp(small, "old")
          && controller_insert_text(&controller, "\xc3\xa9", 2));
    edit_value = document_control_value(edit_node, &edit_value_length);
    CHECK(edit_value && edit_value_length == sizeof(oversized) + 2u
          && !memcmp(edit_value, "xx\xc3\xa9x", 5)
          && controller_backspace(&controller));
    edit_value = document_control_value(edit_node, &edit_value_length);
    CHECK(edit_value && edit_value_length == sizeof(oversized));
    /* A script's value that native memory could not take is never edited or
       replaced by what is there instead. */
    document_control_value_refuse(&interactive.page.document, edit_node);
    CHECK(!controller_backspace(&controller)
          && !controller_insert_text(&controller, "y", 1)
          && !controller_text_value(&controller, small, sizeof(small), NULL));
    edit_value = document_control_value(edit_node, &edit_value_length);
    CHECK(edit_value && edit_value_length == sizeof(oversized)
          && document_control_value_set(&interactive.page.document, edit_node, "A", 1)
          && controller_replace_text(&controller, "AB", 2));
    char controller_value[8] = {0};
    size_t controller_value_length = 0;
    CHECK(controller_text_value(
              &controller, controller_value, sizeof(controller_value),
              &controller_value_length)
          && controller_value_length == 2
          && strcmp(controller_value, "AB") == 0
          && controller_replace_text(&controller, "AB", 2));
    ControllerTextInputInfo text_input_info = {0};
    CHECK(controller_text_input_info(&controller, &text_input_info)
          && text_input_info.editable
          && text_input_info.voice_allowed
          && !text_input_info.keyboard_url_mode
          && !text_input_info.multiline);
    const ControlRegion *button_region = &interactive.page.layout.controls[2];
    ControllerAction controller_action;
    CHECK(controller_focus_at(&controller, button_region->x,
                              button_region->y));
    size_t activation_relayouts = interactive.incremental_relayouts;
    CHECK(controller_activate(&controller, &controller_action));
    size_t activation_length = 0;
    const char *activation_value = document_attribute(
        runtime_status, "data-activation", &activation_length);
    if (activation_value == NULL
        || activation_length != sizeof(
            "click:PointerEvent:true:0:") - 1u) {
        fprintf(stderr, "activation value=%.*s action=%u\n",
                (int) activation_length,
                activation_value == NULL ? "" : activation_value,
                (unsigned) controller_action.type);
    }
    CHECK(controller_action.type == CONTROLLER_ACTION_FORM_SUBMIT
          && strcmp(controller_action.method, "POST") == 0
          && strcmp(controller_action.url,
                    "https://example.test/submit") == 0
          && strcmp(controller_action.body, "q=AB&send=Go") == 0
          && attribute_equals(runtime_status, "data-submit",
                              "SubmitEvent:true:true")
          && attribute_equals(
              runtime_status, "data-activation",
              "click:PointerEvent:true:0:"));
    /* One relayout for the five-event activation transaction and one for the
       separately cancelable submit default action. */
    CHECK(interactive.incremental_relayouts == activation_relayouts + 2
          && command_x(&interactive.page.layout, "CLICKED") >= 0);
    lxb_dom_node_t *next_node = interactive.page.layout.links[0].node;
    CHECK(controller_focus_node(&controller, next_node));
    ScriptResult focus_relayout_result = {0};
    CHECK(script_runtime_evaluate_diagnostic(
              interactive.page.runtime,
              "(()=>{const link=document.createElement('a');"
              "link.href='/inserted';link.textContent='INSERTED';"
              "document.body.prepend(link)})()",
              "https://example.test/focus-relayout.js",
              &focus_relayout_result)
          && navigation_relayout(&interactive)
          && interactive.page.layout.links[0].node != next_node
          && controller_activate(&controller, &controller_action)
          && controller_action.type == CONTROLLER_ACTION_NAVIGATE
          && strcmp(controller_action.url,
                    "https://example.test/next") == 0);
    const ControlRegion *editable_region = &interactive.page.layout.controls[3];
    CHECK(editable_region->type == CONTROL_EDITABLE
          && controller_focus_at(&controller, editable_region->x,
                                 editable_region->y)
          && controller_insert_text(&controller, "What can you do?", 16));
    lxb_dom_node_t *prompt_node = find_id(
        lxb_dom_interface_node(interactive.page.document.html), "prompt");
    size_t prompt_length = 0;
    lxb_char_t *prompt_text = lxb_dom_node_text_content(prompt_node,
                                                        &prompt_length);
    size_t prompt_state_length = 0;
    const char *prompt_state = document_attribute(
        runtime_status, "data-prompt", &prompt_state_length);
    CHECK(prompt_text != NULL && prompt_length == 16
          && memcmp(prompt_text, "What can you do?", 16) == 0
          && prompt_state != NULL && prompt_state_length == 3
          && memcmp(prompt_state, "yes", 3) == 0);
    lxb_dom_document_destroy_text(prompt_node->owner_document, prompt_text);
    const ControlRegion *search_region = &interactive.page.layout.controls[4];
    CHECK(search_region->type == CONTROL_INPUT);
    CHECK(controller_focus_at(&controller, search_region->x,
                              search_region->y));
    CHECK(controller_activate(&controller, &controller_action));
    CHECK(controller_action.type == CONTROLLER_ACTION_FORM_SUBMIT);
    CHECK(strcmp(controller_action.method, "GET") == 0);
    CHECK(strcmp(controller_action.url,
                 "https://example.test/search/?q=PSP") == 0);
    CHECK(controller_action.body_length == 0);
    CHECK(attribute_equals(runtime_status, "data-search-submit",
                           "SubmitEvent:true:true"));
    const ControlRegion *password_region =
        &interactive.page.layout.controls[5];
    CHECK(controller_focus_at(&controller, password_region->x,
                              password_region->y)
          && controller_text_input_info(&controller, &text_input_info)
          && text_input_info.editable
          && !text_input_info.voice_allowed);
    const ControlRegion *otp_region = &interactive.page.layout.controls[6];
    CHECK(controller_focus_at(&controller, otp_region->x, otp_region->y)
          && controller_text_input_info(&controller, &text_input_info)
          && text_input_info.editable
          && !text_input_info.voice_allowed);

    puts("test: ordered external script evaluation and load event");
    lxb_dom_node_t *external_node = find_id(
        lxb_dom_interface_node(interactive.page.document.html), "external");
    static const char external_source[] =
        "document.getElementById('status').textContent='EXTERNAL';";
    CHECK(external_node != NULL
          && navigation_evaluate_external_script(
              &interactive, external_node, external_source,
              strlen(external_source),
              "https://example.test/external.js")
          && interactive.page.script_result.external_scripts_loaded == 1
          && interactive.page.script_result.external_script_bytes
             == strlen(external_source)
          && command_x(&interactive.page.layout, "EXTERNAL") >= 0);
    size_t external_state_length = 0;
    const char *external_state = document_attribute(
        runtime_status, "data-external", &external_state_length);
    CHECK(external_state != NULL && external_state_length == 6
          && memcmp(external_state, "loaded", 6) == 0);

    puts("test: controller and JavaScript viewport scrolling");
    static const char scroll_page[] =
        "<!doctype html><meta name=viewport content='width=device-width'>"
        "<title>Scroll</title><style>"
        "#space{display:block;height:1200px}#fixed-focus{position:fixed;"
        "left:17px;top:19px;width:90px;height:30px}#nested{height:40px;"
        "overflow:auto}#nested-space{height:200px}"
        "#bounded-scene{position:relative;top:60px;height:300px}"
        "#bounded-sticky{position:sticky;top:0;height:40px}"
        "#retired-fixed{position:fixed;left:160px;top:19px;width:90px;"
        "height:30px}</style><body>"
        "<button id=bottom type=button>Bottom</button>"
        "<button id=fixed-focus type=button>Fixed focus</button>"
        "<div id=nested><div id=nested-space>nested</div></div>"
        "<section id=bounded-scene><div id=bounded-sticky>"
        "<button id=retired-fixed type=button>Retired fixed</button>"
        "</div></section><div id=space></div>"
        "<p><a id=end href=/end>END OF PAGE</a></p><script>"
        "const scrollOrder=[];globalThis.pocSummary='scroll:pending';"
        "const recordScroll=name=>{scrollOrder.push(name+':'+scrollY);"
        "globalThis.pocSummary=scrollOrder.join(',');};"
        "addEventListener('scroll',()=>recordScroll('window'));"
        "document.addEventListener('scroll',e=>{if(e.target!==document||"
        "!e.bubbles||!e.isTrusted)throw new Error('wrong document scroll');"
        "recordScroll('document')});"
        "const recordViewport=()=>recordScroll('viewport');"
        "visualViewport.addEventListener('scroll',recordViewport);"
        "document.getElementById('nested').addEventListener('scroll',"
        "()=>recordScroll('nested'));"
        "document.getElementById('bottom').addEventListener('click',"
        "()=>{const end=document.getElementById('end'),before=Math.round("
        "end.getBoundingClientRect().top);visualViewport.removeEventListener("
        "'scroll',recordViewport);visualViewport.addEventListener('scroll',"
        "()=>{scrollOrder.push('viewport-error:'+scrollY);throw new Error("
        "'expected viewport listener failure')});visualViewport."
        "addEventListener('scroll',recordViewport);scrollTo(0,32);"
        "scrollTo(0,10000);const after=Math.round(end."
        "getBoundingClientRect().top);globalThis.pocSummary=['sync',scrollY,"
        "visualViewport.pageTop,before-after].join(':');});</script></body>";
    uint64_t scroll_generation = navigation_begin(&interactive);
    CHECK(navigation_commit_html(
              &interactive, scroll_generation,
              "https://example.test/scroll", scroll_page,
              strlen(scroll_page), 480, NULL, NULL, true)
          && controller_init(&controller, &interactive)
          && interactive.page.layout.height > 272);
    int scroll_maximum = interactive.page.layout.height - 272;
    char synchronous_scroll_summary[96];
    snprintf(synchronous_scroll_summary, sizeof(synchronous_scroll_summary),
             "sync:%d:%d:%d", scroll_maximum, scroll_maximum,
             scroll_maximum);
    char dispatched_scroll_summary[256];
    snprintf(dispatched_scroll_summary, sizeof(dispatched_scroll_summary),
             "document:128,window:128,viewport:128,document:%d,window:%d,viewport-error:%d,viewport:%d",
             scroll_maximum,
             scroll_maximum, scroll_maximum, scroll_maximum);
    lxb_dom_node_t *nested_scroll_node = find_id(
        lxb_dom_interface_node(interactive.page.document.html), "nested");
    const LayoutNodeBox *nested_scroll_box = layout_box_for_node(
        &interactive.page.layout, nested_scroll_node);
    size_t scroll_compile_attempts =
        interactive.page.script_result.host_compile_attempts;
    CHECK(nested_scroll_box != NULL && nested_scroll_box->scroll_y == 0);
    CHECK(controller_scroll_by(&controller, 64, 272));
    CHECK(controller_scroll_by(&controller, 64, 272));
    CHECK(navigation_current(&interactive)->scroll_y == 128);
    CHECK(nested_scroll_box->scroll_y == 0);
    CHECK(interactive.page.script_result.host_compile_attempts
          == scroll_compile_attempts);
    CHECK(strcmp(interactive.page.script_result.summary, "scroll:pending") == 0);
    CHECK(navigation_advance_runtime(&interactive, 0, 0));
    CHECK(strcmp(interactive.page.script_result.summary,
                 "document:128,window:128,viewport:128") == 0);
    CHECK(nested_scroll_box->scroll_y == 0);
    CHECK(interactive.page.script_result.host_compile_attempts
          == scroll_compile_attempts);
    CHECK(controller_scroll_to_bottom(&controller, 272));
    CHECK(navigation_current(&interactive)->scroll_y
          == interactive.page.layout.height - 272);
    CHECK(controller_scroll_by(&controller, -100000, 272));
    CHECK(navigation_current(&interactive)->scroll_y == 0);
    CHECK(navigation_dispatch_event(&interactive, "#bottom", "click"));
    CHECK(strcmp(interactive.page.script_result.summary,
                 synchronous_scroll_summary) == 0);
    CHECK(navigation_current(&interactive)->scroll_y == scroll_maximum);
    CHECK(navigation_advance_runtime(&interactive, 0, 0));
    CHECK(strcmp(interactive.page.script_result.summary,
                 dispatched_scroll_summary) == 0);
    CHECK(interactive.page.script_result.uncaught_callback_errors == 1);
    CHECK(strstr(interactive.page.script_result.last_uncaught_callback_error,
                 "visualViewport scroll") != NULL);
    CHECK(strstr(interactive.page.script_result.last_uncaught_callback_error,
                 "expected viewport listener failure") != NULL);
    CHECK(controller_scroll_to_top(&controller, 272)
          && controller_scroll_step(&controller, 1, 0, 272)
          && navigation_current(&interactive)->scroll_y == 8
          && controller_scroll_step(&controller, 1, 60, 272)
          && navigation_current(&interactive)->scroll_y == 56
          && controller_scroll_page(&controller, 1, 272)
          && navigation_current(&interactive)->scroll_y == 294
          && controller_scroll_page(&controller, -1, 272)
          && navigation_current(&interactive)->scroll_y == 56);
    lxb_dom_node_t *fixed_focus_node = find_id(
        lxb_dom_interface_node(interactive.page.document.html),
        "fixed-focus");
    const ControlRegion *fixed_focus_region = NULL;
    int fixed_focus_x = 0;
    for (size_t i = 0; i < interactive.page.layout.control_count; i++) {
        if (interactive.page.layout.controls[i].node == fixed_focus_node) {
            fixed_focus_region = &interactive.page.layout.controls[i];
            fixed_focus_x = fixed_focus_region->x;
        }
    }
    CHECK(fixed_focus_node != NULL && fixed_focus_region != NULL
          && controller_focus_node(&controller, fixed_focus_node)
          && navigation_current(&interactive)->scroll_y == 56);
    int fixed_focus_y = 0;
    CHECK(controller_focused_rect(&controller, NULL, &fixed_focus_y,
                                  NULL, NULL)
          && fixed_focus_y == 56 + 19
          && controller_focus_at(&controller, fixed_focus_x + 1, 20)
          && navigation_current(&interactive)->scroll_y == 56);
    CHECK(script_runtime_evaluate_diagnostic(
              interactive.page.runtime,
              "globalThis.pocSummary=String(Math.round(document."
              "getElementById('fixed-focus').getBoundingClientRect().top))",
              "https://example.test/fixed-geometry.js",
              &interactive.page.script_result)
          && strcmp(interactive.page.script_result.summary, "19") == 0);

    /* A fixed control nested in a finite sticky scene retires with that
       scene.  Its focus, hit-test, and DOM geometry must all stop reporting
       the viewport-fixed position at the exact paint boundary.  The scene's
       relative offset also proves that the retained boundary followed the
       translated command range. */
    lxb_dom_node_t *retired_fixed_node = find_id(
        lxb_dom_interface_node(interactive.page.document.html),
        "retired-fixed");
    const LayoutNodeBox *retired_fixed_box = layout_box_for_node(
        &interactive.page.layout, retired_fixed_node);
    size_t retired_fixed_control = SIZE_MAX;
    for (size_t i = 0; i < interactive.page.layout.control_count; i++) {
        if (interactive.page.layout.controls[i].node == retired_fixed_node) {
            retired_fixed_control = i;
            break;
        }
    }
    const FixedRange *retired_fixed_range = NULL;
    for (size_t i = 0; i < interactive.page.layout.fixed_count; i++) {
        const FixedRange *candidate = &interactive.page.layout.fixed_ranges[i];
        if (retired_fixed_control >= candidate->control_start
            && retired_fixed_control < candidate->control_end) {
            retired_fixed_range = candidate;
            break;
        }
    }
    CHECK(retired_fixed_node != NULL && retired_fixed_box != NULL
          && retired_fixed_control != SIZE_MAX
          && retired_fixed_range != NULL
          && retired_fixed_range->scroll_end != INT_MAX
          && retired_fixed_range->scroll_end > 60
          && retired_fixed_range->scroll_end < scroll_maximum);
    const ControlRegion *retired_fixed_region =
        &interactive.page.layout.controls[retired_fixed_control];
    int retired_active_scroll = retired_fixed_range->scroll_end - 1;
    CHECK(navigation_set_scroll(&interactive, retired_active_scroll)
          && controller_focus_node(&controller, retired_fixed_node));
    int retired_active_y = 0;
    CHECK(controller_focused_rect(&controller, NULL, &retired_active_y,
                                  NULL, NULL));
    int retired_active_client_y = retired_active_y - retired_active_scroll;
    CHECK(retired_active_client_y >= 0
          && retired_active_client_y < controller.viewport_height
          && navigation_set_scroll(
                 &interactive, retired_fixed_range->scroll_end));
    int retired_document_y = 0;
    bool retired_rect_ok = controller_focused_rect(
        &controller, NULL, &retired_document_y, NULL, NULL);
    bool retired_hit = controller_focus_at(
        &controller, retired_fixed_region->x + 1,
        retired_active_client_y + 1);
    CHECK(retired_rect_ok
          && retired_document_y == retired_fixed_box->y
          && (!retired_hit
              || controller_focused_node(&controller)
                     != retired_fixed_node)
          && navigation_set_scroll(
                 &interactive, retired_fixed_range->scroll_end));
    char retired_geometry_expected[32];
    snprintf(retired_geometry_expected, sizeof(retired_geometry_expected),
             "%d", retired_fixed_box->y - retired_fixed_range->scroll_end);
    bool retired_geometry_ok = script_runtime_evaluate_diagnostic(
        interactive.page.runtime,
        "globalThis.pocSummary=String(Math.round(document."
        "getElementById('retired-fixed').getBoundingClientRect().top))",
        "https://example.test/retired-fixed-geometry.js",
        &interactive.page.script_result);
    CHECK(retired_geometry_ok
          && strcmp(interactive.page.script_result.summary,
                    retired_geometry_expected) == 0);
    CHECK(controller_scroll_to_bottom(&controller, 272));
    int tall_page_scroll = navigation_current(&interactive)->scroll_y;
    CHECK(script_runtime_evaluate_diagnostic(
              interactive.page.runtime,
              "document.getElementById('space').style.height='8px'",
              "https://example.test/shrink-scroll.js",
              &interactive.page.script_result)
          && script_runtime_consume_relayout(interactive.page.runtime)
          && navigation_relayout(&interactive));
    int shrunken_maximum = viewport_max_scroll_css(
        &interactive.viewport, interactive.page.layout.height);
    CHECK(tall_page_scroll > shrunken_maximum
          && navigation_current(&interactive)->scroll_y == shrunken_maximum);
    CHECK(script_runtime_evaluate_diagnostic(
              interactive.page.runtime,
              "document.getElementById('space').style.height='1200px'",
              "https://example.test/restore-scroll.js",
              &interactive.page.script_result)
          && script_runtime_consume_relayout(interactive.page.runtime)
          && navigation_relayout(&interactive));
    lxb_dom_node_t *end_node = find_id(
        lxb_dom_interface_node(interactive.page.document.html), "end");
    CHECK(controller_scroll_to_top(&controller, 272)
          && controller_focus_node(&controller, end_node)
          && navigation_current(&interactive)->scroll_y > 0);
    int focused_y = 0, focused_height = 0;
    CHECK(controller_focused_rect(&controller, NULL, &focused_y, NULL,
                                  &focused_height));
    int focused_scroll = navigation_current(&interactive)->scroll_y;
    CHECK(focused_y >= focused_scroll
          && focused_y + focused_height
             <= focused_scroll + controller.viewport_height);
    CHECK(controller_focus_at(&controller,
                              interactive.page.layout.links[0].x,
                              focused_y - focused_scroll));

    puts("test: pointer coordinates follow a scaled CSS viewport");
    static const char scaled_pointer_page[] =
        "<!doctype html><meta name=viewport content='width=320'>"
        "<style>#scaled{width:100px;height:50px}</style><body>"
        "<div id=scaled></div><p id=scaled-result></p><script>"
        "document.getElementById('scaled').addEventListener("
        "'pointermove',event=>"
        "document.getElementById('scaled-result').setAttribute('data-point',"
        "[event.clientX,event.clientY,event.offsetX,event.offsetY,"
        "event.buttons].join(',')))</script>";
    uint64_t scaled_pointer_generation = navigation_begin(&interactive);
    CHECK(navigation_commit_html(
              &interactive, scaled_pointer_generation,
              "https://example.test/scaled-pointer", scaled_pointer_page,
              strlen(scaled_pointer_page), 480, NULL, NULL, true)
          && interactive.viewport.css_width == 320
          && interactive.viewport.device_width == 480
          && controller_init(&controller, &interactive));
    lxb_dom_node_t *scaled_node = find_id(
        lxb_dom_interface_node(interactive.page.document.html), "scaled");
    lxb_dom_node_t *scaled_result = find_id(
        lxb_dom_interface_node(interactive.page.document.html),
        "scaled-result");
    const LayoutNodeBox *scaled_box = layout_box_for_node(
        &interactive.page.layout, scaled_node);
    CHECK(scaled_box != NULL);
    int scaled_box_x = scaled_box->x, scaled_box_y = scaled_box->y;
    int scaled_device_x = viewport_css_to_device(
        &interactive.viewport, scaled_box_x + 15);
    int scaled_device_y = viewport_css_to_device(
        &interactive.viewport, scaled_box_y + 10);
    int scaled_client_x = viewport_device_to_css(
        &interactive.viewport, scaled_device_x);
    int scaled_client_y = viewport_device_to_css(
        &interactive.viewport, scaled_device_y);
    CHECK(controller_pointer_event(
        &controller, CONTROLLER_POINTER_MOVE,
        scaled_device_x, scaled_device_y, &pointer_activate));
    char scaled_expected[64];
    snprintf(
        scaled_expected, sizeof(scaled_expected), "%d,%d,%d,%d,0",
        scaled_client_x, scaled_client_y,
        scaled_client_x - scaled_box_x,
        scaled_client_y - scaled_box_y);
    size_t scaled_actual_length = 0;
    const char *scaled_actual = document_attribute(
        scaled_result, "data-point", &scaled_actual_length);
    if (scaled_actual == NULL
        || strlen(scaled_expected) != scaled_actual_length
        || memcmp(scaled_actual, scaled_expected, scaled_actual_length) != 0) {
        fprintf(
            stderr, "scaled pointer expected=%s actual=%.*s error=%s\n",
            scaled_expected, (int) scaled_actual_length,
            scaled_actual == NULL ? "" : scaled_actual,
            interactive.page.script_result.error);
    }
    CHECK(attribute_equals(
        scaled_result, "data-point", scaled_expected));

    puts("test: native pointer clicks cross shadow boundaries");
    static const char shadow_pointer_page[] =
        "<!doctype html><body><div id=shadow-host></div><script>"
        "const host=document.getElementById('shadow-host'),"
        "root=host.attachShadow({mode:'closed'}),"
        "target=document.createElement('span');target.id='shadow-target';"
        "root.appendChild(target);let seen=[];"
        "target.addEventListener('click',()=>seen.push('target'));"
        "host.addEventListener('click',()=>seen.push('host'));"
        "document.addEventListener('click',()=>{seen.push('document');"
        "pocSummary=seen.join(',')})</script></body>";
    uint64_t shadow_pointer_generation = navigation_begin(&interactive);
    CHECK(navigation_commit_html(
        &interactive, shadow_pointer_generation,
        "https://example.test/shadow-pointer", shadow_pointer_page,
        strlen(shadow_pointer_page), 480, NULL, NULL, true));
    lxb_dom_node_t *shadow_pointer_target = find_id(
        lxb_dom_interface_node(interactive.page.document.html),
        "shadow-target");
    CHECK(shadow_pointer_target != NULL
          && navigation_dispatch_node_pointer(
              &interactive, shadow_pointer_target, 5u,
              12, 12, 1, 1, 0u)
          && strcmp(interactive.page.script_result.summary,
                    "target,host,document") == 0);

    puts("test: dynamically installed inline pointer handlers reopen dispatch");
    static const char dynamic_pointer_page[] =
        "<!doctype html><style>#dynamic-pointer{width:80px;height:30px}"
        "</style><body><div id=dynamic-pointer></div><script>"
        "document.getElementById('dynamic-pointer').setAttribute("
        "'onmousemove',\"this.setAttribute('data-move',event.type)\")"
        "</script></body>";
    uint64_t dynamic_pointer_generation = navigation_begin(&interactive);
    CHECK(navigation_commit_html(
              &interactive, dynamic_pointer_generation,
              "https://example.test/dynamic-pointer", dynamic_pointer_page,
              strlen(dynamic_pointer_page), 480, NULL, NULL, true)
          && interactive.page.document.pointer_event_attributes_present
          && controller_init(&controller, &interactive));
    lxb_dom_node_t *dynamic_pointer_node = find_id(
        lxb_dom_interface_node(interactive.page.document.html),
        "dynamic-pointer");
    const LayoutNodeBox *dynamic_pointer_box = layout_box_for_node(
        &interactive.page.layout, dynamic_pointer_node);
    CHECK(dynamic_pointer_box != NULL
          && controller_pointer_event(
              &controller, CONTROLLER_POINTER_MOVE,
              dynamic_pointer_box->x + 3, dynamic_pointer_box->y + 4,
              &pointer_activate)
          && attribute_equals(
              dynamic_pointer_node, "data-move", "mousemove"));

    puts("test: bounded session persistence and cache");
    static const unsigned char cached_script[] = "cached-resource";
    CHECK(browser_session_cache_put(
              &browser_session, "https://example.test/external.js",
              cached_script, sizeof(cached_script) - 1));
    const unsigned char *cached_result = NULL;
    size_t cached_result_length = 0;
    CHECK(browser_session_cache_get(
              &browser_session, "https://example.test/external.js",
              &cached_result, &cached_result_length)
          && cached_result_length == sizeof(cached_script) - 1
          && memcmp(cached_result, cached_script,
                    cached_result_length) == 0);
    static const char persisted_page[] =
        "<!doctype html><title>Persisted</title><body>"
        "<p id=persist>MISS</p><script>"
        "if(localStorage.getItem('theme')==='psp'&&document.cookie.includes('mode=reader'))document.getElementById('persist').textContent='PERSISTED';"
        "</script></body>";
    uint64_t persisted_generation = navigation_begin(&interactive);
    CHECK(navigation_commit_html(
              &interactive, persisted_generation,
              "https://example.test/second", persisted_page,
              strlen(persisted_page), 480, NULL, NULL, true)
          && command_x(&interactive.page.layout, "PERSISTED") >= 0);
    /* A truncated ARIA name is not proof that no selector can observe it.
       Both long names deliberately share the renderer journal prefix. */
    CHECK(script_runtime_evaluate_diagnostic(interactive.page.runtime,
        "var longStyle=document.createElement('style');"
        "longStyle.textContent='[aria-long-render-dependency-attribute-two=yes]"
        "{color:#123456}';document.head.appendChild(longStyle);",
        "<long-attribute-style>", &interactive.page.script_result));
    CHECK(script_runtime_consume_relayout(interactive.page.runtime)
          && navigation_relayout(&interactive));
    size_t long_attribute_overflows = interactive.performance.mutation_journal_overflows;
    CHECK(script_runtime_evaluate_diagnostic(interactive.page.runtime,
        "var longTarget=document.getElementById('persist');"
        "for(let i=0;i<300;i++){"
        "longTarget.setAttribute('aria-long-render-dependency-attribute-one',String(i));"
        "longTarget.setAttribute('aria-long-render-dependency-attribute-two',String(i));}"
        "longTarget.setAttribute('aria-long-render-dependency-attribute-two','yes');",
        "<long-attribute-render>", &interactive.page.script_result));
    CHECK(script_runtime_consume_relayout(interactive.page.runtime)
          && navigation_relayout(&interactive));
    bool long_attribute_color = false;
    for (size_t i = 0; i < interactive.page.layout.count; i++) {
        const DrawCommand *command = &interactive.page.layout.commands[i];
        if (command->type == DRAW_TEXT && command->text_length == 9u
            && memcmp(command->text, "PERSISTED", 9u) == 0)
            long_attribute_color = command->color == 0x123456;
    }
    CHECK(long_attribute_color
          && interactive.performance.mutation_journal_overflows
              == long_attribute_overflows);
    navigation_destroy(&interactive);
    browser_session_destroy(&browser_session);
    CHECK(budget.current == 0);

    puts("test: late initialization keeps retained style answers");
    {
        /* Enough elements for a page reuse cache and enough rules for its
           retained matched-rule table. */
        static char late_page[32768];
        static const char late_head[] =
            "<!doctype html><meta name=viewport content='width=device-width'>"
            "<title>Late</title><style>"
            ".a{color:#111111}.b{color:#222222}.k .a{color:#333333}"
            "#host>.a:first-child{color:#444444}";
        size_t late_length = sizeof(late_head) - 1u;
        memcpy(late_page, late_head, late_length);
        for (unsigned i = 0; i < 64; i++) {
            char rule[32];
            int written = snprintf(rule, sizeof(rule), ".pad%u{margin:0}", i);
            CHECK(written > 0 && (size_t) written < sizeof(late_page) - late_length);
            memcpy(late_page + late_length, rule, (size_t) written);
            late_length += (size_t) written;
        }
        static const char late_body[] =
            "</style><body><div id=host><p class=a>first</p>";
        CHECK(sizeof(late_body) - 1u < sizeof(late_page) - late_length);
        memcpy(late_page + late_length, late_body, sizeof(late_body) - 1u);
        late_length += sizeof(late_body) - 1u;
        for (unsigned i = 0; i < 300; i++) {
            char item[40];
            int written = snprintf(item, sizeof(item), "<p class=a>m%u</p>", i);
            CHECK(written > 0 && (size_t) written < sizeof(late_page) - late_length);
            memcpy(late_page + late_length, item, (size_t) written);
            late_length += (size_t) written;
        }
        static const char late_tail[] = "<p class=a>middle</p></div></body>";
        CHECK(sizeof(late_tail) - 1u < sizeof(late_page) - late_length);
        memcpy(late_page + late_length, late_tail, sizeof(late_tail) - 1u);
        late_length += sizeof(late_tail) - 1u;
        CHECK(browser_session_init(&browser_session, &budget, 256 * 1024));
        CHECK(navigation_init(&interactive, &budget, 4));
        navigation_attach_browser_session(&interactive, &browser_session);
        navigation_enable_scripts(&interactive, 4 * MIB, 1000);
        uint64_t late_generation = navigation_begin(&interactive);
        CHECK(navigation_commit_html(&interactive, late_generation,
                                     "https://example.test/late", late_page,
                                     late_length, 480, NULL, NULL, true));
        CHECK(interactive.page.layout_reuse != NULL
              && late_init_text_color(&interactive.page.layout, "first") == 0x444444
              && late_init_text_color(&interactive.page.layout, "middle") == 0x111111);
        /* A subtree inserted from a detached tree scopes the invalidation to
           its parent instead of resetting the cache. */
        size_t resets = interactive.performance.layout_reuse_full_resets;
        size_t scans = interactive.performance.mutation_image_resource_scans;
        CHECK(script_runtime_evaluate_diagnostic(interactive.page.runtime,
                  "const p=document.createElement('p');p.className='b';"
                  "p.textContent='late';document.getElementById('host').appendChild(p)",
                  "<late-insert>", &interactive.page.script_result)
              && script_runtime_consume_relayout(interactive.page.runtime)
              && navigation_relayout(&interactive));
        CHECK(interactive.performance.layout_reuse_full_resets == resets
              && late_init_text_color(&interactive.page.layout, "late") == 0x222222
              && late_init_text_color(&interactive.page.layout, "first") == 0x444444);
        /* A body class no rule depends on neither rescans images nor drops
           retained lists beyond the body's own. */
        size_t token_invalidations =
            interactive.performance.layout_reuse_matched_token_invalidations;
        CHECK(script_runtime_evaluate_diagnostic(interactive.page.runtime,
                  "document.body.className='zz'", "<late-body-class>",
                  &interactive.page.script_result)
              && script_runtime_consume_relayout(interactive.page.runtime)
              && navigation_relayout(&interactive));
        CHECK(interactive.performance.layout_reuse_full_resets == resets
              && interactive.performance.mutation_image_resource_scans == scans
              && interactive.performance.layout_reuse_matched_token_invalidations
                     == token_invalidations + 1
              && interactive.performance.layout_reuse_matched_token_dropped <= 8);
        /* A class a relational rule depends on restyles what that rule can
           select, exactly. */
        CHECK(script_runtime_evaluate_diagnostic(interactive.page.runtime,
                  "document.getElementById('host').className='k'",
                  "<late-host-class>", &interactive.page.script_result)
              && script_runtime_consume_relayout(interactive.page.runtime)
              && navigation_relayout(&interactive));
        CHECK(interactive.performance.layout_reuse_full_resets == resets
              && late_init_text_color(&interactive.page.layout, "middle") == 0x333333
              && late_init_text_color(&interactive.page.layout, "first") == 0x444444);
        /* A script-inserted <style> is appended in place, not rebuilt. */
        size_t rebuilds = interactive.performance.mutation_resource_rebuilds;
        CHECK(script_runtime_evaluate_diagnostic(interactive.page.runtime,
                  "const s=document.createElement('style');"
                  "s.appendChild(document.createTextNode('.k .a{color:#555555}'));"
                  "document.head.appendChild(s)", "<late-style>",
                  &interactive.page.script_result)
              && script_runtime_consume_relayout(interactive.page.runtime)
              && navigation_relayout(&interactive));
        CHECK(interactive.performance.mutation_resource_rebuilds == rebuilds
              && interactive.performance.mutation_style_appends == 1
              && interactive.performance.layout_reuse_full_resets == resets
              && late_init_text_color(&interactive.page.layout, "middle") == 0x555555
              && late_init_text_color(&interactive.page.layout, "first") == 0x444444
              && late_init_text_color(&interactive.page.layout, "late") == 0x222222);
        /* A module-sized sheet (well past the old 64-rule tracking cap) that
           also moves the parse context with a :root custom property keeps
           the retained lists: only the elements its fast keys can select
           lose theirs, and nothing matches .pad*. */
        {
            LayoutReuseStats before = {0}, after = {0};
            layout_reuse_cache_stats(interactive.page.layout_reuse, &before);
            CHECK(script_runtime_evaluate_diagnostic(interactive.page.runtime,
                      "const big=document.createElement('style');"
                      "let css=':root{--late:1}';"
                      "for(let i=0;i<120;i++)css+='.pad'+i+'{color:#0'+(i%10)+'0000}';"
                      "big.appendChild(document.createTextNode(css));"
                      "document.head.appendChild(big)", "<late-big-style>",
                      &interactive.page.script_result)
                  && script_runtime_consume_relayout(interactive.page.runtime)
                  && navigation_relayout(&interactive));
            layout_reuse_cache_stats(interactive.page.layout_reuse, &after);
            CHECK(interactive.performance.mutation_resource_rebuilds == rebuilds
                  && interactive.performance.mutation_style_appends == 2
                  && interactive.performance.layout_reuse_full_resets == resets
                  && after.stylesheet_appends == before.stylesheet_appends + 1
                  && after.matched_misses - before.matched_misses <= 2
                  && after.matched_hits > before.matched_hits + 200
                  && late_init_text_color(&interactive.page.layout, "middle") == 0x555555
                  && late_init_text_color(&interactive.page.layout, "late") == 0x222222);
            if (after.matched_misses - before.matched_misses > 2) {
                fprintf(stderr, "big-append matched hits=%zu/%zu misses=%zu/%zu "
                        "appends=%zu\n", before.matched_hits, after.matched_hits,
                        before.matched_misses, after.matched_misses,
                        after.stylesheet_appends);
            }
        }
        /* Another module-sized block whose keyed rules do select existing
           elements (by class, id and tag): exactly their retained lists go,
           decided through the hashed fast-key set, and they restyle; the
           elements carrying none of its keys keep their computed styles. */
        {
            LayoutReuseStats before = {0}, after = {0};
            layout_reuse_cache_stats(interactive.page.layout_reuse, &before);
            CHECK(script_runtime_evaluate_diagnostic(interactive.page.runtime,
                      "const keyed=document.createElement('style');"
                      "let text='';for(let i=0;i<40;i++)text+='.gap'+i+'{margin:0}';"
                      "text+='.b{color:#123123}#host{padding:0}html{margin:0}';"
                      "keyed.appendChild(document.createTextNode(text));"
                      "document.head.appendChild(keyed)", "<late-keyed-style>",
                      &interactive.page.script_result)
                  && script_runtime_consume_relayout(interactive.page.runtime)
                  && navigation_relayout(&interactive));
            layout_reuse_cache_stats(interactive.page.layout_reuse, &after);
            CHECK(interactive.performance.mutation_resource_rebuilds == rebuilds
                  && interactive.performance.mutation_style_appends == 3
                  && late_init_text_color(&interactive.page.layout, "late") == 0x123123
                  && late_init_text_color(&interactive.page.layout, "middle") == 0x555555
                  && after.matched_misses - before.matched_misses <= 8
                  && (after.style_misses - before.style_misses) * 8
                         < after.style_hits - before.style_hits);
        }
        /* A stylesheet link is a new source too: it is inserted in place
           (this page loads without external resources, so like a rebuild it
           contributes no rule). */
        CHECK(script_runtime_evaluate_diagnostic(interactive.page.runtime,
                  "const l=document.createElement('link');l.rel='stylesheet';"
                  "l.href='/late.css';document.head.appendChild(l)",
                  "<late-link>", &interactive.page.script_result)
              && script_runtime_consume_relayout(interactive.page.runtime)
              && navigation_relayout(&interactive));
        CHECK(interactive.performance.mutation_resource_rebuilds == rebuilds
              && interactive.performance.mutation_style_appends == 4
              && late_init_text_color(&interactive.page.layout, "middle") == 0x555555);
        /* Interning a generated string leaves styles outside the source's
           subject keys valid, while the new pseudo must still render. */
        {
            LayoutReuseStats before = {0}, after = {0};
            layout_reuse_cache_stats(interactive.page.layout_reuse, &before);
            CHECK(script_runtime_evaluate_diagnostic(interactive.page.runtime,
                      "const labelSheet=document.createElement('style');"
                      "labelSheet.textContent=\".b::before{content:'Added label';"
                      "display:block;color:#135724}\";"
                      "document.head.appendChild(labelSheet)", "<late-generated-label>",
                      &interactive.page.script_result)
                  && script_runtime_consume_relayout(interactive.page.runtime)
                  && navigation_relayout(&interactive));
            layout_reuse_cache_stats(interactive.page.layout_reuse, &after);
            CHECK(interactive.performance.mutation_style_appends == 5
                  && late_init_text_color(&interactive.page.layout, "Added label") == 0x135724
                  && late_init_text_color(&interactive.page.layout, "middle") == 0x555555
                  && after.style_misses - before.style_misses < 16
                  && after.style_hits - before.style_hits > 200);
        }
        navigation_destroy(&interactive);
        browser_session_destroy(&browser_session);
        CHECK(budget.current == 0);
    }

    puts("test: shadow roots declared in the markup");
    for (int scripts = 0; scripts < 2; scripts++) {
        static const char html[] =
            "<!doctype html><style>p{color:#334455}</style><body>"
            "<div id=h><template shadowrootmode=open><style>p{color:#ff0000}"
            "</style><svg><template></template></svg><p>shadow-probe</p>"
            "<slot></slot></template>"
            "<p>light-probe</p></div>"
            "<ul><template shadowrootmode=open><p>refused-probe</p>"
            "</template></ul>"
            "<script>var o=[h.shadowRoot.mode,h.children.length,h.innerHTML,"
            "h.shadowRoot.querySelector('slot').assignedNodes().length];"
            "h.attachShadow({mode:'open'});o.push(h.shadowRoot.innerHTML);"
            "h.shadowRoot.innerHTML='<p>script-probe</p>';"
            "try{h.attachShadow({mode:'open'})}catch(e){o.push(e.name)}"
            "globalThis.pocSummary=o.join()</script>";
        CHECK(navigation_init(&interactive, &budget, 4));
        if (scripts != 0) {
            navigation_enable_scripts(&interactive, 4 * MIB, 1000);
            navigation_enable_document_scripts(&interactive, 4, 32 * 1024,
                                               16 * 1024, 1000);
        }
        CHECK(navigation_commit_html(&interactive,
            navigation_begin(&interactive), "https://example.test/declared",
            html, sizeof(html) - 1, 480, NULL, NULL, true));
        if (scripts == 0) {
            CHECK(late_init_text_color(&interactive.page.layout,
                "shadow-probe") == 0xff0000);
            CHECK(late_init_text_color(&interactive.page.layout,
                "light-probe") == 0x334455);
        } else {
            CHECK(late_init_text_color(&interactive.page.layout,
                "script-probe") == 0x000000);
            CHECK(script_runtime_evaluate_diagnostic(interactive.page.runtime,
                "globalThis.pocSummary=o.join()", "<declared-roots>",
                &interactive.page.script_result));
            CHECK(strcmp(interactive.page.script_result.summary,
                "open,1,<p>light-probe</p>,1,,NotSupportedError") == 0);
        }
        navigation_destroy(&interactive);
        CHECK(budget.current == 0);
    }

    puts("test: destructive style mutation cannot use append-only rebuild");
    {
        static const char html[] =
            "<!doctype html><style>p{color:#334455}</style><body>"
            "<div id=holder><style>@font-face{font-family:x;src:url(x)}"
            "p{color:#ff0000}</style></div>"
            "<p>removed-style-probe</p>";
        CHECK(navigation_init(&interactive, &budget, 4));
        navigation_enable_scripts(&interactive, 4 * MIB, 1000);
        uint64_t generation = navigation_begin(&interactive);
        CHECK(navigation_commit_html(&interactive, generation,
            "https://example.test/removed-style", html, sizeof(html) - 1,
            480, NULL, NULL, true));
        CHECK(late_init_text_color(&interactive.page.layout,
            "removed-style-probe") == 0xff0000);
        /* A sheet with a font cannot be taken out in place. Allocate before
           removal: reusing the retired style's address can
           accidentally trigger the known-source fallback and mask the bug. */
        CHECK(script_runtime_evaluate_diagnostic(interactive.page.runtime,
            "var added=document.createElement('style');"
            "added.textContent='p{padding:0}';"
            "document.getElementById('holder').innerHTML='';"
            "document.head.appendChild(added);", "<removed-style>",
            &interactive.page.script_result)
            && script_runtime_consume_relayout(interactive.page.runtime)
            && navigation_relayout(&interactive));
        CHECK(late_init_text_color(&interactive.page.layout,
            "removed-style-probe") == 0x334455);
        CHECK(interactive.performance.mutation_style_appends == 0);
        navigation_destroy(&interactive);
        CHECK(budget.current == 0);
    }

    puts("test: a script-built style sheet over 256 KiB applies");
    {
        /* As a page that loads its CSS late: one Text node holding the
           whole sheet goes into a <style>, which goes into <head>.
           createTextNode used to return null above 256 KiB. */
        static const char html[] =
            "<!doctype html><head></head><body><p>large-sheet-probe</p>";
        CHECK(navigation_init(&interactive, &budget, 4));
        navigation_enable_scripts(&interactive, 8 * MIB, 1000);
        uint64_t generation = navigation_begin(&interactive);
        CHECK(navigation_commit_html(&interactive, generation,
            "https://example.test/large-sheet", html, sizeof(html) - 1,
            480, NULL, NULL, true));
        CHECK(script_runtime_evaluate_diagnostic(interactive.page.runtime,
            "var d=document.createElement('STYLE');d.type='text/css';"
            "d.appendChild(document.createTextNode("
            "'/*'+'x'.repeat(300000)+'*/p{color:#2a4b6c}'));"
            "document.getElementsByTagName('HEAD')[0].appendChild(d);",
            "<large-sheet>", &interactive.page.script_result)
            && script_runtime_consume_relayout(interactive.page.runtime)
            && navigation_relayout(&interactive));
        CHECK(late_init_text_color(&interactive.page.layout,
            "large-sheet-probe") == 0x2a4b6c);
        navigation_destroy(&interactive);
        CHECK(budget.current == 0);
    }

    puts("test: node retirement scopes removals and innerHTML replacements");
    {
        /* Enough elements and rules for a page reuse cache with retained
           lists, plus a :has() reached through a sibling combinator, which
           used to make every child-list change a full reset. */
        static char retire_page[32768];
        static const char retire_head[] =
            "<!doctype html><meta name=viewport content='width=device-width'>"
            "<title>Retire</title><style>"
            ".a{color:#111111}.b{color:#222222}#h p:first-child{color:#333333}"
            ".flag:has(.inner) ~ [id=after]{color:#444444}";
        size_t retire_length = sizeof(retire_head) - 1u;
        memcpy(retire_page, retire_head, retire_length);
        for (unsigned i = 0; i < 64; i++) {
            char rule[32];
            int written = snprintf(rule, sizeof(rule), ".pad%u{margin:0}", i);
            CHECK(written > 0 && (size_t) written < sizeof(retire_page) - retire_length);
            memcpy(retire_page + retire_length, rule, (size_t) written);
            retire_length += (size_t) written;
        }
        static const char retire_body[] =
            "</style><body><div id=h><p class=a>one</p><p class=b>two</p>"
            "<p class=a>three</p></div><div class=flag id=flag></div>"
            "<p class='b after' id=after>after</p><p id=probe class=b>probe</p>"
            "<div id=fill>";
        CHECK(sizeof(retire_body) - 1u < sizeof(retire_page) - retire_length);
        memcpy(retire_page + retire_length, retire_body, sizeof(retire_body) - 1u);
        retire_length += sizeof(retire_body) - 1u;
        for (unsigned i = 0; i < 300; i++) {
            char item[40];
            int written = snprintf(item, sizeof(item), "<p class=a>m%u</p>", i);
            CHECK(written > 0 && (size_t) written < sizeof(retire_page) - retire_length);
            memcpy(retire_page + retire_length, item, (size_t) written);
            retire_length += (size_t) written;
        }
        static const char retire_tail[] = "</div></body>";
        CHECK(sizeof(retire_tail) - 1u < sizeof(retire_page) - retire_length);
        memcpy(retire_page + retire_length, retire_tail, sizeof(retire_tail) - 1u);
        retire_length += sizeof(retire_tail) - 1u;
        CHECK(browser_session_init(&browser_session, &budget, 256 * 1024));
        CHECK(navigation_init(&interactive, &budget, 4));
        navigation_attach_browser_session(&interactive, &browser_session);
        navigation_enable_scripts(&interactive, 4 * MIB, 1000);
        uint64_t generation = navigation_begin(&interactive);
        CHECK(navigation_commit_html(&interactive, generation,
            "https://example.test/node-retirement", retire_page, retire_length,
            480, NULL, NULL, true));
        CHECK(interactive.page.layout_reuse != NULL
              && late_init_text_color(&interactive.page.layout, "one") == 0x333333
              && late_init_text_color(&interactive.page.layout, "two") == 0x222222
              && late_init_text_color(&interactive.page.layout, "after") == 0x222222);
        /* The first consumed journal binds retirement; make it harmless. */
        CHECK(script_runtime_evaluate_diagnostic(interactive.page.runtime,
            "document.getElementById('probe').setAttribute('data-x','1')",
            "<retire-bind>", &interactive.page.script_result)
            && script_runtime_consume_relayout(interactive.page.runtime)
            && navigation_relayout(&interactive));
        size_t resets = interactive.performance.layout_reuse_full_resets;
        LayoutReuseStats before = {0}, after = {0};
        layout_reuse_cache_stats(interactive.page.layout_reuse, &before);
        /* Remove the first child: "two" becomes :first-child. */
        CHECK(script_runtime_evaluate_diagnostic(interactive.page.runtime,
            "const h=document.getElementById('h');"
            "h.removeChild(h.firstElementChild);", "<retire-remove>",
            &interactive.page.script_result)
            && script_runtime_consume_relayout(interactive.page.runtime)
            && navigation_relayout(&interactive));
        layout_reuse_cache_stats(interactive.page.layout_reuse, &after);
        if (interactive.performance.layout_reuse_full_resets != resets
            || after.scoped_invalidations <= before.scoped_invalidations) {
            fprintf(stderr, "retire-remove resets=%zu/%zu scoped=%zu/%zu "
                    "two=%06x\n", resets,
                    interactive.performance.layout_reuse_full_resets,
                    before.scoped_invalidations, after.scoped_invalidations,
                    late_init_text_color(&interactive.page.layout, "two"));
        }
        CHECK(interactive.performance.layout_reuse_full_resets == resets
              && after.scoped_invalidations > before.scoped_invalidations
              && late_init_text_color(&interactive.page.layout, "two") == 0x333333
              && late_init_text_color(&interactive.page.layout, "three") == 0x111111);
        /* innerHTML replacement plus a fresh element that may reuse a freed
           address; the :has() sibling subject gains a match at the same
           time, so "after" must change without a reset. */
        CHECK(script_runtime_evaluate_diagnostic(interactive.page.runtime,
            "const h2=document.getElementById('h');"
            "h2.innerHTML='<p class=b>four</p>';"
            "const n=document.createElement('p');n.className='a';"
            "n.textContent='five';h2.appendChild(n);"
            "const in1=document.createElement('span');in1.className='inner';"
            "document.getElementById('flag').appendChild(in1);",
            "<retire-inner>", &interactive.page.script_result)
            && script_runtime_consume_relayout(interactive.page.runtime)
            && navigation_relayout(&interactive));
        CHECK(interactive.performance.layout_reuse_full_resets == resets
              && late_init_text_color(&interactive.page.layout, "four") == 0x333333
              && late_init_text_color(&interactive.page.layout, "five") == 0x111111
              && late_init_text_color(&interactive.page.layout, "after") == 0x444444
              && late_init_text_color(&interactive.page.layout, "probe") == 0x222222);
        /* A keyless subject must also lose a cached match after its sibling
           stops satisfying :has(), without clearing the whole table. */
        CHECK(script_runtime_evaluate_diagnostic(interactive.page.runtime,
            "document.getElementById('flag').innerHTML='';",
            "<retire-lost-match>", &interactive.page.script_result)
            && script_runtime_consume_relayout(interactive.page.runtime)
            && navigation_relayout(&interactive));
        CHECK(late_init_text_color(&interactive.page.layout, "after") == 0x222222);
        /* A move keeps the node: its old parent's structure and its own
           ancestor-dependent answers both change. */
        CHECK(script_runtime_evaluate_diagnostic(interactive.page.runtime,
            "const h3=document.getElementById('h');"
            "document.body.insertBefore(h3.firstElementChild,"
            "document.getElementById('probe'));", "<retire-move>",
            &interactive.page.script_result)
            && script_runtime_consume_relayout(interactive.page.runtime)
            && navigation_relayout(&interactive));
        CHECK(interactive.performance.layout_reuse_full_resets == resets
              && late_init_text_color(&interactive.page.layout, "four") == 0x222222
              && late_init_text_color(&interactive.page.layout, "five") == 0x333333);
        navigation_destroy(&interactive);
        browser_session_destroy(&browser_session);
        CHECK(budget.current == 0);
    }

    puts("test: script :has() changes invalidate in scope, per record");
    {
        /* Each journal record is classified on its own: an attribute no
           :has() reads stays scoped even when another record in the same
           turn is relational, and relational records move only the answers
           they can reach, with no full reset. */
        static char has_page[32768];
        static const char has_head[] =
            "<!doctype html><meta name=viewport content='width=device-width'>"
            "<title>Has</title><style>"
            ".a{color:#111111}"
            ".sib:has(+ .x){color:#200001}"
            ".gen:has(~ .y){color:#200002}"
            ".kid:has(> .z){color:#200003}"
            ".host:has(.w) .bee{color:#200004}"
            ".neg:not(:has(.v)){color:#200005}"
            ".iss:is(:has(.u)){color:#200006}"
            ".att:has([data-on]){color:#200007}"
            ".pop:has(.menu:popover-open){color:#200008}";
        size_t has_length = sizeof(has_head) - 1u;
        memcpy(has_page, has_head, has_length);
        for (unsigned i = 0; i < 64; i++) {
            char rule[32];
            int written = snprintf(rule, sizeof(rule), ".pad%u{margin:0}", i);
            CHECK(written > 0 && (size_t) written < sizeof(has_page) - has_length);
            memcpy(has_page + has_length, rule, (size_t) written);
            has_length += (size_t) written;
        }
        static const char has_body[] =
            "</style><body>"
            "<div id=c1><div class=sib>sib</div><div id=nx>nx</div></div>"
            "<div id=c2><div class=gen>gen</div><div>mid</div></div>"
            "<div id=c3 class=kid>kid</div>"
            "<div id=c4 class=host><div id=slot>slot</div>"
            "<div class=bee>bee</div></div>"
            "<div id=c5 class=neg>neg</div>"
            "<div id=c6 class=iss>iss</div>"
            "<div id=c7 class=att><div id=flag>flag</div>att</div>"
            "<div id=c8 class=pop><div id=menu class=menu>menu</div>pop</div>"
            "<p id=probe class=a>probe</p><div id=fill>";
        CHECK(sizeof(has_body) - 1u < sizeof(has_page) - has_length);
        memcpy(has_page + has_length, has_body, sizeof(has_body) - 1u);
        has_length += sizeof(has_body) - 1u;
        for (unsigned i = 0; i < 300; i++) {
            char item[40];
            int written = snprintf(item, sizeof(item), "<p class=a>m%u</p>", i);
            CHECK(written > 0 && (size_t) written < sizeof(has_page) - has_length);
            memcpy(has_page + has_length, item, (size_t) written);
            has_length += (size_t) written;
        }
        static const char has_tail[] = "</div></body>";
        memcpy(has_page + has_length, has_tail, sizeof(has_tail) - 1u);
        has_length += sizeof(has_tail) - 1u;
        CHECK(browser_session_init(&browser_session, &budget, 256 * 1024));
        CHECK(navigation_init(&interactive, &budget, 4));
        navigation_attach_browser_session(&interactive, &browser_session);
        navigation_enable_scripts(&interactive, 4 * MIB, 1000);
        uint64_t generation = navigation_begin(&interactive);
        CHECK(navigation_commit_html(&interactive, generation,
            "https://example.test/has-scoped", has_page, has_length,
            480, NULL, NULL, true));
        CHECK(interactive.page.layout_reuse != NULL
              && late_init_text_color(&interactive.page.layout, "sib") != 0x200001
              && late_init_text_color(&interactive.page.layout, "neg") == 0x200005
              && late_init_text_color(&interactive.page.layout, "bee") != 0x200004);
        CHECK(script_runtime_evaluate_diagnostic(interactive.page.runtime,
            "document.getElementById('probe').setAttribute('data-x','1')",
            "<has-bind>", &interactive.page.script_result)
            && script_runtime_consume_relayout(interactive.page.runtime)
            && navigation_relayout(&interactive));
        size_t resets = interactive.performance.layout_reuse_full_resets;
        size_t scoped = interactive.performance.layout_reuse_has_scoped;
        static const struct {
            const char *script;
            const char *text;
            uint32_t color;
        } steps[] = {
            /* A class on the later sibling, with an unrelated title write. */
            {"document.getElementById('nx').className='x';"
             "document.getElementById('probe').title='t';", "sib", 0x200001},
            /* A later sibling inserted, then a child, a descendant under
               the anchor of a non-subject :has(), and inside :not/:is. */
            {"var y=document.createElement('div');y.className='y';"
             "y.textContent='y';document.getElementById('c2').appendChild(y);",
             "gen", 0x200002},
            {"var z=document.createElement('span');z.className='z';"
             "document.getElementById('c3').appendChild(z);", "kid", 0x200003},
            {"var w=document.createElement('span');w.className='w';"
             "document.getElementById('slot').appendChild(w);", "bee", 0x200004},
            {"var v=document.createElement('span');v.className='v';"
             "document.getElementById('c5').appendChild(v);", "neg", 0x111111},
            {"var u=document.createElement('span');u.className='u';"
             "document.getElementById('c6').appendChild(u);", "iss", 0x200006},
            {"document.getElementById('flag').setAttribute('data-on','');",
             "att", 0x200007},
            {"document.getElementById('menu')"
             ".setAttribute('data-tilefinch-popover-open','');", "pop",
             0x200008},
            /* And back: answers lost as well as gained. */
            {"document.getElementById('nx').className='';", "sib", 0x111111},
            {"var s=document.getElementById('slot');s.removeChild(s.firstChild"
             ".nextSibling);", "bee", 0x111111},
            {"document.getElementById('flag').removeAttribute('data-on');",
             "att", 0x111111},
        };
        for (size_t i = 0; i < sizeof(steps) / sizeof(steps[0]); i++) {
            CHECK(script_runtime_evaluate_diagnostic(interactive.page.runtime,
                steps[i].script, "<has-step>", &interactive.page.script_result)
                && script_runtime_consume_relayout(interactive.page.runtime)
                && navigation_relayout(&interactive));
            uint32_t color = late_init_text_color(&interactive.page.layout,
                                                  steps[i].text);
            uint32_t expected = steps[i].color == 0x111111 ? 0 : steps[i].color;
            if ((expected != 0 && color != expected)
                || (expected == 0 && (color & 0xff0000) == 0x200000)
                || interactive.performance.layout_reuse_full_resets != resets
                || interactive.performance.layout_reuse_has_fallbacks != 0) {
                fprintf(stderr, "has step %zu: %s=%06x resets=%zu/%zu "
                        "fallbacks=%zu\n", i, steps[i].text, color, resets,
                        interactive.performance.layout_reuse_full_resets,
                        interactive.performance.layout_reuse_has_fallbacks);
                CHECK(false);
            }
        }
        CHECK(interactive.performance.layout_reuse_has_scoped > scoped
              && late_init_text_color(&interactive.page.layout, "probe")
                     == 0x111111);
        navigation_destroy(&interactive);
        browser_session_destroy(&browser_session);
        CHECK(budget.current == 0);
    }

    puts("test: inline SVG mutations refresh retained raster resources");
    static const char svg_refresh_page[] =
        "<!doctype html><style>html,body{margin:0}#icon{color:#ff0000}"
        "</style><body><svg id=icon width=8 height=8 viewBox='0 0 8 8' "
        "xmlns='http://www.w3.org/2000/svg'><path fill='currentColor' "
        "d='M0 0h8v8H0z'/></svg></body>";
    static NavigationSession svg_refresh_navigation;
    CHECK(navigation_init(&svg_refresh_navigation, &budget, 2));
    navigation_enable_scripts(&svg_refresh_navigation, 3 * MIB, 1000);
    navigation_enable_external_resources(
        &svg_refresh_navigation, 2, 32 * 1024, 32 * 1024,
        4, 64 * 1024, 32 * 1024, 64 * 1024, 1000);
    uint64_t svg_refresh_generation =
        navigation_begin(&svg_refresh_navigation);
    CHECK(navigation_commit_html(
        &svg_refresh_navigation, svg_refresh_generation,
        "https://svg-refresh.test/", svg_refresh_page,
        strlen(svg_refresh_page), 480, NULL, NULL, true));
    lxb_dom_node_t *svg_refresh_icon = find_id(
        lxb_dom_interface_node(svg_refresh_navigation.page.document.html),
        "icon");
    const ImageResource *svg_refresh_before = images_find_node(
        &svg_refresh_navigation.page.images, svg_refresh_icon);
    CHECK(svg_refresh_before != NULL && svg_refresh_before->pixels != NULL
          && svg_refresh_before->pixels[0] > 240
          && svg_refresh_before->pixels[1] < 16
          && svg_refresh_before->pixels[2] < 16);
    CHECK(script_runtime_evaluate_diagnostic(
              svg_refresh_navigation.page.runtime,
              "document.querySelector('#icon path')."
              "setAttribute('fill','#0000ff')",
              "<inline-svg-resource-refresh>",
              &svg_refresh_navigation.page.script_result)
          && script_runtime_consume_relayout(
              svg_refresh_navigation.page.runtime)
          && navigation_relayout(&svg_refresh_navigation)
          && svg_refresh_navigation.performance
                 .mutation_image_resource_scans == 1);
    const ImageResource *svg_refresh_after = images_find_node(
        &svg_refresh_navigation.page.images, svg_refresh_icon);
    if (svg_refresh_after == NULL || svg_refresh_after->pixels == NULL
        || svg_refresh_after->pixels[0] >= 16
        || svg_refresh_after->pixels[1] >= 16
        || svg_refresh_after->pixels[2] <= 240) {
        fprintf(stderr,
                "inline SVG refresh before=%p after=%p rgba=%u,%u,%u,%u "
                "loaded=%zu failed=%zu error=%s\n",
                (void *) svg_refresh_before, (void *) svg_refresh_after,
                svg_refresh_after == NULL || svg_refresh_after->pixels == NULL
                    ? 0u : svg_refresh_after->pixels[0],
                svg_refresh_after == NULL || svg_refresh_after->pixels == NULL
                    ? 0u : svg_refresh_after->pixels[1],
                svg_refresh_after == NULL || svg_refresh_after->pixels == NULL
                    ? 0u : svg_refresh_after->pixels[2],
                svg_refresh_after == NULL || svg_refresh_after->pixels == NULL
                    ? 0u : svg_refresh_after->pixels[3],
                svg_refresh_navigation.page.images.stats.loaded,
                svg_refresh_navigation.page.images.stats.failed,
                svg_refresh_navigation.last_error);
    }
    CHECK(svg_refresh_after != NULL && svg_refresh_after->pixels != NULL
          && svg_refresh_after->pixels[0] < 16
          && svg_refresh_after->pixels[1] < 16
          && svg_refresh_after->pixels[2] > 240);
    navigation_destroy(&svg_refresh_navigation);
    CHECK(budget.current == 0);
    puts("test: inline SVG presentation-only mutations refresh rasters");
    CHECK(test_inline_svg_presentation_mutations_refresh(&budget));
    puts("test: unobserved data attributes preserve styles, not measurements");
    CHECK(test_unobserved_data_attribute_style_reuse(&budget));
    puts("test: data attribute reuse matches a full cascade");
    CHECK(test_data_attribute_reuse_matches_full_cascade(&budget));
    puts("test: constructed stylesheets have no rule cap");
    CHECK(test_cssom_rule_edits_preserve_dom(&budget));
    CHECK(test_cssom_author_bounds(&budget));
    CHECK(test_cssom_text_insertion(&budget));
    CHECK(test_inserted_rules_keep_their_places(&budget));
    CHECK(test_cssom_override_refusal(&budget));
    CHECK(test_constructed_sheet_without_rule_cap(&budget));
    puts("test: a user-CSS transaction frees the parked sheet's inline memo");
    CHECK(test_user_css_transaction_drops_inline_memo(&budget));
    puts("test: constructed stylesheets apply their prefix past the bound");
    CHECK(test_constructed_sheet_text_bound_prefix(&budget));
    puts("test: constructed stylesheet chunks preserve quota and EOF semantics");
    CHECK(test_constructed_sheet_scan_chunks(&budget));
    puts("test: one constructed sheet shared by many shadow roots");
    CHECK(test_constructed_sheet_shared_by_roots(&budget));
    CHECK(test_constructed_sheet_nested_scope(&budget));
    puts("test: the retained-property gate answers as the full rule scan");
    CHECK(test_retained_gate_matches_full_scan(&budget));
    puts("test: the retained-property gate follows head cuts and adoption");
    CHECK(test_retained_gate_follows_head_cut_and_adoption(&budget));
    puts("test: a full adopted root table keeps shadow-confined rules");
    CHECK(test_constructed_sheet_full_root_table(&budget));
    puts("test: shadow roots are admitted by memory, not a share of the limit");
    CHECK(test_shadow_root_memory_admission(&budget));
    puts("test: ResizeObserver reads engine style, not getComputedStyle");
    CHECK(test_resize_observer_reads_engine_style(&budget));
    puts("test: a dense match set keeps the shadow context order");
    CHECK(test_shadow_cascade_dense_matches(&budget));
    puts("test: slotted boxes follow the shadow boxes that hold them");
    CHECK(test_slotted_boxes_follow_shadow_boxes(&budget));
    puts("test: inner important rules beat inline important");
    CHECK(test_shadow_cascade_inline_important(&budget));
    puts("test: adopted sheets keep cascade order and leave when dropped");
    CHECK(test_constructed_sheet_order_and_removal(&budget));
    puts("test: adopted roots preserve independent order and confinement on refusal");
    CHECK(test_constructed_sheet_root_order_and_refusal(&budget));
    puts("test: scope metadata refusal keeps document styles and confinement");
    CHECK(test_constructed_sheet_scope_refusal_keeps_document(&budget));
    puts("test: source tracking exhaustion never makes adopted sheets global");
    CHECK(test_constructed_sheet_source_bound_keeps_confinement(&budget));
    puts("test: an adopted sheet changes scope without a reparse");
    CHECK(test_constructed_sheet_scope_moves(&budget));
    puts("test: page rules stop at shadow trees and slots keep their rules");
    CHECK(test_shadow_tree_isolation(&budget));
    puts("test: a rebuild replays an adopted sheet's cached parse");
    CHECK(test_constructed_sheet_parse_cache(&budget));
    puts("test: the rule index leaves shadow-scoped rules out of the light DOM");
    CHECK(test_constructed_sheet_index_scoping(&budget));
    puts("test: var() lookups leave shadow-scoped custom properties out");
    CHECK(test_constructed_sheet_custom_index_scoping(&budget));
    puts("test: unadopted constructed sheets are collected");
    CHECK(test_constructed_sheet_lifetime(&budget));

    puts("test: large section class changes retain resources and find late images");
    for (unsigned variant = 0; variant < 5; variant++) {
        char html[16384];
        size_t used = (size_t) snprintf(html, sizeof(html),
            "<!doctype html><style>#section{color:red}.open{color:blue!important}"
            ".extra{display:none}.open .extra{display:block}</style>"
            "<body><div id=section>");
        for (unsigned i = 0; i < (variant == 4 ? 4u : 400u); i++) {
            int written = snprintf(html + used, sizeof(html) - used,
                                   "<span>TEXT</span>");
            CHECK(written > 0 && (size_t) written < sizeof(html) - used);
            used += (size_t) written;
        }
        int written = snprintf(html + used, sizeof(html) - used,
            "%s<p class=extra>REVEALED</p></div>", variant == 1
            ? "<svg id=late width=8 height=8 viewBox='0 0 8 8' xmlns='http://www.w3.org/2000/svg'><path fill='currentColor' d='M0 0h8v8H0z'/></svg>"
            : variant >= 3
            ? "<div class=extra><img id=late width=8 height=8></div>" : "");
        CHECK(written > 0 && (size_t) written < sizeof(html) - used);
        used += (size_t) written;
        static NavigationSession section;
        CHECK(navigation_init(&section, &budget, 2));
        navigation_enable_scripts(&section, 3 * MIB, 1000);
        navigation_enable_external_resources(&section, 2, 32768, 32768,
                                            4, 65536, 32768, 65536, 1000);
        uint64_t generation = navigation_begin(&section);
        CHECK(navigation_commit_html(&section, generation,
            "https://section.test/", html, used, 480, NULL, NULL, true));
        CHECK(command_x(&section.page.layout, "REVEALED") < 0);
        if (variant >= 3) {
            CHECK(script_runtime_evaluate_diagnostic(section.page.runtime,
                "document.getElementById('late').src='data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42mNk+A8AAQUBAScY42YAAAAASUVORK5CYII='",
                "<hidden-image-source>", &section.page.script_result)
                && script_runtime_consume_relayout(section.page.runtime)
                && navigation_relayout(&section));
            lxb_dom_node_t *late = find_id(
                lxb_dom_interface_node(section.page.document.html), "late");
            CHECK(late != NULL && images_find_node(&section.page.images, late) == NULL);
        }
        CHECK(script_runtime_evaluate_diagnostic(section.page.runtime,
            "document.getElementById('section').className='open'",
            "<section-reveal>", &section.page.script_result)
            && script_runtime_consume_relayout(section.page.runtime));
        LayoutCooperateProbe probe = {.cancel_resource_at = variant == 2 ? 1 : 0};
        TilefinchPlatformServices services = {
            .context = &probe, .cooperate = test_layout_cooperate
        };
        tilefinch_platform_set_services(&services);
        bool expanded = navigation_relayout(&section);
        tilefinch_platform_set_services(NULL);
        if (variant == 2) {
            CHECK(!expanded && !section.page.loaded && probe.resource_calls == 1);
        } else {
            CHECK(expanded && (variant == 4 || probe.resource_calls >= 25)
                  && section.performance.full_relayouts == 0
                  && section.performance.fast_relayouts == (variant >= 3 ? 2u : 1u)
                  && command_x(&section.page.layout, "REVEALED") >= 0);
            if (variant == 1 || variant >= 3) {
                lxb_dom_node_t *svg = find_id(
                    lxb_dom_interface_node(section.page.document.html), "late");
                const ImageResource *image = images_find_node(&section.page.images, svg);
                if (!image_resource_available(image))
                    fprintf(stderr, "section image variant=%u resource=%p scans=%zu refresh=%zu error=%s\n",
                            variant, (void *) image,
                            section.performance.mutation_image_resource_scans,
                            section.performance.resource_fingerprint_scans,
                            section.last_error);
                CHECK(image_resource_available(image));
                if (variant == 1) {
                    CHECK(image->pixels[0] < 16 && image->pixels[2] > 240);
                } else {
                    unsigned char *decoded = NULL;
                    CHECK(image_resource_decode_checked(image, &budget, &decoded)
                          == IMAGE_DECODE_SUCCEEDED && decoded != NULL);
                    image_resource_free_decoded(&budget, decoded);
                }
            }
        }
        navigation_destroy(&section);
        CHECK(budget.current == 0);
    }

    puts("test: revealing a hidden inline background discovers its image");
    static const char revealed_background_page[] =
        "<!doctype html><body><div id=hero style=\"display:none;opacity:0;"
        "background-image:url(data:image/png;base64,"
        "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42mNk"
        "+A8AAQUBAScY42YAAAAASUVORK5CYII=)\"></div></body>";
    static NavigationSession revealed_background_navigation;
    CHECK(navigation_init(&revealed_background_navigation, &budget, 2));
    navigation_enable_scripts(
        &revealed_background_navigation, 3 * MIB, 1000);
    navigation_enable_external_resources(
        &revealed_background_navigation, 2, 32 * 1024, 32 * 1024,
        4, 64 * 1024, 32 * 1024, 64 * 1024, 1000);
    uint64_t revealed_background_generation = navigation_begin(
        &revealed_background_navigation);
    CHECK(navigation_commit_html(
              &revealed_background_navigation,
              revealed_background_generation,
              "https://revealed-background.test/",
              revealed_background_page, strlen(revealed_background_page),
              480, NULL, NULL, true)
          && revealed_background_navigation.page.images.count == 0
          && script_runtime_evaluate_diagnostic(
              revealed_background_navigation.page.runtime,
              "const hero=document.getElementById('hero');"
              "hero.style.display='block';hero.style.opacity='1'",
              "<reveal-inline-background>",
              &revealed_background_navigation.page.script_result)
          && script_runtime_consume_relayout(
              revealed_background_navigation.page.runtime)
          && navigation_relayout(&revealed_background_navigation)
          && revealed_background_navigation.performance
                 .mutation_image_resource_scans == 1
          && revealed_background_navigation.page.images.count == 1
          && revealed_background_navigation.page.images.stats.loaded == 1
          && revealed_background_navigation.page.images.stats
                 .backgrounds_loaded == 1);
    navigation_destroy(&revealed_background_navigation);
    CHECK(budget.current == 0);

    puts("test: cooperative message channel, idle callback, and viewport");
    static const char cooperative_scheduler_page[] =
        "<!doctype html><meta name=viewport content='width=device-width'>"
        "<body><p id=result>WAIT</p><script>"
        "const channel=new MessageChannel,source={answer:42,nested:{ok:true}};"
        "let messageOk=false,idleOk=false;const finish=()=>{if(messageOk&&idleOk){"
        "document.getElementById('result').textContent='SCHEDULED';"
        "globalThis.pocSummary='scheduler:ok';channel.port1.close();"
        "channel.port2.close();}};channel.port1.onmessage=event=>{"
        "messageOk=event.isTrusted&&event.data.answer===42&&event.data.nested.ok;"
        "finish();};channel.port2.postMessage(source);source.answer=0;"
        "source.nested.ok=false;requestIdleCallback(deadline=>{idleOk="
        "typeof deadline.timeRemaining==='function'&&deadline.timeRemaining()>=0"
        "&&!deadline.didTimeout&&visualViewport.width===480"
        "&&visualViewport.height===272&&visualViewport.scale===1;finish();});"
        "</script></body>";
    static NavigationSession cooperative_scheduler;
    CHECK(navigation_init(&cooperative_scheduler, &budget, 2));
    navigation_enable_scripts(&cooperative_scheduler, 3 * MIB, 1000);
    uint64_t cooperative_generation = navigation_begin(
        &cooperative_scheduler);
    CHECK(navigation_commit_html(
              &cooperative_scheduler, cooperative_generation,
              "https://scheduler.test/", cooperative_scheduler_page,
              strlen(cooperative_scheduler_page), 480, NULL, NULL, true)
          && cooperative_scheduler.page.script_result.pending_tasks == 2
          && navigation_advance_runtime(&cooperative_scheduler, 1, 4)
          && cooperative_scheduler.page.script_result.pending_tasks == 0
          && cooperative_scheduler.page.script_result.timer_callbacks_run == 2
          && strcmp(cooperative_scheduler.page.script_result.summary,
                    "scheduler:ok") == 0
          && command_x(&cooperative_scheduler.page.layout, "SCHEDULED") >= 0);
    navigation_destroy(&cooperative_scheduler);
    CHECK(budget.current == 0);

    puts("test: messaging APIs preserve undefined separately from null");
    static const char messaging_undefined_page[] =
        "<!doctype html><body><script>"
        "let windowOk=false,portOk=false,broadcastOk=false;"
        "const defaultNull=new MessageEvent('message').data===null;"
        "const finish=()=>{if(defaultNull&&windowOk&&portOk&&broadcastOk)"
        "globalThis.pocSummary='MESSAGE-UNDEFINED-OK'};"
        "addEventListener('message',event=>{windowOk=event.data===undefined;"
        "finish()},{once:true});postMessage(undefined,'*');"
        "const channel=new MessageChannel;"
        "channel.port1.onmessage=event=>{portOk=event.data===undefined;finish()};"
        "channel.port2.postMessage(undefined);"
        "const source=new BroadcastChannel('undefined-probe'),"
        "target=new BroadcastChannel('undefined-probe');"
        "target.onmessage=event=>{broadcastOk=event.data===undefined;finish()};"
        "source.postMessage(undefined);</script>";
    static NavigationSession messaging_undefined;
    CHECK(navigation_init(&messaging_undefined, &budget, 2));
    navigation_enable_scripts(&messaging_undefined, 3 * MIB, 1000);
    uint64_t messaging_undefined_generation = navigation_begin(
        &messaging_undefined);
    CHECK(navigation_commit_html(
        &messaging_undefined, messaging_undefined_generation,
        "https://message-undefined.test/", messaging_undefined_page,
        strlen(messaging_undefined_page), 480, NULL, NULL, true));
    for (size_t messaging_turn = 0;
         messaging_turn < 12u
             && strcmp(messaging_undefined.page.script_result.summary,
                       "MESSAGE-UNDEFINED-OK") != 0;
         messaging_turn++) {
        CHECK(navigation_advance_runtime(
            &messaging_undefined, (unsigned) messaging_turn + 1u, 8));
    }
    if (strcmp(messaging_undefined.page.script_result.summary,
               "MESSAGE-UNDEFINED-OK") != 0) {
        fprintf(stderr, "message undefined summary=%s error=%s pending=%zu\n",
                messaging_undefined.page.script_result.summary,
                messaging_undefined.page.script_result.error,
                messaging_undefined.page.script_result.pending_tasks);
    }
    CHECK(strcmp(messaging_undefined.page.script_result.summary,
                 "MESSAGE-UNDEFINED-OK") == 0);
    navigation_destroy(&messaging_undefined);
    CHECK(budget.current == 0);

    puts("test: bounded element internals and broadcast channels");
    static const char modern_component_api_page[] =
        "<!doctype html><form id=form><label for=field>Answer</label>"
        "<x-field id=field name=answer></x-field></form><p id=result>WAIT</p>"
        "<script>class Field extends HTMLElement{static formAssociated=true;"
        "constructor(){super();this.i=this.attachInternals();"
        "this.i.setFormValue('42');this.i.role='textbox';"
        "this.i.states.add('--ready');this.disabledHistory=[];}"
        "formAssociatedCallback(form){"
        "this.associated=form===document.getElementById('form');}"
        "formDisabledCallback(disabled){this.disabledHistory.push(disabled);}"
        "formResetCallback(){this.resetSeen=true;}}"
        "customElements.define('x-field',Field);const field="
        "document.getElementById('field'),form=document.getElementById('form');"
        "let duplicate=false,ordinary=false;try{field.attachInternals();}"
        "catch(e){duplicate=e.name==='NotSupportedError';}"
        "try{document.createElement('div').attachInternals();}"
        "catch(e){ordinary=e.name==='NotSupportedError';}"
        "field.i.setValidity({valueMissing:true},'Required');"
        "const invalid=!form.checkValidity()&&field.i.validationMessage==='Required'"
        "&&field.i.validity instanceof ValidityState&&field.i.validity.valueMissing"
        "&&!field.i.validity.valid&&!field.i.validity.tooLong;"
        "field.i.setValidity({});const cleared=field.i.validity.valid;"
        "field.setAttribute('disabled','');"
        "field.removeAttribute('disabled');form.reset();"
        "const data=new FormData(form),"
        "source=new BroadcastChannel('component-api'),"
        "target=new BroadcastChannel('component-api'),payload={value:7};"
        "target.onmessage=event=>{const ok=event.isTrusted&&event.data.value===7"
        "&&field.i.form===form&&field.i.labels.length===1&&field.associated"
        "&&field.i.states.has('--ready')&&field.i.role==='textbox'"
        "&&!field.hasAttribute('role')&&duplicate&&ordinary&&invalid&&cleared"
        "&&field.disabledHistory.join(',')==='true,false'&&field.resetSeen"
        "&&form.checkValidity()&&data.get('answer')==='42'"
        "&&[...form.elements].includes(field);document.getElementById('result')."
        "textContent=ok?'MODERN-API':'FAILED';globalThis.pocSummary="
        "ok?'modern-api:ok':'modern-api:failed';source.close();target.close();};"
        "source.postMessage(payload);payload.value=0;</script>";
    static NavigationSession modern_component_api;
    CHECK(navigation_init(&modern_component_api, &budget, 2));
    navigation_enable_scripts(&modern_component_api, 3 * MIB, 1000);
    uint64_t modern_component_generation = navigation_begin(
        &modern_component_api);
    CHECK(navigation_commit_html(
              &modern_component_api, modern_component_generation,
              "https://component-api.test/", modern_component_api_page,
              strlen(modern_component_api_page), 480, NULL, NULL, true)
          && navigation_advance_runtime(&modern_component_api, 1, 4)
          && strcmp(modern_component_api.page.script_result.summary,
                    "modern-api:ok") == 0
          && command_x(&modern_component_api.page.layout, "MODERN-API") >= 0);
    navigation_destroy(&modern_component_api);
    CHECK(budget.current == 0);

    puts("test: bounded document and window event propagation");
    static const char event_propagation_page[] =
        "<!doctype html><body><div id=outer tabindex=-1><button id=target>GO</button></div>"
        "<span id=bidi-copy dir=rtl>ABC \xd7\x90\xd7\x91 12</span>"
        "<input id=field value=abcdef>"
        "<p id=result>WAIT</p><script>"
        "const order=[],target=document.getElementById('target'),outer="
        "document.getElementById('outer'),controller=new AbortController;"
        "addEventListener('tilefinch',event=>order.push('window-capture:'"
        "+event.eventPhase),true);document.addEventListener('tilefinch',event=>"
        "order.push('document-capture:'+event.eventPhase),true);"
        "outer.addEventListener('tilefinch',event=>order.push('outer-capture:'"
        "+event.eventPhase),true);target.addEventListener('tilefinch',event=>{"
        "order.push('target:'+event.eventPhase);globalThis.pathOk="
        "event.composedPath()[0]===target&&event.composedPath().at(-2)==="
        "document&&event.composedPath().at(-1)===window;});"
        "outer.addEventListener('tilefinch',event=>order.push('outer-bubble:'"
        "+event.eventPhase));document.addEventListener('tilefinch',event=>"
        "order.push('document-bubble:'+event.eventPhase),{once:true});"
        "addEventListener('tilefinch',event=>order.push('window-bubble:'"
        "+event.eventPhase));document.addEventListener('tilefinch',()=>"
        "order.push('aborted'),{signal:controller.signal});controller.abort();"
        "let targetAfterStop=false,ancestorAfterStop=false;target.addEventListener("
        "'halt',event=>event.stopPropagation(),true);target.addEventListener("
        "'halt',()=>targetAfterStop=true);outer.addEventListener('halt',()=>"
        "ancestorAfterStop=true);target.dispatchEvent(new Event('halt',"
        "{bubbles:true}));"
        "target.dispatchEvent(new Event('tilefinch',{bubbles:true,cancelable:true}));"
        "target.dispatchEvent(new Event('tilefinch',{bubbles:true}));"
        "const standalone=new EventTarget,standaloneOrder=[];standalone."
        "addEventListener('probe',event=>standaloneOrder.push(event.type),"
        "{once:true});standalone.dispatchEvent(new CustomEvent('probe',"
        "{detail:7}));standalone.dispatchEvent(new Event('probe'));"
        "const inputEvent=new InputEvent('beforeinput',{data:'x',inputType:"
        "'insertText',bubbles:true,cancelable:true}),keyboardEvent=new "
        "KeyboardEvent('keydown',{key:'Enter',code:'Enter',keyCode:13}),"
        "pointerEvent=new PointerEvent('pointerdown',{pointerId:7,pointerType:"
        "'pen',pressure:.5,clientX:9}),mouseEvent=new MouseEvent('click',"
        "{clientX:4,clientY:5,offsetX:2,offsetY:3,button:0}),"
        "focusEvent=new FocusEvent('focusin',"
        "{relatedTarget:outer});const constructorsOk=inputEvent instanceof "
        "UIEvent&&inputEvent instanceof Event&&inputEvent.data==='x'&&"
        "inputEvent.inputType==='insertText'&&keyboardEvent instanceof "
        "KeyboardEvent&&keyboardEvent.key==='Enter'&&keyboardEvent.code==="
        "'Enter'&&keyboardEvent.keyCode===13&&pointerEvent instanceof "
        "MouseEvent&&pointerEvent.pointerId===7&&pointerEvent.pointerType==="
        "'pen'&&pointerEvent.pressure===.5&&pointerEvent.clientX===9&&"
        "mouseEvent.clientX===4&&mouseEvent.x===4&&mouseEvent.y===5&&"
        "mouseEvent.layerX===2&&mouseEvent.layerY===3&&"
        "focusEvent.relatedTarget===outer&&"
        "Event.AT_TARGET===2&&KeyboardEvent.DOM_KEY_LOCATION_NUMPAD===3&&"
        "standaloneOrder.join(',')==='probe';"
        "const focusOrder=[],field=document.getElementById('field');target."
        "addEventListener('focus',event=>focusOrder.push('target-focus:'+"
        "(event.relatedTarget===null)+':'+event.isTrusted));target.addEventListener("
        "'blur',event=>focusOrder.push('target-blur:'+(event.relatedTarget==="
        "outer)));outer.addEventListener('focusin',event=>focusOrder.push("
        "'in:'+event.target.id));outer.addEventListener('focusout',event=>"
        "focusOrder.push('out:'+event.target.id));target.focus();outer.focus();"
        "const focusOk=document.activeElement===outer&&focusOrder.join('|')==="
        "'target-focus:true:true|in:target|target-blur:true|out:target|in:outer';"
        "const bidiText=document.getElementById('bidi-copy').firstChild,"
        "bidiRange=document.createRange();bidiRange.setStart(bidiText,0);"
        "bidiRange.setEnd(bidiText,9);const bidiLogical=bidiRange.toString()==="
        "'ABC \xd7\x90\xd7\x91 12';navigator.clipboard.writeText(bidiRange.toString());"
        "const bidiCopy=__tilefinchClipboardStats.text==='ABC \xd7\x90\xd7\x91 12';"
        "let selectionChanges=0;document.addEventListener('selectionchange',"
        "()=>selectionChanges++);const range=document.createRange(),textNode="
        "target.firstChild;range.setStart(textNode,0);range.setEnd(textNode,2);"
        "const selection=getSelection();selection.removeAllRanges();"
        "const emptySelectionQuiet=selectionChanges===0;selection.addRange(range);"
        "field.setSelectionRange(2,5,'backward');const "
        "selectionOk=bidiLogical&&bidiCopy&&range instanceof Range&&range.toString()==='GO'&&"
        "selection.rangeCount===1&&selection.anchorNode===textNode&&"
        "selection.focusOffset===2&&selection.type==='Range'&&field."
        "selectionStart===2&&field.selectionEnd===5&&field."
        "selectionDirection==='backward'&&emptySelectionQuiet&&selectionChanges===2;"
        "selection.removeAllRanges();selection.removeAllRanges();"
        "const clearedSelection=selection.rangeCount===0&&selectionChanges===3;"
        "const expected=['window-capture:1','document-capture:1',"
        "'outer-capture:1','target:2','outer-bubble:3','document-bubble:3',"
        "'window-bubble:3','window-capture:1','document-capture:1',"
        "'outer-capture:1','target:2','outer-bubble:3','window-bubble:3'];"
        "globalThis.pocSummary=pathOk&&constructorsOk&&focusOk&&selectionOk&&clearedSelection&&"
        "!targetAfterStop&&"
        "!ancestorAfterStop&&"
        "order.join('|')===expected.join('|')"
        "?'events:ok':'events:flags='+[pathOk,constructorsOk,focusOk,"
        "selectionOk,clearedSelection,targetAfterStop,!ancestorAfterStop,"
        "order.join('|')===expected.join('|')].join(',')+':focus=' + "
        "focusOrder.join('|')+':active='+(document.activeElement?.id||"
        "document.activeElement?.tagName||'none')+':'+"
        "order.join('|');document.getElementById('result')"
        ".textContent=pocSummary;</script></body>";
    static NavigationSession event_propagation;
    CHECK(navigation_init(&event_propagation, &budget, 2));
    navigation_enable_scripts(&event_propagation, 3 * MIB, 1000);
    uint64_t event_generation = navigation_begin(&event_propagation);
    bool event_committed = navigation_commit_html(
        &event_propagation, event_generation,
        "https://events.test/", event_propagation_page,
        strlen(event_propagation_page), 480, NULL, NULL, true);
    if (!event_committed
        || strcmp(event_propagation.page.script_result.summary,
                  "events:ok") != 0) {
        fprintf(stderr,
                "event propagation committed=%s summary=\"%s\" error=\"%s\"\n",
                event_committed ? "yes" : "no",
                event_propagation.page.script_result.summary,
                event_propagation.page.script_result.error);
    }
    CHECK(event_committed
          && strcmp(event_propagation.page.script_result.summary,
                    "events:ok") == 0
          && command_x(&event_propagation.page.layout, "events:ok") >= 0);
    navigation_destroy(&event_propagation);
    CHECK(budget.current == 0);

    puts("test: directional focus follows retained layout geometry");
    static const char spatial_focus_page[] =
        "<!doctype html><meta name=viewport content='width=device-width'>"
        "<style>body{margin:0;position:relative;height:620px}"
        "button{position:absolute;width:72px;height:28px}"
        "#right{left:300px;top:80px}#down{left:190px;top:145px}"
        "#center{left:190px;top:80px}#up{left:190px;top:15px}"
        "#left{left:80px;top:80px}"
        "#zero{position:absolute;left:260px;top:500px;width:0;height:0;"
        "padding:0;border:0}</style><body>"
        "<button id=right>RIGHT</button><button id=down>DOWN</button>"
        "<button id=center>CENTER</button><button id=up>UP</button>"
        "<button id=left>LEFT</button><input id=zero type=text></body>";
    static NavigationSession spatial_focus_navigation;
    CHECK(navigation_init(&spatial_focus_navigation, &budget, 2));
    uint64_t spatial_focus_generation =
        navigation_begin(&spatial_focus_navigation);
    CHECK(navigation_commit_html(
        &spatial_focus_navigation, spatial_focus_generation,
        "https://focus.test/spatial", spatial_focus_page,
        strlen(spatial_focus_page), 480, NULL, NULL, true));
    BrowserController spatial_focus_controller;
    CHECK(controller_init(
        &spatial_focus_controller, &spatial_focus_navigation));
    lxb_dom_node_t *spatial_center = find_id(
        lxb_dom_interface_node(spatial_focus_navigation.page.document.html),
        "center");
    lxb_dom_node_t *spatial_up = find_id(
        lxb_dom_interface_node(spatial_focus_navigation.page.document.html),
        "up");
    lxb_dom_node_t *spatial_down = find_id(
        lxb_dom_interface_node(spatial_focus_navigation.page.document.html),
        "down");
    lxb_dom_node_t *spatial_left = find_id(
        lxb_dom_interface_node(spatial_focus_navigation.page.document.html),
        "left");
    lxb_dom_node_t *spatial_right = find_id(
        lxb_dom_interface_node(spatial_focus_navigation.page.document.html),
        "right");
    lxb_dom_node_t *spatial_zero = find_id(
        lxb_dom_interface_node(spatial_focus_navigation.page.document.html),
        "zero");
    CHECK(spatial_center != NULL && spatial_up != NULL
          && spatial_down != NULL && spatial_left != NULL
          && spatial_right != NULL && spatial_zero != NULL
          && controller_focus_node(
                 &spatial_focus_controller, spatial_center)
          && controller_focus_direction(
                 &spatial_focus_controller, CONTROLLER_FOCUS_UP)
          && spatial_focus_controller.focus_node == spatial_up
          && controller_focus_node(
                 &spatial_focus_controller, spatial_center)
          && controller_focus_direction(
                 &spatial_focus_controller, CONTROLLER_FOCUS_DOWN)
          && spatial_focus_controller.focus_node == spatial_down
          && controller_focus_node(
                 &spatial_focus_controller, spatial_center)
          && controller_focus_direction(
                 &spatial_focus_controller, CONTROLLER_FOCUS_LEFT)
          && spatial_focus_controller.focus_node == spatial_left
          && controller_focus_node(
                 &spatial_focus_controller, spatial_center)
          && controller_focus_direction(
                 &spatial_focus_controller, CONTROLLER_FOCUS_RIGHT)
          && spatial_focus_controller.focus_node == spatial_right);
    int zero_width = -1, zero_height = -1;
    CHECK(controller_focus_node(
              &spatial_focus_controller, spatial_zero)
          && navigation_current(&spatial_focus_navigation)->scroll_y > 0
          && controller_focused_rect(
                 &spatial_focus_controller, NULL, NULL,
                 &zero_width, &zero_height)
          && (zero_width == 0 || zero_height == 0));
    navigation_destroy(&spatial_focus_navigation);
    CHECK(budget.current == 0);

    puts("test: sequential focus deduplicates inline link fragments");
    static const char fragment_focus_page[] =
        "<!doctype html><style>body{margin:0;width:90px}"
        "a{display:inline-block;margin-bottom:8px}</style><body>"
        "<a id=multi href=/same><span>ONE</span><span>TWO</span>"
        "<span>THREE</span></a><br>"
        "<a id=duplicate href=/same><span>NEXT</span></a>";
    static NavigationSession fragment_focus_navigation;
    CHECK(navigation_init(&fragment_focus_navigation, &budget, 2));
    navigation_enable_scripts(&fragment_focus_navigation, 4 * MIB, 1000);
    uint64_t fragment_focus_generation =
        navigation_begin(&fragment_focus_navigation);
    CHECK(navigation_commit_html(
        &fragment_focus_navigation, fragment_focus_generation,
        "https://focus.test/fragments", fragment_focus_page,
        strlen(fragment_focus_page), 90, NULL, NULL, true));
    BrowserController fragment_focus_controller;
    lxb_dom_node_t *multi = find_id(
        lxb_dom_interface_node(
            fragment_focus_navigation.page.document.html), "multi");
    lxb_dom_node_t *duplicate = find_id(
        lxb_dom_interface_node(
            fragment_focus_navigation.page.document.html), "duplicate");
    CHECK(fragment_focus_navigation.page.layout.link_count >= 4
          && controller_init(
                 &fragment_focus_controller, &fragment_focus_navigation));
    size_t fragment_focus_relayouts =
        fragment_focus_navigation.incremental_relayouts;
    size_t fragment_focus_skips =
        fragment_focus_navigation.performance.focus_outline_relayout_skips;
    CHECK(controller_focus_node(&fragment_focus_controller, multi)
          && fragment_focus_navigation.incremental_relayouts
                 == fragment_focus_relayouts
          && fragment_focus_navigation.performance.focus_outline_relayout_skips
                 == ++fragment_focus_skips);
    const LinkRegion first_fragment =
        fragment_focus_navigation.page.layout.links[
            fragment_focus_controller.focus_index];
    int semantic_width = 0, semantic_height = 0;
    CHECK(controller_focused_rect(
              &fragment_focus_controller, NULL, NULL,
              &semantic_width, &semantic_height)
          && (semantic_width > first_fragment.width
              || semantic_height > first_fragment.height)
          && controller_focus_next(&fragment_focus_controller)
          && fragment_focus_controller.focus_node == duplicate);
    CHECK(controller_focus_previous(&fragment_focus_controller)
          && fragment_focus_controller.focus_node == multi);
    CHECK(fragment_focus_navigation.incremental_relayouts
              == fragment_focus_relayouts
          && fragment_focus_navigation.performance.focus_outline_relayout_skips
              == fragment_focus_skips + 2
          && controller_focus_next(&fragment_focus_controller)
          && fragment_focus_controller.focus_node == duplicate
          && fragment_focus_navigation.incremental_relayouts
                 == fragment_focus_relayouts
          && fragment_focus_navigation.performance.focus_outline_relayout_skips
                 == fragment_focus_skips + 3);
    navigation_destroy(&fragment_focus_navigation);
    CHECK(budget.current == 0);

    puts("test: focus outline skips layout but geometry and relations do not");
    {
        puts("test: sequential focus skips retained invisible menu links");
        static const char page[] =
            "<!doctype html><style>.closed{visibility:hidden}</style><body>"
            "<nav class=closed><a href=/hidden>Hidden menu entry</a></nav>"
            "<button id=menu>Open menu</button><p>Visible content</p>";
        static NavigationSession session;
        CHECK(navigation_init(&session, &budget, 2));
        navigation_enable_scripts(&session, 4 * MIB, 1000);
        uint64_t generation = navigation_begin(&session);
        CHECK(navigation_commit_html(&session, generation,
            "https://focus.test/hidden", page, strlen(page), 480, NULL, NULL, true));
        BrowserController controller;
        CHECK(controller_init(&controller, &session));
        CHECK(controller_focus_next(&controller));
        CHECK(controller.focus_kind == CONTROLLER_FOCUS_CONTROL);
        int width = 0, height = 0;
        CHECK(controller_focused_rect(&controller, NULL, NULL, &width, &height)
              && width > 0 && height > 0);
        navigation_destroy(&session);
        CHECK(budget.current == 0);
    }
    {
        puts("test: linear focus passes a link whose URL exceeds the limit");
        /* The link URL does not fit the controller's URL buffers. It must
           neither stop sequential traversal nor be followed truncated. */
        static char page[4096 + NAVIGATION_URL_LIMIT];
        char long_href[3001];
        memset(long_href, 'q', sizeof(long_href) - 1);
        memcpy(long_href, "/long?", 6);
        long_href[sizeof(long_href) - 1] = '\0';
        int written = snprintf(page, sizeof(page),
            "<!doctype html><body><a id=first href=/first>First</a> "
            "<a id=second href=/second>Second</a> "
            "<a id=long href=\"%s\">Long</a> "
            "<a id=after href=/after>After</a> "
            "<a id=last href=/last>Last</a><script>"
            "globalThis.longClicks=0;document.getElementById('long')"
            ".addEventListener('click',()=>longClicks++);</script>",
            long_href);
        CHECK(written > 0 && (size_t) written < sizeof(page));
        static NavigationSession session;
        CHECK(navigation_init(&session, &budget, 2));
        navigation_enable_scripts(&session, 4 * MIB, 1000);
        uint64_t generation = navigation_begin(&session);
        CHECK(navigation_commit_html(&session, generation,
            "https://focus.test/long-url", page, strlen(page), 480,
            NULL, NULL, true));
        BrowserController controller;
        CHECK(controller_init(&controller, &session));
        lxb_dom_node_t *root =
            lxb_dom_interface_node(session.page.document.html);
        lxb_dom_node_t *long_link = find_id(root, "long");
        lxb_dom_node_t *last = find_id(root, "last");
        bool reached_long = false, reached_last = false;
        for (int i = 0; i < 5 && !reached_last; i++) {
            CHECK(controller_focus_next(&controller));
            lxb_dom_node_t *focused = controller_focused_node(&controller);
            reached_long |= focused == long_link;
            reached_last |= focused == last;
        }
        CHECK(reached_long && reached_last);
        /* Focus the long link again: activation runs the page's click
           handler, but the over-limit URL is never handed out as a
           (truncated) navigation target. */
        CHECK(controller_focus_previous(&controller)
              && controller_focus_previous(&controller)
              && controller_focused_node(&controller) == long_link);
        ControllerAction action;
        CHECK(controller_activate(&controller, &action));
        CHECK(action.type == CONTROLLER_ACTION_NONE && action.url[0] == '\0');
        ScriptResult clicks = {0};
        CHECK(script_runtime_evaluate_diagnostic(session.page.runtime,
            "pocSummary=String(longClicks)", "<long-url-clicks>", &clicks)
            && strcmp(clicks.summary, "1") == 0);
        navigation_destroy(&session);
        CHECK(budget.current == 0);
    }
    {
        puts("test: inert subtrees paint without native focus or hit targets");
        static const char page[] =
            "<!doctype html><body><nav id=drawer inert>"
            "<a href=/hidden>Hidden menu entry</a><button>Hidden control</button>"
            "</nav><a inert href=/self>Self inert</a><button id=menu>Open menu</button>";
        static NavigationSession session;
        CHECK(navigation_init(&session, &budget, 2));
        navigation_enable_scripts(&session, 4 * MIB, 1000);
        uint64_t generation = navigation_begin(&session);
        CHECK(navigation_commit_html(&session, generation,
            "https://focus.test/inert", page, strlen(page), 480, NULL, NULL, true));
        BrowserController controller;
        CHECK(controller_init(&controller, &session));
        CHECK(session.page.layout.link_count == 0);
        CHECK(session.page.layout.control_count == 1);
        CHECK(command_x(&session.page.layout, "Hidden") >= 0);
        CHECK(controller_focus_next(&controller)
            && controller.focus_node == find_id(
                lxb_dom_interface_node(session.page.document.html), "menu"));
        CHECK(script_runtime_evaluate_diagnostic(session.page.runtime,
            "document.getElementById('drawer').inert=false", "<open-drawer>",
            &session.page.script_result) && navigation_relayout(&session));
        CHECK(session.page.layout.link_count != 0
            && session.page.layout.control_count == 2);
        CHECK(script_runtime_evaluate_diagnostic(session.page.runtime,
            "const host=document.createElement('div');host.inert=true;"
            "document.body.appendChild(host);const root=host.attachShadow({mode:'open'});"
            "root.innerHTML='<button id=shadowButton>Shadow</button>';"
            "const dialog=document.createElement('dialog');dialog.innerHTML='<button id=modalButton>Modal</button>';"
            "host.appendChild(dialog);dialog.showModal();",
            "<inert-flat-tree>", &session.page.script_result)
            && navigation_relayout(&session));
        lxb_dom_node_t *shadow_host = document_body_node(&session.page.document)->last_child;
        lxb_dom_node_t *shadow = document_shadow_carrier_of_host(shadow_host);
        CHECK(shadow != NULL && document_node_is_inert(find_id(shadow, "shadowButton")));
        /* A modal escapes the inert host; its own explicit inertness wins. */
        CHECK(!document_node_is_inert(find_id(shadow_host, "modalButton")));
        CHECK(script_runtime_evaluate_diagnostic(session.page.runtime,
            "host.appendChild(dialog);dialog.inert=true;", "<inert-modal-self>",
            &session.page.script_result) && navigation_relayout(&session));
        CHECK(document_node_is_inert(find_id(shadow_host, "modalButton")));
        /* Script focus and controller geometry must agree on inert boundaries,
           including the modal escape and a slot inside the shadow tree. */
        CHECK(script_runtime_evaluate_diagnostic(session.page.runtime,
            "dialog.close();"
            "const shell=document.createElement('div');shell.inert=true;"
            "document.body.appendChild(shell);shell.appendChild(dialog);"
            "dialog.inert=false;dialog.showModal();"
            "const button=dialog.querySelector('button');button.focus();"
            "if(document.activeElement!==button)throw Error('modal trapped');"
            "dialog.close();shell.inert=false;"
            "const slotted=document.createElement('button');shell.appendChild(slotted);"
            "const slots=shell.attachShadow({mode:'open'});"
            "slots.innerHTML='<section inert><slot></slot></section>';"
            "slotted.focus();if(document.activeElement===slotted)throw Error('inert slot');"
            "slots.querySelector('section').inert=false;slotted.focus();"
            "if(document.activeElement!==slotted)throw Error('active slot');",
            "<modal-and-slot-focus>", &session.page.script_result));
        navigation_destroy(&session);
        CHECK(budget.current == 0);
    }
    {
        /* A bot wall must be named instead of leaving a blank page; ordinary
           refusals and successful responses must not be. */
        puts("test: bot-protection walls are recognized generically");
        static const char datadome[] =
            "x-datadome-cid: REDACTED\nserver: DataDome\nx-datadome: protected\n";
        static const char plain[] =
            "server: nginx\ncontent-type: text/html\n";
        static const char aws[] = "x-amzn-waf-action: challenge\n";
        static const char imperva[] = "x-iinfo: 1-2-3\n";
        CHECK(strcmp(tilefinch_bot_wall_header_vendor(
                  403, "DataDome", "", datadome, strlen(datadome)),
                  "DataDome") == 0);
        CHECK(strcmp(tilefinch_bot_wall_header_vendor(
                  429, "", "", datadome + 25, strlen(datadome + 25)),
                  "DataDome") == 0);
        CHECK(tilefinch_bot_wall_header_vendor(
                  200, "DataDome", "", datadome, strlen(datadome)) == NULL);
        CHECK(strcmp(tilefinch_bot_wall_header_vendor(
                  403, "cloudflare", "challenge", plain, strlen(plain)),
                  "Cloudflare") == 0);
        CHECK(strcmp(tilefinch_bot_wall_header_vendor(
                  202, "", "", aws, strlen(aws)), "AWS WAF") == 0);
        CHECK(strcmp(tilefinch_bot_wall_header_vendor(
                  403, "", "", imperva, strlen(imperva)), "Imperva") == 0);
        CHECK(tilefinch_bot_wall_header_vendor(
                  403, "nginx", "", plain, strlen(plain)) == NULL);
        CHECK(tilefinch_bot_wall_header_vendor(
                  404, "DataDome", "", datadome, strlen(datadome)) == NULL);
        CHECK(strcmp(tilefinch_bot_wall_title_vendor(
                  403, "Access to this page has been denied"), "HUMAN") == 0);
        CHECK(tilefinch_bot_wall_title_vendor(200, "Just a moment...")
              == NULL);
        CHECK(tilefinch_bot_wall_title_vendor(403, "Forbidden") == NULL);
        char site[TILEFINCH_BOT_WALL_SITE_LIMIT];
        CHECK(tilefinch_bot_wall_site(
                  "https://www.nytimes.com:443/section?x=1",
                  site, sizeof(site))
              && strcmp(site, "nytimes.com") == 0);
        CHECK(tilefinch_bot_wall_site("https://[2001:db8::1]:8443/",
                                      site, sizeof(site))
              && strcmp(site, "[2001:db8::1]") == 0);
        char notice[80];
        CHECK(tilefinch_bot_wall_notice("nytimes.com", notice,
                                        sizeof(notice))
              && strcmp(notice, "nytimes.com blocked Tilefinch\n"
                                "Bot protection: this site may not work")
                 == 0);
        CHECK(tilefinch_bot_wall_notice(
                  "a-very-long-subdomain.example-news-site.co.uk", notice,
                  sizeof(notice))
              && strncmp(notice, "a-very-long-subdoma... blocked", 30) == 0
              && strlen(notice) < 80);

        static const char human_page[] =
            "<!doctype html><title>Access to this page has been denied"
            "</title><body><div id=px-captcha></div>";
        static const char blank_page[] =
            "<!doctype html><title>example</title><body>"
            "<script src=/big.js></script>";
        static const char article[] =
            "<!doctype html><title>Access Denied</title><body><p>Story";
        static NavigationSession session;
        CHECK(navigation_init(&session, &budget, 2));
        NavigationBotWall wall;
        uint64_t generation = navigation_begin(&session);
        CHECK(navigation_commit_html(&session, generation,
            "https://www.example.com/a", human_page, strlen(human_page),
            480, NULL, NULL, true));
        session.last_http_status = 403;
        CHECK(navigation_bot_wall(&session, &wall)
              && strcmp(wall.vendor, "HUMAN") == 0 && wall.status == 403
              && strcmp(wall.site, "example.com") == 0
              && !wall.blank_after_refused_script
              && wall.paints_nothing);
        /* Headers recorded for the response name the vendor. */
        snprintf(session.last_bot_wall_vendor,
                 sizeof(session.last_bot_wall_vendor), "%s", "DataDome");
        CHECK(navigation_bot_wall(&session, &wall)
              && strcmp(wall.vendor, "DataDome") == 0);
        /* A refused 403 page that paints nothing after its only script was
           refused is a wall whatever its vendor. */
        generation = navigation_begin(&session);
        CHECK(session.last_bot_wall_vendor[0] == '\0');
        CHECK(navigation_commit_html(&session, generation,
            "https://shop.example/", blank_page, strlen(blank_page),
            480, NULL, NULL, true));
        session.last_http_status = 403;
        CHECK(!navigation_bot_wall(&session, &wall));
        session.script_skipped_quota = 1;
        CHECK(navigation_bot_wall(&session, &wall)
              && wall.vendor[0] == '\0' && wall.blank_after_refused_script
              && strcmp(wall.site, "shop.example") == 0);
        /* A wall that shows its message paints; AWS WAF's silent
           challenge (imdb.com) leaves an empty container (its <noscript>
           text is hidden while its script runs), so its page paints
           nothing and the PSP keeps the notice up over it. */
        static const char message_page[] =
            "<!doctype html><title>example</title><body>"
            "<p>Verification Required</p>";
        static const char silent_page[] =
            "<!doctype html><title></title><body>"
            "<div id=challenge-container></div>"
            "<script src=/challenge.js></script>";
        generation = navigation_begin(&session);
        CHECK(navigation_commit_html(&session, generation,
            "https://www.example.com/b", message_page, strlen(message_page),
            480, NULL, NULL, true));
        session.last_http_status = 403;
        snprintf(session.last_bot_wall_vendor,
                 sizeof(session.last_bot_wall_vendor), "%s", "DataDome");
        CHECK(navigation_bot_wall(&session, &wall) && !wall.paints_nothing);
        generation = navigation_begin(&session);
        CHECK(navigation_commit_html(&session, generation,
            "https://www.imdb.com/title/tt0133093/", silent_page,
            strlen(silent_page), 480, NULL, NULL, true));
        session.last_http_status = 202;
        snprintf(session.last_bot_wall_vendor,
                 sizeof(session.last_bot_wall_vendor), "%s", "AWS WAF");
        CHECK(navigation_bot_wall(&session, &wall)
              && strcmp(wall.vendor, "AWS WAF") == 0 && wall.status == 202
              && strcmp(wall.site, "imdb.com") == 0
              && wall.paints_nothing && !wall.blank_after_refused_script);
        /* A successful page is never a wall, whatever its title. */
        generation = navigation_begin(&session);
        session.script_skipped_quota = 0;
        CHECK(navigation_commit_html(&session, generation,
            "https://news.example/", article, strlen(article),
            480, NULL, NULL, true));
        session.last_http_status = 200;
        CHECK(!navigation_bot_wall(&session, &wall));
        navigation_destroy(&session);
        CHECK(budget.current == 0);
    }
    {
        /* BBC, CNN and NYT scripts read these; each was missing or wrong. */
        puts("test: links, anchors, scrolling element and rendered innerText");
        static const char page[] =
            "<!doctype html><meta name=viewport content='width=device-width'>"
            "<style>body{margin:0}p{margin:0 0 8px;height:400px}"
            ".up{text-transform:uppercase}.pre{white-space:pre}"
            ".gone{visibility:hidden}</style><body>"
            "<noscript><b>noscript-content</b></noscript>"
            "<div style='display:none'>hidden-content</div>"
            "<script>var inScript=1</script><style>.x{color:red}</style>"
            "<div id=story><h2>  Head   line </h2><p>Para <a href=/a>"
            "link   a</a></p><p><span class=up>loud</span> and<br>broken "
            "<span class=gone>gone</span><span class=pre>a  b</span></p>"
            "<table><tr><td>c1</td><td>c2</td></tr><tr><td>d1</td>"
            "<td>d2</td></tr></table><a name=top>anchor</a>"
            "<map><area href=/area></map></div>"
            "<div id=detached-parent style='display:none'><i id=inner>x"
            "<b>y</b></i></div>"
            "<div id=line-breaks>A<br style='display:none'>B"
            "<br style='visibility:hidden'>C<br>D</div></body>";
        static NavigationSession session;
        CHECK(navigation_init(&session, &budget, 2));
        navigation_enable_scripts(&session, 4 * MIB, 1000);
        uint64_t generation = navigation_begin(&session);
        CHECK(navigation_commit_html(&session, generation,
            "https://dom.test/apis", page, strlen(page), 480, NULL, NULL,
            true));
        CHECK(script_runtime_evaluate_diagnostic(
            session.page.runtime,
            "globalThis.pocSummary=JSON.stringify("
            "document.getElementById('line-breaks').innerText)",
            "<rendered-breaks>", &session.page.script_result));
        CHECK(strcmp(session.page.script_result.summary, "\"ABC\\nD\"") == 0);
        /* Floats, out-of-flow boxes and flex and grid items are block-level
           whatever their own display. */
        CHECK(script_runtime_evaluate_diagnostic(
            session.page.runtime,
            "{const d=document.createElement('div'),o=[];document.body.append(d);"
            "const t=(s,h)=>{d.style.cssText=s;d.innerHTML=h;o.push(d.innerText)};"
            "const i='<i>p</i><i>q</i>';t('display:flex',i);t('display:grid',i);"
            "t('display:flex','a<i>p</i>b');"
            "t('','x<i style=\"position:absolute\">p</i>y');"
            "t('','x<i style=\"float:left\">p</i>y');"
            "t('','x<b style=\"display:inline-block\">p</b>y');"
            "t('','x<b style=\"display:inline-flex\">'+i+'</b>y');"
            "t('display:flex','<b style=\"display:contents\">'+i+'</b>');"
            "o.push(d.firstChild.innerText);d.remove();globalThis.pocSummary=JSON.stringify(o)}",
            "<rendered-items>", &session.page.script_result));
        CHECK(strcmp(session.page.script_result.summary,
            "[\"p\\nq\",\"p\\nq\",\"a\\np\\nb\",\"x\\np\\ny\","
            "\"x\\np\\ny\",\"xpy\",\"x\\np\\nq\\ny\",\"p\\nq\",\"p\\nq\"]") == 0);
        static const char probe[] =
            "const story=document.getElementById('story');"
            "const fresh=document.createElement('div');"
            "fresh.innerText='one\\ntwo';"
            "globalThis.pocSummary=JSON.stringify(["
            "document.links.length,document.links[0].getAttribute('href'),"
            "document.links[1].tagName,document.anchors.length,"
            "document.anchors[0].name,"
            "document.scrollingElement===document.documentElement,"
            "document.documentElement.scrollHeight>=800,"
            "document.documentElement.scrollHeight"
            "===document.scrollingElement.scrollHeight,"
            "document.documentElement.clientHeight,"
            "story.innerText,"
            "document.getElementById('inner').innerText,"
            "fresh.innerHTML,"
            "document.body.innerText.includes('noscript-content')"
            "||document.body.innerText.includes('hidden-content')"
            "||document.body.innerText.includes('inScript')])";
        CHECK(script_runtime_evaluate_diagnostic(
            session.page.runtime, probe, "<dom-api-probe>",
            &session.page.script_result));
        static const char expected[] =
            "[2,\"/a\",\"AREA\",1,\"top\",true,true,true,272,"
            "\"Head line\\n\\nPara link a\\n\\nLOUD and\\nbroken a  b"
            "\\n\\nc1\\tc2\\nd1\\td2\\nanchor\","
            "\"xy\",\"one<br>two\",false]";
        if (strcmp(session.page.script_result.summary, expected) != 0) {
            fprintf(stderr, "dom api summary=%s error=%s\n",
                    session.page.script_result.summary,
                    session.page.script_result.error);
        }
        CHECK(strcmp(session.page.script_result.summary, expected) == 0);
        navigation_destroy(&session);
        CHECK(budget.current == 0);
    }
    {
        /* CNN's sticky header hid the first lines of every page step: page
           steps subtract full-width bars pinned to the viewport edges. */
        puts("test: page steps exclude pinned top and bottom bars");
        static const char page[] =
            "<!doctype html><meta name=viewport content='width=device-width'>"
            "<style>body{margin:0}"
            "header{position:sticky;top:0;height:40px;background:#c00}"
            "footer{position:fixed;bottom:0;left:0;right:0;height:24px;"
            "background:#00c}"
            "#fab{position:fixed;top:0;right:0;width:40px;height:40px;"
            "background:#0c0}"
            "#tall{height:3000px}</style><body><header>Header</header>"
            "<div id=fab>+</div><div id=tall>Story</div>"
            "<footer>Footer</footer>";
        static const char overlay_page[] =
            "<!doctype html><meta name=viewport content='width=device-width'>"
            "<style>body{margin:0}"
            "#sheet{position:fixed;top:0;left:0;right:0;height:250px;"
            "background:#eee}#tall{height:3000px}</style><body>"
            "<div id=sheet>Dialog</div><div id=tall>Story</div>";
        static NavigationSession session;
        CHECK(navigation_init(&session, &budget, 2));
        uint64_t generation = navigation_begin(&session);
        CHECK(navigation_commit_html(&session, generation,
            "https://page.test/bars", page, strlen(page), 480, NULL, NULL,
            true));
        BrowserController controller;
        CHECK(controller_init(&controller, &session));
        CHECK(session.viewport.css_height == 272);
        int covered_top = -1, covered_bottom = -1;
        controller_page_obstructions(&session.page.layout, 100, 480, 272,
                                     &covered_top, &covered_bottom);
        CHECK(covered_top == 40 && covered_bottom == 24);
        /* 272 - 40 - 24 = 208 visible; keep an eighth (26) as overlap. */
        CHECK(controller_scroll_page(&controller, 1, 272)
              && navigation_current(&session)->scroll_y == 182);
        CHECK(controller_scroll_page(&controller, 1, 272)
              && navigation_current(&session)->scroll_y == 364);
        CHECK(controller_scroll_page(&controller, -1, 272)
              && navigation_current(&session)->scroll_y == 182);
        generation = navigation_begin(&session);
        CHECK(navigation_commit_html(&session, generation,
            "https://page.test/overlay", overlay_page,
            strlen(overlay_page), 480, NULL, NULL, true));
        CHECK(controller_init(&controller, &session));
        controller_page_obstructions(&session.page.layout, 100, 480, 272,
                                     &covered_top, &covered_bottom);
        CHECK(covered_top == 0 && covered_bottom == 0);
        CHECK(controller_scroll_page(&controller, 1, 272)
              && navigation_current(&session)->scroll_y == 238);
        navigation_destroy(&session);
        CHECK(budget.current == 0);
    }
    {
        /* washingtonpost.com pins its header, its section tabs and a
           breaking-news banner one under the other. The banner starts
           below the top quarter, so it only counts as part of the stack. */
        puts("test: page steps exclude stacked pinned bars");
        static const char page[] =
            "<!doctype html><meta name=viewport content='width=device-width'>"
            "<style>body{margin:0}"
            "header,nav,aside{position:sticky;height:40px;background:#c00}"
            "header{top:0}nav{top:40px}aside{top:80px}"
            "#tall{height:3000px}</style><body><header>Header</header>"
            "<nav>Tabs</nav><aside>Breaking</aside>"
            "<div id=tall>Story</div>";
        static NavigationSession session;
        CHECK(navigation_init(&session, &budget, 2));
        uint64_t generation = navigation_begin(&session);
        CHECK(navigation_commit_html(&session, generation,
            "https://page.test/stacked", page, strlen(page), 480, NULL,
            NULL, true));
        BrowserController controller;
        CHECK(controller_init(&controller, &session));
        CHECK(session.page.layout.sticky_count == 3u);
        int covered_top = -1, covered_bottom = -1;
        controller_page_obstructions(&session.page.layout, 300, 480, 272,
                                     &covered_top, &covered_bottom);
        CHECK(covered_top == 120 && covered_bottom == 0);
        /* 272 - 120 = 152 visible; keep an eighth (19) as overlap. */
        CHECK(controller_scroll_page(&controller, 1, 272)
              && navigation_current(&session)->scroll_y == 133);
        CHECK(controller_scroll_page(&controller, 1, 272)
              && navigation_current(&session)->scroll_y == 266);
        navigation_destroy(&session);
        CHECK(budget.current == 0);
    }
    {
        /* Fixed bars that together cover more than half the screen scroll
           away with the page from their place at the top of the document,
           and page steps move a full screen. A short header stays pinned
           with the usual shorter step, and a bottom bar stays pinned unless
           it alone covers more than half. */
        puts("test: pinned bars covering most of the screen scroll away");
        static const char shape[] =
            "<!doctype html><meta name=viewport content='width=device-width'>"
            "<style>body{margin:0}#tall{height:3000px}"
            "#head,#tabs,#foot{position:fixed;left:0;right:0;"
            "background:#c00}#head{top:0;height:%dpx}"
            "#tabs{top:%dpx;height:%dpx}#foot{bottom:0;height:%dpx}"
            "</style><body><div id=tall>Story</div><div id=head>Head</div>"
            "<div id=tabs>Tabs</div><div id=foot>Foot</div>";
        static const struct {
            int head, tabs, foot;
            int covered_top, covered_bottom, first, second;
            bool tabs_in_document;
        } cases[] = {
            /* 60 + 90 = 150 of 272: unpinned, 238 = 272 - 272/8. */
            {60, 90, 0, 0, 0, 238, 476, true},
            /* A 40 px header: pinned, 232 visible less 29 overlap. */
            {40, 0, 0, 40, 0, 203, 406, false},
            /* 40 + 100 = 140: the header goes, the 100 px footer stays. */
            {40, 0, 100, 0, 100, 151, 302, false},
            /* A 140 px footer alone: unpinned too. */
            {0, 0, 140, 0, 0, 238, 476, false},
        };
        for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); ++c) {
            char page[1024];
            snprintf(page, sizeof(page), shape, cases[c].head,
                     cases[c].head, cases[c].tabs, cases[c].foot);
            static NavigationSession session;
            CHECK(navigation_init(&session, &budget, 2));
            uint64_t generation = navigation_begin(&session);
            CHECK(navigation_commit_html(&session, generation,
                "https://page.test/tall-bars", page, strlen(page), 480,
                NULL, NULL, true));
            BrowserController controller;
            CHECK(controller_init(&controller, &session));
            int covered_top = -1, covered_bottom = -1;
            controller_page_obstructions(&session.page.layout, 300, 480,
                                         272, &covered_top, &covered_bottom);
            if (covered_top != cases[c].covered_top
                || covered_bottom != cases[c].covered_bottom) {
                fprintf(stderr, "case %zu covered %d/%d\n", c, covered_top,
                        covered_bottom);
            }
            CHECK(covered_top == cases[c].covered_top
                  && covered_bottom == cases[c].covered_bottom);
            const LayoutNodeBox *tabs = layout_box_for_node(
                &session.page.layout,
                find_id(lxb_dom_interface_node(session.page.document.html),
                        "tabs"));
            CHECK(!cases[c].tabs_in_document
                  || (tabs != NULL && tabs->y == cases[c].head));
            CHECK(controller_scroll_page(&controller, 1, 272)
                  && navigation_current(&session)->scroll_y
                         == cases[c].first);
            CHECK(controller_scroll_page(&controller, 1, 272)
                  && navigation_current(&session)->scroll_y
                         == cases[c].second);
            navigation_destroy(&session);
            CHECK(budget.current == 0);
        }
    }
    {
        puts("test: a clipped skip link becomes visible on first controller focus");
        static const char page[] =
            "<!doctype html><style>"
            ".skip:not(:focus){display:block;position:absolute!important;"
            "clip:rect(1px,1px,1px,1px);width:1px;height:1px;margin:-1px;"
            "border:0;padding:0;overflow:hidden}"
            "</style><body><a class=skip id=skip href=#content>Skip to content</a>"
            "<button id=menu>Menu</button><h1 id=content>Content</h1>";
        static NavigationSession session;
        CHECK(navigation_init(&session, &budget, 2));
        navigation_enable_scripts(&session, 4 * MIB, 1000);
        uint64_t generation = navigation_begin(&session);
        CHECK(navigation_commit_html(&session, generation,
            "https://focus.test/skip", page, strlen(page), 480, NULL, NULL, true));
        BrowserController controller;
        CHECK(controller_init(&controller, &session));
        CHECK(controller_focus_next(&controller));
        int x = 0, y = 0, width = 0, height = 0;
        CHECK(controller_focused_rect(&controller, &x, &y, &width, &height)
              && x >= 0 && width > 1 && height > 1);
        navigation_destroy(&session);
        CHECK(budget.current == 0);
    }
    static const char focus_invalidation_page[] =
        "<!doctype html><style>"
        "a{display:block;width:80px;height:20px}"
        "a:focus{outline:2px solid #123456;outline-offset:3px}"
        "button{display:block;width:60px;height:20px}"
        "button:focus{width:120px}"
        "input:focus+span{color:#ff0000}"
        ".unrelated-menu:has(:focus){padding-top:9px}"
        ".unrelated-menu:has(:focus){--focus-ink:red}"
        ".unrelated-carousel[data-ready=true] li:first-child span:has(a:focus-visible){background:red}"
        ".paint{width:80px;background:transparent;border:1px solid transparent;border-radius:2px}"
        ".paint:focus{width:80px;border-color:#3366cc;"
        "box-shadow:inset 0 0 0 1px #3366cc;outline:1px solid transparent}"
        "</style><body><a id=fast1 href=/1>ONE</a>"
        "<a id=fast2 href=/2>TWO</a><button id=wide>WIDE</button>"
        "<button class=paint id=paint>PAINT</button>"
        "<input id=related><span>STATE</span>";
    static NavigationSession focus_invalidation_navigation;
    CHECK(navigation_init(&focus_invalidation_navigation, &budget, 2));
    navigation_enable_scripts(&focus_invalidation_navigation, 4 * MIB, 1000);
    uint64_t focus_invalidation_generation =
        navigation_begin(&focus_invalidation_navigation);
    CHECK(navigation_commit_html(
        &focus_invalidation_navigation, focus_invalidation_generation,
        "https://focus.test/invalidation", focus_invalidation_page,
        strlen(focus_invalidation_page), 480, NULL, NULL, true));
    BrowserController focus_invalidation_controller;
    CHECK(controller_init(
        &focus_invalidation_controller, &focus_invalidation_navigation));
    lxb_dom_node_t *fast1 = find_id(
        lxb_dom_interface_node(
            focus_invalidation_navigation.page.document.html), "fast1");
    lxb_dom_node_t *fast2 = find_id(
        lxb_dom_interface_node(
            focus_invalidation_navigation.page.document.html), "fast2");
    lxb_dom_node_t *wide = find_id(
        lxb_dom_interface_node(
            focus_invalidation_navigation.page.document.html), "wide");
    lxb_dom_node_t *related = find_id(
        lxb_dom_interface_node(
            focus_invalidation_navigation.page.document.html), "related");
    lxb_dom_node_t *paint = find_id(
        lxb_dom_interface_node(
            focus_invalidation_navigation.page.document.html), "paint");
    size_t focus_invalidation_relayouts =
        focus_invalidation_navigation.incremental_relayouts;
    CHECK(fast1 != NULL && fast2 != NULL && wide != NULL && related != NULL
          && paint != NULL);
    bool fast1_focused =
        controller_focus_node(&focus_invalidation_controller, fast1);
    if (!fast1_focused
        || focus_invalidation_navigation.incremental_relayouts
               != focus_invalidation_relayouts
        || focus_invalidation_navigation.performance
               .focus_outline_relayout_skips != 1) {
        fprintf(stderr, "focus fast1 moved=%d relayouts=%zu/%zu outline=%zu "
                "paint=%zu error=%s\n",
                fast1_focused,
                focus_invalidation_navigation.incremental_relayouts,
                focus_invalidation_relayouts,
                focus_invalidation_navigation.performance
                    .focus_outline_relayout_skips,
                focus_invalidation_navigation.performance
                    .focus_paint_relayout_skips,
                focus_invalidation_navigation.last_error);
    }
    CHECK(fast1_focused
          && focus_invalidation_navigation.incremental_relayouts
                 == focus_invalidation_relayouts
          && focus_invalidation_navigation.performance
                 .focus_outline_relayout_skips == 1);
    ControllerFocusOutline authored_focus = {0};
    CHECK(controller_focused_outline_style(
              &focus_invalidation_controller, &authored_focus)
          && authored_focus.width == 2
          && authored_focus.offset == 3
          && authored_focus.color == 0x123456
          && controller_focus_node(&focus_invalidation_controller, fast2)
          && focus_invalidation_navigation.incremental_relayouts
                 == focus_invalidation_relayouts
          && focus_invalidation_navigation.performance
                 .focus_outline_relayout_skips == 2);
    CHECK(controller_focus_node(&focus_invalidation_controller, paint)
          && focus_invalidation_navigation.incremental_relayouts
                 == focus_invalidation_relayouts
          && focus_invalidation_navigation.performance
                 .focus_paint_relayout_skips == 1
          && focus_invalidation_navigation.focus_paint_generation == 1
          && focus_invalidation_navigation.focus_paint_damage_valid);
    const LayoutNodeBox *paint_box = layout_box_for_node(
        &focus_invalidation_navigation.page.layout, paint);
    int paint_focus_width = 0, paint_focus_height = 0;
    CHECK(paint_box != NULL
          && controller_focused_rect(
              &focus_invalidation_controller, NULL, NULL,
              &paint_focus_width, &paint_focus_height)
          && paint_focus_width == paint_box->width
          && paint_focus_height == paint_box->height
          && paint_focus_height < 30);

    enum { FOCUS_FRAME_WIDTH = 480, FOCUS_FRAME_HEIGHT = 272 };
    size_t focus_frame_pixels =
        (size_t) FOCUS_FRAME_WIDTH * FOCUS_FRAME_HEIGHT;
    uint16_t *fast_focus_frame = budget_malloc(
        &budget, focus_frame_pixels * sizeof(*fast_focus_frame));
    uint16_t *full_focus_frame = budget_malloc(
        &budget, focus_frame_pixels * sizeof(*full_focus_frame));
    TileCache fast_focus_cache = {0}, full_focus_cache = {0};
    CHECK(fast_focus_frame != NULL && full_focus_frame != NULL
          && tile_cache_init(
              &fast_focus_cache, &budget,
              &focus_invalidation_navigation.page.layout, 8)
          && tile_cache_set_frame(
              &fast_focus_cache, fast_focus_frame, focus_frame_pixels)
          && tile_cache_render_frame(
              &fast_focus_cache, 0, FOCUS_FRAME_WIDTH,
              FOCUS_FRAME_HEIGHT, NULL));
    focus_invalidation_navigation.style_rebuild_required = true;
    CHECK(navigation_relayout(&focus_invalidation_navigation)
          && focus_invalidation_navigation.incremental_relayouts
                 == ++focus_invalidation_relayouts
          && tile_cache_init(
              &full_focus_cache, &budget,
              &focus_invalidation_navigation.page.layout, 8)
          && tile_cache_set_frame(
              &full_focus_cache, full_focus_frame, focus_frame_pixels)
          && tile_cache_render_frame(
              &full_focus_cache, 0, FOCUS_FRAME_WIDTH,
              FOCUS_FRAME_HEIGHT, NULL)
          && memcmp(
              fast_focus_frame, full_focus_frame,
              focus_frame_pixels * sizeof(*fast_focus_frame)) == 0);
    tile_cache_destroy(&full_focus_cache);
    tile_cache_destroy(&fast_focus_cache);
    /* Removal and re-application must restore transparent border/shadow
       pixels too, not merely make the focused frame look right. */
    for (unsigned round = 0; round < 2; round++) {
        CHECK(controller_focus_node(&focus_invalidation_controller,
                                    round == 0 ? fast1 : paint)
              && focus_invalidation_navigation.incremental_relayouts
                     == focus_invalidation_relayouts);
        CHECK(tile_cache_init(&fast_focus_cache, &budget,
                  &focus_invalidation_navigation.page.layout, 8)
              && tile_cache_set_frame(&fast_focus_cache, fast_focus_frame, focus_frame_pixels)
              && tile_cache_render_frame(&fast_focus_cache, 0,
                  FOCUS_FRAME_WIDTH, FOCUS_FRAME_HEIGHT, NULL));
        focus_invalidation_navigation.style_rebuild_required = true;
        CHECK(navigation_relayout(&focus_invalidation_navigation)
              && focus_invalidation_navigation.incremental_relayouts == ++focus_invalidation_relayouts
              && tile_cache_init(&full_focus_cache, &budget,
                  &focus_invalidation_navigation.page.layout, 8)
              && tile_cache_set_frame(&full_focus_cache, full_focus_frame, focus_frame_pixels)
              && tile_cache_render_frame(&full_focus_cache, 0,
                  FOCUS_FRAME_WIDTH, FOCUS_FRAME_HEIGHT, NULL)
              && memcmp(fast_focus_frame, full_focus_frame,
                        focus_frame_pixels * sizeof(*fast_focus_frame)) == 0);
        tile_cache_destroy(&full_focus_cache);
        tile_cache_destroy(&fast_focus_cache);
    }
    budget_free(&budget, full_focus_frame);
    budget_free(&budget, fast_focus_frame);

    CHECK(controller_focus_node(&focus_invalidation_controller, wide)
          && focus_invalidation_navigation.incremental_relayouts
                 == ++focus_invalidation_relayouts);
    const LayoutNodeBox *wide_box = layout_box_for_node(
        &focus_invalidation_navigation.page.layout, wide);
    CHECK(wide_box != NULL && wide_box->width >= 120);
    CHECK(controller_focus_node(&focus_invalidation_controller, related)
          && focus_invalidation_navigation.incremental_relayouts
                 == ++focus_invalidation_relayouts);
    navigation_destroy(&focus_invalidation_navigation);
    CHECK(budget.current == 0);

    {
        puts("test: focus paint stays layout-free under a translated ancestor");
        /* A centred panel (translate(-50%,-50%)) bakes its offset into every
           descendant command, so outline and border-paint focus moves skip
           layout exactly as without it; a scaled panel still relayouts. */
        static const char *const panels[2] = {
            "transform:translate(-50%,-50%)", "transform:scale(1.5)" };
        for (unsigned variant = 0; variant < 2; variant++) {
            char page[1024];
            int written = snprintf(page, sizeof(page),
                "<!doctype html><style>"
                "#panel{position:absolute;left:50%%;top:50%%;width:200px;%s}"
                "button{display:block;width:80px;height:20px}"
                "button:focus{outline:2px solid #ffffff;outline-offset:1px}"
                ".paint{background:transparent;border:1px solid #445566;"
                "border-radius:2px}"
                ".paint:focus{border-color:#3366cc;outline:1px solid transparent}"
                "</style><body><div id=panel><button id=one>ONE</button>"
                "<button id=two>TWO</button>"
                "<button class=paint id=paint>PAINT</button></div>",
                panels[variant]);
            CHECK(written > 0 && (size_t) written < sizeof(page));
            static NavigationSession session;
            CHECK(navigation_init(&session, &budget, 2));
            navigation_enable_scripts(&session, 4 * MIB, 1000);
            uint64_t generation = navigation_begin(&session);
            CHECK(navigation_commit_html(&session, generation,
                "https://focus.test/panel", page, strlen(page), 480,
                NULL, NULL, true));
            BrowserController controller;
            CHECK(controller_init(&controller, &session));
            lxb_dom_node_t *root = lxb_dom_interface_node(
                session.page.document.html);
            lxb_dom_node_t *one = find_id(root, "one");
            lxb_dom_node_t *two = find_id(root, "two");
            lxb_dom_node_t *paint_button = find_id(root, "paint");
            CHECK(one != NULL && two != NULL && paint_button != NULL);
            size_t relayouts = session.incremental_relayouts;
            CHECK(controller_focus_node(&controller, one)
                  && controller_focus_node(&controller, two)
                  && controller_focus_node(&controller, paint_button));
            if (variant == 1) {
                CHECK(session.incremental_relayouts > relayouts);
                navigation_destroy(&session);
                CHECK(budget.current == 0);
                continue;
            }
            CHECK(session.incremental_relayouts == relayouts
                  && session.performance.focus_outline_relayout_skips == 2
                  && session.performance.focus_paint_relayout_skips == 1
                  && session.focus_paint_damage_valid);
            int x = 0, y = 0, width = 0, height = 0;
            const LayoutNodeBox *box = layout_box_for_node(
                &session.page.layout, paint_button);
            CHECK(box != NULL
                  && controller_focused_rect(&controller, &x, &y,
                                             &width, &height)
                  && x == box->x && width == box->width);
            enum { PANEL_W = 480, PANEL_H = 272 };
            size_t pixels = (size_t) PANEL_W * PANEL_H;
            uint16_t *fast = budget_malloc(&budget, pixels * sizeof(*fast));
            uint16_t *full = budget_malloc(&budget, pixels * sizeof(*full));
            TileCache fast_cache = {0}, full_cache = {0};
            CHECK(fast != NULL && full != NULL
                  && tile_cache_init(&fast_cache, &budget,
                                     &session.page.layout, 8)
                  && tile_cache_set_frame(&fast_cache, fast, pixels)
                  && tile_cache_render_frame(&fast_cache, 0, PANEL_W,
                                             PANEL_H, NULL));
            session.style_rebuild_required = true;
            CHECK(navigation_relayout(&session)
                  && tile_cache_init(&full_cache, &budget,
                                     &session.page.layout, 8)
                  && tile_cache_set_frame(&full_cache, full, pixels)
                  && tile_cache_render_frame(&full_cache, 0, PANEL_W,
                                             PANEL_H, NULL)
                  && memcmp(fast, full, pixels * sizeof(*fast)) == 0);
            tile_cache_destroy(&full_cache);
            tile_cache_destroy(&fast_cache);
            budget_free(&budget, full);
            budget_free(&budget, fast);
            navigation_destroy(&session);
            CHECK(budget.current == 0);
        }
    }
    {
        puts("test: inset focus reservation is capped and excess falls back to layout");
        char page[8192];
        size_t used = (size_t) snprintf(page, sizeof(page),
            "<!doctype html><style>button{border:1px solid #777;border-radius:2px}"
            "button:focus{box-shadow:inset 0 0 0 2px #36c}</style><body>");
        for (unsigned i = 0; i < 65; i++) {
            int written = snprintf(page + used, sizeof(page) - used,
                "<button id=b%u>Button</button>", i);
            CHECK(written > 0 && (size_t) written < sizeof(page) - used);
            used += (size_t) written;
        }
        static NavigationSession session;
        CHECK(navigation_init(&session, &budget, 2));
        navigation_enable_scripts(&session, 4 * MIB, 1000);
        uint64_t generation = navigation_begin(&session);
        CHECK(navigation_commit_html(&session, generation, "https://focus.test/cap",
                                    page, used, 480, NULL, NULL, true));
        size_t slots = 0;
        for (size_t i = 0; i < session.page.layout.count; i++)
            if (session.page.layout.commands[i].type == DRAW_STROKE_RECT
                && session.page.layout.commands[i].image_fit == LAYOUT_STROKE_FOCUS_INSET)
                slots++;
        CHECK(slots == 64);
        BrowserController controller;
        CHECK(controller_init(&controller, &session));
        lxb_dom_node_t *last = find_id(lxb_dom_interface_node(session.page.document.html), "b64");
        size_t relayouts = session.incremental_relayouts;
        CHECK(controller_focus_node(&controller, last)
              && session.incremental_relayouts == relayouts + 1);
        navigation_destroy(&session);
        CHECK(budget.current == 0);
    }

    {
        puts("test: focus layout retains only exactly unchanged fixed pixels");
        static const char *const changes[] = {
            "", "body:focus-within #bar{background:blue}",
            "body:focus-within #bar{top:8px}",
            "body:focus-within #clip{clip-path:inset(2px)}",
            ".changed{height:21px}", ".changed #bar{background:blue}",
            ".changed{height:21px}", ".changed{height:21px}", "",
            ".changed{height:21px}", ".changed{height:21px}"
        };
        for (size_t variant = 0; variant < sizeof(changes)/sizeof(changes[0]); variant++) {
            char page[4096], icons[2048] = "";
            if (variant >= 7) {
                size_t used = 0;
                for (size_t i = 0; i < (variant == 9 ? 9u : 1u); i++) {
                    int size = variant == 10 ? 1 : 100;
                    int height = variant == 10 ? 1 : 10;
                    int added = snprintf(icons + used, sizeof(icons) - used,
                        "<svg width='%d' height='%d' viewBox='0 0 %d %d'>"
                        "<rect id='glyph' width='%d' height='%d' fill='white'/></svg>",
                        size, height, size, height, size, height);
                    CHECK(added > 0 && (size_t)added < sizeof(icons) - used);
                    used += (size_t)added;
                }
            }
            int length = snprintf(page, sizeof(page),
                "<!doctype html><style>body{margin:0}"
                "#bar{position:fixed;top:0;left:0;width:100px;height:10px;background:red}"
                "button{display:block;margin-top:30px;width:50px;height:20px}"
                "button:focus{height:21px}%s</style><body>"
                "<div id=clip><div id=bar>%s</div></div>"
                "<button id=button>Test</button>", changes[variant], icons);
            CHECK(length > 0 && (size_t) length < sizeof(page));
            static NavigationSession session;
            CHECK(navigation_init(&session, &budget, 2));
            navigation_enable_scripts(&session, 4*MIB, 1000);
            if (variant >= 7)
                navigation_enable_external_resources(&session,
                    2, 32*1024, 32*1024, 4, 64*1024, 32*1024, 64*1024, 1000);
            CHECK(navigation_commit_html(&session, navigation_begin(&session),
                "https://focus.test/fixed", page, (size_t)length, 100, NULL, NULL, true));
            BrowserController controller;
            CHECK(controller_init(&controller, &session));
            uint16_t frame[100*100], oracle[100*100];
            TileCache cache, control;
            CHECK(tile_cache_init(&cache, &budget, &session.page.layout, 4)
                  && tile_cache_set_frame(&cache, frame, 100*100)
                  && tile_cache_render_frame(&cache, 0, 100, 100, NULL)
                  && cache.fixed_ready && cache.fixed_cache_builds == 1);
            if (variant < 4) {
                CHECK(controller_focus_node(&controller, find_id(
                    lxb_dom_interface_node(session.page.document.html), "button")));
            } else {
                CHECK(script_runtime_evaluate_diagnostic(session.page.runtime,
                    variant == 8 ? "document.getElementById('glyph').setAttribute('fill','blue')"
                    : variant == 5 ? "document.body.className='changed'"
                        : "document.getElementById('button').className='changed'",
                    "<fixed-attribute>", &session.page.script_result));
                CHECK(script_runtime_consume_relayout(session.page.runtime)
                    && navigation_relayout(&session));
            }
            bool retained = session.fixed_paint_relayout_generation != 0
                && session.fixed_paint_relayout_generation == session.incremental_relayouts;
            CHECK(retained == (variant == 0 || variant == 4 || variant >= 6));
            if (variant == 6) {
                FontSet temporary;
                CHECK(font_set_load(&temporary, &budget, TILEFINCH_TEST_SANS_FONT,
                    NULL, NULL, NULL, NULL, NULL, NULL, MIB));
                font_set_destroy(&temporary);
            }
            CHECK(retained
                ? tile_cache_replace_layout_damage_preserving_fixed(
                    &cache, &session.page.layout, 0, 0, 100, 100)
                : tile_cache_replace_layout_damage(
                    &cache, &session.page.layout, 0, 0, 100, 100));
            CHECK(tile_cache_render_frame(&cache, 0, 100, 100, NULL));
            size_t expected_builds = variant == 6 || variant >= 8 ? 2u : 1u;
            if (retained && cache.fixed_cache_builds
                != expected_builds)
                fprintf(stderr, "fixed raster builds variant=%zu actual=%zu images=%zu witness=%d/%u\n",
                    variant, cache.fixed_cache_builds, session.page.images.count,
                    cache.fixed_images_valid, cache.fixed_image_count);
            CHECK(!retained || cache.fixed_cache_builds == expected_builds);
            CHECK(tile_cache_init(&control, &budget, &session.page.layout, 4)
                  && tile_cache_set_frame(&control, oracle, 100*100)
                  && tile_cache_render_frame(&control, 0, 100, 100, NULL));
            if (memcmp(frame, oracle, sizeof(frame)) != 0)
                fprintf(stderr, "fixed focus pixel mismatch variant=%zu retained=%d\n", variant, retained);
            CHECK(memcmp(frame, oracle, sizeof(frame)) == 0);
            tile_cache_destroy(&control);
            tile_cache_destroy(&cache);
            navigation_destroy(&session);
            CHECK(budget.current == 0);
        }
    }
    {
        puts("test: boolean focus-within carriers do not invalidate unrelated controls");
        static const char *const selectors[] = {
            ".carrier:where([data-state]:focus-within) .target",
            ".group\\/panel:focus-within .target",
            ".group\\(panel\\):focus-within .target",
            ".carrier:not([loaded],:focus-within) .target",
            ".carrier:is(:where([data-state]:focus-within),.alternate) .target",
            ".outer:has(.carrier:focus-within) .target",
            ":is(.outer:has(.carrier:focus-within),.alternate) .target"
        };
        for (size_t i = 0; i < sizeof(selectors) / sizeof(selectors[0]); i++) {
            char page[1024];
            int length = snprintf(page, sizeof(page),
                "<!doctype html><style>%s{color:red}</style><body class=outer>"
                "<button id=outside>Outside</button>"
                "<section class='carrier group/panel group(panel)' data-state><button id=inside>Inside</button>"
                "<span class=target>Target</span></section>", selectors[i]);
            CHECK(length > 0 && (size_t) length < sizeof(page));
            static NavigationSession session;
            CHECK(navigation_init(&session, &budget, 2));
            navigation_enable_scripts(&session, 4 * MIB, 1000);
            CHECK(navigation_commit_html(&session, navigation_begin(&session),
                "https://focus.test/boolean", page, (size_t) length,
                480, NULL, NULL, true));
            BrowserController controller;
            CHECK(controller_init(&controller, &session));
            lxb_dom_node_t *root = lxb_dom_interface_node(session.page.document.html);
            size_t relayouts = session.incremental_relayouts;
            CHECK(controller_focus_node(&controller, find_id(root, "outside"))
                  && session.incremental_relayouts == relayouts);
            CHECK(controller_focus_node(&controller, find_id(root, "inside"))
                  && session.incremental_relayouts == relayouts + 1u);
            navigation_destroy(&session);
            CHECK(budget.current == 0);
        }
    }
    {
        puts("test: hidden vertical overflow does not become a scroll-handler target");
        static const char page[] = "<!doctype html><style>"
            ".clip{overflow:hidden}.auto{overflow-y:auto}"
            "</style><div class=clip id=wrapper><p id=leaf>Content</p></div>"
            "<div class=auto id=scroller>Scrollable</div>";
        static NavigationSession session;
        CHECK(navigation_init(&session, &budget, 2));
        navigation_enable_scripts(&session, 4 * MIB, 1000);
        CHECK(navigation_commit_html(&session, navigation_begin(&session),
            "https://scroll.test/hidden", page, sizeof(page)-1u,
            480, NULL, NULL, true));
        CHECK(script_runtime_evaluate_diagnostic(session.page.runtime,
            "(()=>{let e=document.getElementById('leaf');"
            "while(e instanceof Element){const s=getComputedStyle(e);"
            "if(/auto|scroll/.test(s.overflowY))break;e=e.parentNode}"
            "const s=getComputedStyle(document.getElementById('wrapper'));"
            "pocSummary=[e===document,s.overflow,s.overflowX,s.overflowY,"
            "getComputedStyle(document.getElementById('scroller')).overflowY]"
            ".join('|')})()", "<overflow-scroll-target>",
            &session.page.script_result)
            && strcmp(session.page.script_result.summary,
                "true|hidden|hidden|hidden|auto") == 0);
        navigation_destroy(&session);
        CHECK(budget.current == 0);
    }
    {
        puts("test: a paint-only focus proof caches absent and transparent outlines");
        static const char page[] = "<!doctype html><style>"
            "button{outline:none}button:focus{outline:none}"
            "button.clear:focus{outline:2px solid transparent}"
            "</style><button id=plain>Plain</button>"
            "<button class=clear id=clear>Clear</button>";
        static NavigationSession session;
        CHECK(navigation_init(&session, &budget, 2));
        navigation_enable_scripts(&session, 4 * MIB, 1000);
        CHECK(navigation_commit_html(&session, navigation_begin(&session),
            "https://focus.test/absent-outline", page, sizeof(page)-1u, 480, NULL, NULL, true));
        BrowserController controller;
        CHECK(controller_init(&controller, &session));
        lxb_dom_node_t *root = lxb_dom_interface_node(session.page.document.html);
        for (unsigned i = 0; i < 2; i++) {
            lxb_dom_node_t *node = find_id(root, i ? "clear" : "plain");
            CHECK(navigation_dispatch_node_event(&session, node, "focus")
                  && session.focus_outline_cache_valid
                  && session.focus_outline_cache_node == node);
            CHECK(controller_focus_node(&controller, node)
                  && !controller.has_authored_focus_outline
                  && !session.focus_outline_cache_valid);
        }
        navigation_destroy(&session);
        CHECK(budget.current == 0);
    }
    {
        puts("test: redundant retained focus values do not require layout");
        static const char page[] = "<!doctype html><style>"
            "html,html:focus-within{scroll-behavior:smooth}"
            "button:focus-within{outline:2px solid blue}"
            "button.changed:focus{scroll-behavior:auto}"
            "</style><body><button id=plain>Plain</button>"
            "<button class=changed id=changed>Changed</button>";
        static NavigationSession session;
        CHECK(navigation_init(&session, &budget, 2));
        navigation_enable_scripts(&session, 4 * MIB, 1000);
        CHECK(navigation_commit_html(&session, navigation_begin(&session),
            "https://focus.test/redundant", page, strlen(page), 480, NULL, NULL, true));
        BrowserController controller;
        CHECK(controller_init(&controller, &session));
        lxb_dom_node_t *root = lxb_dom_interface_node(session.page.document.html);
        size_t relayouts = session.incremental_relayouts;
        CHECK(controller_focus_node(&controller, find_id(root, "plain"))
              && session.incremental_relayouts == relayouts);
        CHECK(controller_focus_node(&controller, find_id(root, "changed"))
              && session.incremental_relayouts == relayouts + 1u);
        navigation_destroy(&session);
        CHECK(budget.current == 0);
    }

    {
        puts("test: focus-only punctuation visibility matches full layout without flow");
        static const char page[] = "<!doctype html><style>body{margin:0}"
            "h2{font-size:32px;line-height:40px;margin:0}"
            "a{padding-right:20px}"
            "a::after{content:'#';position:absolute;font-size:24px;margin-top:.3em;color:red}"
            "a:not(:focus)::after,a:not(:focus)::before{visibility:hidden}"
            "</style><h2 id=head><a id=one href=/one>One</a></h2>"
            "<h2><a id=two href=/two>Two</a></h2>"
            "<div id=other style='height:300px'></div>";
        static NavigationSession session;
        CHECK(navigation_init(&session, &budget, 2));
        navigation_enable_scripts(&session, 4 * MIB, 1000);
        CHECK(navigation_commit_html(&session, navigation_begin(&session),
            "https://focus.test/visibility", page, strlen(page), 480, NULL, NULL, true));
        BrowserController controller;
        CHECK(controller_init(&controller, &session));
        lxb_dom_node_t *root = lxb_dom_interface_node(session.page.document.html);
        CHECK(layout_box_for_node(&session.page.layout, find_id(root, "head"))->height == 40);
        /* Both '#' decorations are indexed, so focus moves need not scan
           the whole display list for them. */
        CHECK(session.page.layout.focus_pseudo_texts_indexed
              && session.page.layout.focus_pseudo_text_count == 2);
        size_t pixels = 480u * 272u;
        uint16_t *fast = budget_malloc(&budget, pixels * sizeof(*fast));
        uint16_t *full = budget_malloc(&budget, pixels * sizeof(*full));
        CHECK(fast != NULL && full != NULL);
        for (unsigned move = 0; move < 4; move++) {
            TileCache fast_cache = {0}, full_cache = {0};
            CHECK(tile_cache_init(&fast_cache, &budget, &session.page.layout, 8)
                  && tile_cache_set_frame(&fast_cache, fast, pixels)
                  && tile_cache_render_frame(&fast_cache, 0, 480, 272, NULL));
            size_t relayouts = session.incremental_relayouts;
            CHECK(controller_focus_node(&controller,
                      find_id(root, move % 2 ? "two" : "one"))
                  && session.incremental_relayouts == relayouts
                  && session.focus_paint_damage_valid
                  && tile_cache_sync_layout_paint(&fast_cache,
                      session.focus_paint_damage_left, session.focus_paint_damage_top,
                      session.focus_paint_damage_right, session.focus_paint_damage_bottom)
                  && tile_cache_render_frame(&fast_cache, 0, 480, 272, NULL));
            tile_cache_destroy(&fast_cache);
            session.style_rebuild_required = true;
            CHECK(navigation_relayout(&session)
                  && tile_cache_init(&full_cache, &budget, &session.page.layout, 8)
                  && tile_cache_set_frame(&full_cache, full, pixels)
                  && tile_cache_render_frame(&full_cache, 0, 480, 272, NULL)
                  && memcmp(fast, full, pixels * sizeof(*fast)) == 0);
            tile_cache_destroy(&full_cache);
        }
        budget_free(&budget, full);
        budget_free(&budget, fast);
        navigation_destroy(&session);
        CHECK(budget.current == 0);
    }

    {
        puts("test: translated pseudo focus paint matches full layout in both directions");
        static const char page[] = "<!doctype html><style>body{margin:0}"
            "a{display:inline-block;position:relative;overflow:hidden;"
            "width:80px;height:24px;outline:none}"
            "a::after{content:'';display:block;position:absolute;left:0;right:0;"
            "bottom:0;margin-bottom:-5px;height:5px;background:#cc0000}"
            "a:focus::after{transform:translateY(-5px)}"
            "a:focus{box-shadow:0 0 0 3px blue}"
            "</style><body><a id=one href=/one>One</a><a id=two href=/two>Two</a>"
            "<div id=other style='height:300px'></div>";
        static NavigationSession session;
        CHECK(navigation_init(&session, &budget, 2));
        navigation_enable_scripts(&session, 4 * MIB, 1000);
        CHECK(navigation_commit_html(&session, navigation_begin(&session),
            "https://focus.test/pseudo", page, strlen(page), 480, NULL, NULL, true));
        BrowserController controller;
        CHECK(controller_init(&controller, &session));
        lxb_dom_node_t *root = lxb_dom_interface_node(session.page.document.html);
        size_t pixels = 480u * 272u;
        uint16_t *fast = budget_malloc(&budget, pixels * sizeof(*fast));
        uint16_t *full = budget_malloc(&budget, pixels * sizeof(*full));
        CHECK(fast != NULL && full != NULL);
        for (unsigned move = 0; move < 4; move++) {
            TileCache fast_cache = {0}, full_cache = {0};
            CHECK(tile_cache_init(&fast_cache, &budget, &session.page.layout, 8)
                  && tile_cache_set_frame(&fast_cache, fast, pixels)
                  && tile_cache_render_frame(&fast_cache, 0, 480, 272, NULL));
            size_t relayouts = session.incremental_relayouts;
            bool moved = controller_focus_node(&controller, find_id(root, move % 2 ? "two" : "one"));
            CHECK(moved
                  && session.incremental_relayouts == relayouts
                  && session.performance.focus_paint_relayout_skips == move + 1u);
            ComputedStyle normal, focused;
            StyleFocusPseudoTranslation translation;
            lxb_dom_node_t *selected = find_id(root, move % 2 ? "two" : "one");
            CHECK(style_focus_pseudo_change_classify(&session.page.stylesheet,
                      selected, NULL, &normal, &focused, &translation, NULL, NULL)
                      == STYLE_FOCUS_CHANGE_OUTSET_PAINT_ONLY
                  && layout_apply_focus_pseudo_translation(&session.page.layout,
                      selected, &translation, true, false, NULL, NULL, NULL, NULL));
            int width = session.page.layout.scroll_width;
            const LayoutNodeBox *box = layout_box_for_node(&session.page.layout, find_id(root,"one"));
            CHECK(box != NULL);
            int content_height = box->content_height;
            CHECK(session.focus_paint_damage_valid
                  && tile_cache_sync_layout_paint(&fast_cache,
                      session.focus_paint_damage_left, session.focus_paint_damage_top,
                      session.focus_paint_damage_right, session.focus_paint_damage_bottom)
                  && tile_cache_render_frame(&fast_cache, 0, 480, 272, NULL));
            tile_cache_destroy(&fast_cache);
            char script[128];
            snprintf(script, sizeof(script),
                "document.getElementById('other').style.height='%upx'", 301u + move);
            CHECK(script_runtime_evaluate_diagnostic(session.page.runtime, script,
                      "<focus-paint-cache>", &session.page.script_result)
                  && script_runtime_consume_relayout(session.page.runtime)
                  && navigation_relayout(&session)
                  && tile_cache_init(&full_cache, &budget, &session.page.layout, 8)
                  && tile_cache_set_frame(&full_cache, full, pixels)
                  && tile_cache_render_frame(&full_cache, 0, 480, 272, NULL)
                  && memcmp(fast, full, pixels * sizeof(*fast)) == 0);
            tile_cache_destroy(&full_cache);
            int height = session.page.layout.height;
            session.style_rebuild_required = true;
            CHECK(navigation_relayout(&session)
                  && session.page.layout.height == height && session.page.layout.scroll_width == width
                  && layout_box_for_node(&session.page.layout, find_id(root,"one"))->content_height == content_height
                  && tile_cache_init(&full_cache, &budget, &session.page.layout, 8)
                  && tile_cache_set_frame(&full_cache, full, pixels)
                  && tile_cache_render_frame(&full_cache, 0, 480, 272, NULL)
                  && memcmp(fast, full, pixels * sizeof(*fast)) == 0);
            tile_cache_destroy(&full_cache);
        }
        budget_free(&budget, full);budget_free(&budget, fast);
        navigation_destroy(&session);
        CHECK(budget.current == 0);
    }

    for (unsigned variant = 0; variant < 2; variant++) {
        /* Border colour, shadow ring and pseudo-element skips patch
           retained commands without a relayout. A later relayout from an
           unrelated cause must paint the live focus state, both when the
           element's retained style entry would hit (variant 0: a sibling's
           height changes) and when only its retained match list would
           replay (variant 1: 64+ rules keep match lists, and an inherited
           ancestor change re-keys every style below it). */
        puts(variant == 0
             ? "test: paint-only focus skips survive an unrelated relayout"
             : "test: paint-only focus skips survive a re-keyed relayout");
        char page[12288];
        int used = snprintf(page, sizeof(page), "<!doctype html><style>body{margin:0}"
            "a{display:inline-block;width:80px;height:24px;margin:4px;"
            "border:2px solid #888888;border-radius:4px;outline:none}"
            "a.b:focus{border-color:#cc0000}"
            "a.o:focus{box-shadow:0 0 0 3px #0000cc}"
            "a.i:focus{box-shadow:inset 0 0 0 3px #00cc00}"
            "a.t{position:relative;overflow:hidden}"
            "a.t::after{content:'';display:block;position:absolute;left:0;"
            "right:0;bottom:0;margin-bottom:-5px;height:5px;background:#cc0000}"
            "a.t:focus::after{transform:translateY(-5px)}"
            "a.v::after{content:'#';position:absolute;color:#cc0000}"
            "a.v:not(:focus)::after{visibility:hidden}"
            "a.l:focus{outline:2px solid #00cc00}");
        CHECK(used > 0);
        for (unsigned rule = 0; variant == 1 && rule < 80u; rule++) {
            int more = snprintf(page + used, sizeof(page) - (size_t) used,
                ".unused%u{color:#%06x}", rule, rule);
            CHECK(more > 0 && (size_t) more < sizeof(page) - (size_t) used);
            used += more;
        }
        int tail = snprintf(page + used, sizeof(page) - (size_t) used,
            "</style><body><div id=wrap>"
            "<a id=b1 class=b href=/b1>B1</a><a id=b2 class=b href=/b2>B2</a>"
            "<a id=o1 class=o href=/o1>O1</a><a id=i1 class=i href=/i1>I1</a>"
            "<a id=t1 class=t href=/t1>T1</a><a id=v1 class=v href=/v1>V1</a>"
            "<a id=l1 class=l href=/l1>L1</a><a id=l2 class=l href=/l2>L2</a></div><div id=other style='height:200px'></div>");
        CHECK(tail > 0 && (size_t) tail < sizeof(page) - (size_t) used);
        used += tail;
        /* The reuse cache exists only from 256 document nodes. */
        for (unsigned filler = 0; filler < 300u; filler++) {
            CHECK(sizeof(page) - (size_t) used > sizeof("<p></p>"));
            memcpy(page + used, "<p></p>", sizeof("<p></p>") - 1u);
            used += (int) sizeof("<p></p>") - 1;
        }
        static NavigationSession session;
        CHECK(navigation_init(&session, &budget, 2));
        navigation_enable_scripts(&session, 4 * MIB, 1000);
        CHECK(navigation_commit_html(&session, navigation_begin(&session),
            "https://focus.test/stale-style", page, (size_t) used, 480,
            NULL, NULL, true));
        CHECK(session.page.layout_reuse != NULL);
        BrowserController controller;
        CHECK(controller_init(&controller, &session));
        lxb_dom_node_t *root = lxb_dom_interface_node(session.page.document.html);
        size_t pixels = 480u * 272u;
        uint16_t *fast = budget_malloc(&budget, pixels * sizeof(*fast));
        uint16_t *full = budget_malloc(&budget, pixels * sizeof(*full));
        CHECK(fast != NULL && full != NULL);
        /* A move between l1 and l2 is outline-only; every other move blurs
           or focuses a patched element and so is a paint skip. */
        static const char *const order[] = {"b1", "b2", "o1", "i1", "t1", "v1",
                                            "l1", "l2", "b1", "i1", "o1", "v1",
                                            "t1", "l2", "l1", "b2"};
        unsigned failures = 0;
        for (unsigned move = 0; move < sizeof(order) / sizeof(order[0]); move++) {
            TileCache fast_cache = {0}, full_cache = {0};
            CHECK(tile_cache_init(&fast_cache, &budget, &session.page.layout, 8)
                  && tile_cache_set_frame(&fast_cache, fast, pixels)
                  && tile_cache_render_frame(&fast_cache, 0, 480, 272, NULL));
            size_t relayouts = session.incremental_relayouts;
            size_t paint_skips = session.performance.focus_paint_relayout_skips;
            size_t outline_skips = session.performance.focus_outline_relayout_skips;
            CHECK(controller_focus_node(&controller, find_id(root, order[move]))
                  && session.incremental_relayouts == relayouts);
            if (order[move][0] == 'l' && move != 0 && order[move - 1u][0] == 'l') {
                /* Between two outline-only targets nothing is repainted. */
                CHECK(session.performance.focus_outline_relayout_skips
                          == outline_skips + 1u
                      && session.performance.focus_paint_relayout_skips
                          == paint_skips);
            } else {
                CHECK(session.performance.focus_paint_relayout_skips
                          == paint_skips + 1u
                      && session.focus_paint_damage_valid
                      && tile_cache_sync_layout_paint(&fast_cache,
                          session.focus_paint_damage_left, session.focus_paint_damage_top,
                          session.focus_paint_damage_right, session.focus_paint_damage_bottom));
            }
            CHECK(tile_cache_render_frame(&fast_cache, 0, 480, 272, NULL));
            tile_cache_destroy(&fast_cache);
            char script[160];
            if (variant == 0)
                snprintf(script, sizeof(script),
                    "document.getElementById('other').style.height='%upx'",
                    201u + move);
            else
                snprintf(script, sizeof(script),
                    "document.getElementById('wrap').style.color='#%06x'",
                    0x101010u + move);
            CHECK(script_runtime_evaluate_diagnostic(session.page.runtime, script,
                      "<focus-stale-style>", &session.page.script_result)
                  && script_runtime_consume_relayout(session.page.runtime)
                  && navigation_relayout(&session)
                  && tile_cache_init(&full_cache, &budget, &session.page.layout, 8)
                  && tile_cache_set_frame(&full_cache, full, pixels)
                  && tile_cache_render_frame(&full_cache, 0, 480, 272, NULL));
            bool same_incremental = memcmp(fast, full, pixels * sizeof(*fast)) == 0;
            tile_cache_destroy(&full_cache);
            session.style_rebuild_required = true;
            CHECK(navigation_relayout(&session)
                  && tile_cache_init(&full_cache, &budget, &session.page.layout, 8)
                  && tile_cache_set_frame(&full_cache, full, pixels)
                  && tile_cache_render_frame(&full_cache, 0, 480, 272, NULL));
            bool same_full = memcmp(fast, full, pixels * sizeof(*fast)) == 0;
            tile_cache_destroy(&full_cache);
            if (!same_incremental || !same_full) {
                fprintf(stderr, "stale focus style variant %u move %u (%s): "
                        "frame differs (incremental %d, full %d)\n", variant,
                        move, order[move], (int) same_incremental,
                        (int) same_full);
                failures++;
            }
        }
        budget_free(&budget, full);
        budget_free(&budget, fast);
        navigation_destroy(&session);
        CHECK(failures == 0 && budget.current == 0);
    }

    {
        /* The retained display list holds a focused element's outline
           unless the move is outline-only. A move that recolours text, a
           border or a shadow ring in place must not leave the blurred
           element's outline (or a currentColor outline's old colour)
           behind. */
        puts("test: paint-only focus moves leave no stale outline");
        static const char page[] = "<!doctype html><style>body{margin:0}"
            "a{display:inline-block;width:80px;height:24px;margin:8px;"
            "color:#123456;outline:none}"
            "a.c:focus{color:#cc0000;outline:2px solid #cc0000}"
            "a.b{border:2px solid #888888;border-radius:4px}"
            "a.b:focus{border-color:#cc0000;outline:2px solid #00cc00}"
            "a.s:focus{box-shadow:0 0 0 3px #0000cc;outline:2px solid #00cc00}"
            "a.k{outline:2px solid currentColor}a.k:focus{color:#cc0000}"
            "</style><body>"
            "<a id=c1 class=c href=/c1>C1</a><a id=c2 class=c href=/c2>C2</a><br>"
            "<a id=b1 class=b href=/b1>B1</a><a id=b2 class=b href=/b2>B2</a><br>"
            "<a id=s1 class=s href=/s1>S1</a><a id=s2 class=s href=/s2>S2</a><br>"
            "<a id=k1 class=k href=/k1>K1</a><a id=k2 class=k href=/k2>K2</a>";
        static NavigationSession session;
        CHECK(navigation_init(&session, &budget, 2));
        navigation_enable_scripts(&session, 4 * MIB, 1000);
        CHECK(navigation_commit_html(&session, navigation_begin(&session),
            "https://focus.test/stale-outline", page, sizeof(page) - 1u, 480,
            NULL, NULL, true));
        BrowserController controller;
        CHECK(controller_init(&controller, &session));
        lxb_dom_node_t *root = lxb_dom_interface_node(session.page.document.html);
        size_t pixels = 480u * 272u;
        uint16_t *fast = budget_malloc(&budget, pixels * sizeof(*fast));
        uint16_t *full = budget_malloc(&budget, pixels * sizeof(*full));
        CHECK(fast != NULL && full != NULL);
        static const char *const pairs[][2] = {
            {"c1", "c2"}, {"b1", "b2"}, {"s1", "s2"}, {"k1", "k2"}
        };
        unsigned failures = 0;
        for (unsigned pair = 0; pair < 4; pair++) {
            /* The outline of the element focused at a full layout is baked
               into the retained display list. */
            CHECK(controller_focus_node(&controller, find_id(root, pairs[pair][0])));
            session.style_rebuild_required = true;
            CHECK(navigation_relayout(&session));
            TileCache fast_cache = {0}, full_cache = {0};
            CHECK(tile_cache_init(&fast_cache, &budget, &session.page.layout, 8)
                  && tile_cache_set_frame(&fast_cache, fast, pixels)
                  && tile_cache_render_frame(&fast_cache, 0, 480, 272, NULL));
            size_t relayouts = session.incremental_relayouts;
            CHECK(controller_focus_node(&controller, find_id(root, pairs[pair][1])));
            bool skipped = session.incremental_relayouts == relayouts;
            if (skipped) {
                CHECK(session.focus_paint_damage_valid
                      && tile_cache_sync_layout_paint(&fast_cache,
                          session.focus_paint_damage_left, session.focus_paint_damage_top,
                          session.focus_paint_damage_right, session.focus_paint_damage_bottom)
                      && tile_cache_render_frame(&fast_cache, 0, 480, 272, NULL));
            } else {
                tile_cache_destroy(&fast_cache);
                CHECK(tile_cache_init(&fast_cache, &budget, &session.page.layout, 8)
                      && tile_cache_set_frame(&fast_cache, fast, pixels)
                      && tile_cache_render_frame(&fast_cache, 0, 480, 272, NULL));
            }
            tile_cache_destroy(&fast_cache);
            session.style_rebuild_required = true;
            CHECK(navigation_relayout(&session)
                  && tile_cache_init(&full_cache, &budget, &session.page.layout, 8)
                  && tile_cache_set_frame(&full_cache, full, pixels)
                  && tile_cache_render_frame(&full_cache, 0, 480, 272, NULL));
            tile_cache_destroy(&full_cache);
            if (memcmp(fast, full, pixels * sizeof(*fast)) != 0) {
                fprintf(stderr, "stale focus outline %s -> %s: frame differs "
                        "(skipped %d)\n", pairs[pair][0], pairs[pair][1],
                        (int) skipped);
                failures++;
            }
        }
        budget_free(&budget, full);
        budget_free(&budget, fast);
        navigation_destroy(&session);
        CHECK(failures == 0 && budget.current == 0);
    }

    for (int scaled = 0; scaled <= 1; scaled++) {
        puts("test: colour and background focus paint matches full layout");
        static const char mobile[] = "<meta name=viewport content='width=device-width'>";
        static const char body[] = "<style>body{margin:0}"
            "a{color:#123456;outline:none}a:focus{color:#cc0000}"
            ".own{color:#0a7a0a}"
            "button{background:#eeeeee;border:1px solid #888888;outline:none}"
            "button:focus{background:#ccddff}"
            ".deco{text-decoration:none}.deco:focus{text-decoration:underline}"
            "#label{display:block;color:black;text-decoration:none}"
            "#label:focus{text-decoration:underline;box-shadow:0 0 0 2px blue}"
            "</style><body><p><a id=one href=/one>One link</a> and "
            "<a id=two href=/two>Two <b>bold</b> <span class=own>own</span></a>"
            "</p><p><button id=three>Three</button> "
            "<a id=four class=deco href=/four>Four</a></p>"
            "<p><a id=five href=/five>Five <img alt=ALT width=40 height=12></a>"
            " <a id=six href=/six>Six <img class=own alt=OWN width=40 height=12>"
            "</a></p><a id=photo href=/photo> \n<img alt='' width=40 height=12> </a>"
            "<a id=label href=/label>More options</a>"
            "<div id=other style='height:300px'></div>";
        char page[sizeof(mobile) + sizeof(body) + 16];
        snprintf(page, sizeof(page), "<!doctype html>%s%s", scaled ? "" : mobile, body);
        FontSet label_fonts;
        CHECK(font_set_load(&label_fonts, &budget, TILEFINCH_TEST_SANS_FONT,
            TILEFINCH_TEST_SERIF_FONT, TILEFINCH_TEST_SANS_ITALIC_FONT,
            TILEFINCH_TEST_SANS_BOLD_FONT, TILEFINCH_TEST_SERIF_BOLD_FONT,
            TILEFINCH_TEST_METRIC_SANS_FONT, TILEFINCH_TEST_METRIC_SANS_BOLD_FONT,
            2 * MIB));
        static NavigationSession session;
        CHECK(navigation_init(&session, &budget, 2));
        navigation_enable_scripts(&session, 4 * MIB, 1000);
        CHECK(navigation_commit_html(&session, navigation_begin(&session),
            "https://focus.test/color", page, strlen(page), 480, &label_fonts, NULL, true));
        BrowserController controller;
        CHECK(controller_init(&controller, &session));
        lxb_dom_node_t *root = lxb_dom_interface_node(session.page.document.html);
        size_t pixels = 480u * 272u;
        uint16_t *fast = budget_malloc(&budget, pixels * sizeof(*fast));
        uint16_t *full = budget_malloc(&budget, pixels * sizeof(*full));
        CHECK(fast != NULL && full != NULL);
        static const char *const order[] = {"photo", "one", "two", "three", "one",
                                            "four", "two", "five", "six",
                                            "five", "one", "photo", "two",
                                            "label", "one", "label", "two"};
        /* The mixed colour and underline change on four needs layout.
           The plain label and ring only need it when scaled. An undecoded image's
           boxed alt text follows the link colour (five) or keeps its own
           (six) without borrowing a text node; it is recoloured or kept by
           its img. The first image-only move has no ink to repaint. */
        const int skips[] = {1, 1, 1, 1, 1, 0, 0, 1, 1, 1, 1, 1, 1,
                             !scaled, !scaled, !scaled, !scaled};
        for (unsigned move = 0; move < sizeof(order) / sizeof(order[0]); move++) {
            TileCache fast_cache = {0}, full_cache = {0};
            CHECK(tile_cache_init(&fast_cache, &budget, &session.page.layout, 8)
                  && tile_cache_set_frame(&fast_cache, fast, pixels)
                  && tile_cache_render_frame(&fast_cache, 0, 480, 272, NULL));
            size_t relayouts = session.incremental_relayouts;
            size_t paint_skips = session.performance.focus_paint_relayout_skips;
            size_t generation = session.focus_paint_generation;
            tilefinch_test_faults()->focus_color_command_visits = 0;
            CHECK(controller_focus_node(&controller, find_id(root, order[move])));
            if (!scaled && strcmp(order[move], "label") == 0) {
                const LayoutDocument *layout = &session.page.layout;
                bool saw_gap = false;
                for (size_t j = 0; j < layout->count; j++) {
                    const DrawCommand *word = &layout->commands[j];
                    if (word->type == DRAW_TEXT && word->text_length == 4
                        && !memcmp(word->text, "More", 4)) {
                        /* The underline covers the following space, a Range
                           ending immediately before the space does not. */
                        int end = layout_text_prefix_width(layout, word, 4, true, NULL);
                        CHECK(draw_command_text_has_underline(word)
                              && end > 0 && end < word->width);
                        saw_gap = true;
                    }
                }
                CHECK(saw_gap);
            }
            bool skipped = session.incremental_relayouts == relayouts;
            if (skips[move] != 2 && (int) skipped != skips[move]) {
                fprintf(stderr, "colour focus move %u (%s): skipped=%d\n",
                        move, order[move], (int) skipped);
                return 1;
            }
            /* One display-list scan per recoloured element (its dry run);
               the apply visits only the runs that scan listed. */
            unsigned long long visits =
                tilefinch_test_faults()->focus_color_command_visits;
            if (skipped && visits > 2u * session.page.layout.count + 16u) {
                fprintf(stderr, "colour focus move %u (%s): %llu command "
                        "visits for %zu commands\n", move, order[move],
                        visits, session.page.layout.count);
                return 1;
            }
            if (move == 0) {
                CHECK(session.focus_paint_generation == generation);
            } else if (skipped) {
                CHECK(session.performance.focus_paint_relayout_skips
                          == paint_skips + 1u
                      && session.focus_paint_damage_valid
                      && tile_cache_sync_layout_paint(&fast_cache,
                          session.focus_paint_damage_left,
                          session.focus_paint_damage_top,
                          session.focus_paint_damage_right,
                          session.focus_paint_damage_bottom)
                      && tile_cache_render_frame(&fast_cache, 0, 480, 272, NULL));
            } else {
                tile_cache_destroy(&fast_cache);
                CHECK(tile_cache_init(&fast_cache, &budget, &session.page.layout, 8)
                      && tile_cache_set_frame(&fast_cache, fast, pixels)
                      && tile_cache_render_frame(&fast_cache, 0, 480, 272, NULL));
            }
            tile_cache_destroy(&fast_cache);
            /* An unrelated relayout after the recolour must not reuse the
               element's style from the other state. */
            char script[128];
            snprintf(script, sizeof(script),
                "document.getElementById('other').style.height='%upx'", 301u + move);
            CHECK(script_runtime_evaluate_diagnostic(session.page.runtime, script,
                      "<focus-colour>", &session.page.script_result)
                  && script_runtime_consume_relayout(session.page.runtime)
                  && navigation_relayout(&session)
                  && tile_cache_init(&full_cache, &budget, &session.page.layout, 8)
                  && tile_cache_set_frame(&full_cache, full, pixels)
                  && tile_cache_render_frame(&full_cache, 0, 480, 272, NULL));
            bool same_incremental = memcmp(fast, full, pixels * sizeof(*fast)) == 0;
            tile_cache_destroy(&full_cache);
            session.style_rebuild_required = true;
            CHECK(navigation_relayout(&session)
                  && tile_cache_init(&full_cache, &budget, &session.page.layout, 8)
                  && tile_cache_set_frame(&full_cache, full, pixels)
                  && tile_cache_render_frame(&full_cache, 0, 480, 272, NULL));
            bool same_full = memcmp(fast, full, pixels * sizeof(*fast)) == 0;
            tile_cache_destroy(&full_cache);
            if (!same_incremental || !same_full) {
                fprintf(stderr, "colour focus move %u (%s): frame differs "
                        "(incremental %d, full %d)\n", move, order[move],
                        (int) same_incremental, (int) same_full);
                return 1;
            }
        }
        budget_free(&budget, full);
        budget_free(&budget, fast);
        navigation_destroy(&session);
        font_set_destroy(&label_fonts);
        CHECK(budget.current == 0);
    }

    {
        puts("test: layered focus rings retain unchanged shadows and control geometry");
        static const char page[] = "<!doctype html><style>body{margin:0;height:900px}"
            "button,input,textarea,select{display:block;width:120px;height:28px;"
            "margin:10px;border:1px solid gray;border-radius:6px;background:white;"
            "box-shadow:0 1px 2px #555,1px 2px 3px #aaa;outline:none}"
            "button:focus,input:focus,textarea:focus,select:focus{"
            "box-shadow:0 1px 2px #555,1px 2px 3px #aaa,0 0 0 2px blue}"
            "</style><button id=one>One</button><input id=two value=Two>"
            "<textarea id=three>Three</textarea><select id=four><option>Four</option></select>";
        static NavigationSession session;
        CHECK(navigation_init(&session, &budget, 2));
        navigation_enable_scripts(&session, 4 * MIB, 1000);
        CHECK(navigation_commit_html(&session, navigation_begin(&session),
            "https://focus.test/layered", page, sizeof(page)-1u, 480, NULL, NULL, true));
        BrowserController controller;
        CHECK(controller_init(&controller, &session));
        lxb_dom_node_t *root = lxb_dom_interface_node(session.page.document.html);
        uint16_t *fast = budget_malloc(&budget, 480u*272u*sizeof(*fast));
        uint16_t *full = budget_malloc(&budget, 480u*272u*sizeof(*full));
        CHECK(fast && full);
        const char *ids[] = {"one", "two", "three", "four", "three", "two", "one"};
        for (size_t move=0; move<sizeof(ids)/sizeof(ids[0]); move++) {
            size_t relayouts = session.incremental_relayouts;
            CHECK(controller_focus_node(&controller, find_id(root, ids[move]))
                && session.incremental_relayouts == relayouts
                && navigation_current(&session)->scroll_y == 0);
            TileCache cache = {0};
            CHECK(tile_cache_init(&cache, &budget, &session.page.layout, 8)
                && tile_cache_set_frame(&cache, fast, 480u*272u)
                && tile_cache_render_frame(&cache, 0, 480, 272, NULL));
            tile_cache_destroy(&cache);
            int height = session.page.layout.height;
            session.style_rebuild_required = true;
            CHECK(navigation_relayout(&session) && session.page.layout.height == height
                && tile_cache_init(&cache, &budget, &session.page.layout, 8)
                && tile_cache_set_frame(&cache, full, 480u*272u)
                && tile_cache_render_frame(&cache, 0, 480, 272, NULL)
                && memcmp(fast, full, 480u*272u*sizeof(*fast)) == 0);
            tile_cache_destroy(&cache);
        }
        budget_free(&budget, fast); budget_free(&budget, full);
        navigation_destroy(&session);
        CHECK(budget.current == 0);
    }
    {
        puts("test: removing an offset shadow preserves cached paint and navigation");
        for (unsigned stretched = 0; stretched < 2; stretched++) {
        char page[1024];
        int length = snprintf(page, sizeof(page), "<!doctype html><meta name=viewport content='width=device-width'>"
            "<style>body{margin:0;height:900px}button{display:block;width:100px;height:28px;"
            "border:1px solid gray;border-radius:6px;background:white;box-shadow:0 1px 0 red}"
            "button:focus{box-shadow:none;border-color:blue;outline:none}%s</style>"
            "<section><button id=one>One</button><button id=two>Two</button></section>",
            stretched ? "section{display:flex;height:80px}button{height:auto}" : "");
        CHECK(length > 0 && (size_t) length < sizeof(page));
        static NavigationSession session;
        CHECK(navigation_init(&session, &budget, 2));
        navigation_enable_scripts(&session, 4 * MIB, 1000);
        CHECK(navigation_commit_html(&session, navigation_begin(&session),
            "https://focus.test/shadow-removal", page, strlen(page), 480, NULL, NULL, true));
        BrowserController controller;
        CHECK(controller_init(&controller, &session));
        lxb_dom_node_t *root = lxb_dom_interface_node(session.page.document.html);
        size_t pixels = 480u * 272u;
        uint16_t *fast = budget_malloc(&budget, pixels * sizeof(*fast));
        uint16_t *full = budget_malloc(&budget, pixels * sizeof(*full));
        CHECK(fast && full);
        TileCache cache = {0};
        CHECK(tile_cache_init(&cache, &budget, &session.page.layout, 8)
              && tile_cache_set_frame(&cache, fast, pixels)
              && tile_cache_render_frame(&cache, 0, 480, 272, NULL));
        size_t relayouts = session.incremental_relayouts;
        for (unsigned move = 0; move < 4; move++) {
            CHECK(controller_focus_node(&controller, find_id(root, move % 2 ? "two" : "one")));
            CHECK(session.incremental_relayouts == relayouts);
            CHECK(navigation_current(&session)->scroll_y == 0);
            CHECK(tile_cache_sync_layout_paint(&cache,
                      session.focus_paint_damage_left, session.focus_paint_damage_top,
                      session.focus_paint_damage_right, session.focus_paint_damage_bottom)
                  && tile_cache_render_frame(&cache, 0, 480, 272, NULL));
        }
        tile_cache_destroy(&cache);
        int height = session.page.layout.height;
        session.style_rebuild_required = true;
        CHECK(navigation_relayout(&session) && session.page.layout.height == height
              && navigation_current(&session)->scroll_y == 0
              && tile_cache_init(&cache, &budget, &session.page.layout, 8)
              && tile_cache_set_frame(&cache, full, pixels)
              && tile_cache_render_frame(&cache, 0, 480, 272, NULL)
              && memcmp(fast, full, pixels * sizeof(*fast)) == 0);
        tile_cache_destroy(&cache);
        budget_free(&budget, fast);budget_free(&budget, full);
        navigation_destroy(&session);
        CHECK(budget.current == 0);
        }
    }

    {
        puts("test: local focus layout retains unrelated cascade entries");
        char page[16384];
        size_t used = (size_t) snprintf(page, sizeof(page),
            "<!doctype html><meta name=viewport content='width=device-width'>"
            "<style>button{display:block;width:100px;height:28px}"
            "button:focus{width:120px;outline:none}"
            ".unrelated:focus+span{--accent:red;color:red}"
            ".elsewhere:focus-within p{color:blue}</style><button id=target>Target</button>");
        for (unsigned i = 0; i < 300; i++) {
            int added = snprintf(page + used, sizeof(page) - used, "<p>Paragraph %u</p>", i);
            CHECK(added > 0 && (size_t) added < sizeof(page) - used);
            used += (size_t) added;
        }
        static NavigationSession session;
        CHECK(navigation_init(&session, &budget, 2));
        navigation_enable_scripts(&session, 4 * MIB, 1000);
        CHECK(navigation_commit_html(&session, navigation_begin(&session),
            "https://focus.test/local-layout", page, used, 480, NULL, NULL, true));
        BrowserController controller;
        CHECK(controller_init(&controller, &session));
        lxb_dom_node_t *target = find_id(lxb_dom_interface_node(session.page.document.html), "target");
        CHECK(session.page.layout_reuse != NULL && style_focus_change_is_local(&session.page.stylesheet, target));
        size_t resets = session.performance.layout_reuse_full_resets;
        size_t relayouts = session.incremental_relayouts;
        ComputedStyle normal, focused;
        StyleFocusPseudoTranslation translation;
        bool local = false;
        /* Unsupported geometry still supplies a locality receipt, so the
           fallback need not repeat the selector/pseudo proof. */
        CHECK(style_focus_pseudo_change_classify(&session.page.stylesheet,
                  target, NULL, &normal, &focused, &translation, &local, NULL)
                  == STYLE_FOCUS_CHANGE_UNSAFE
              && local && normal.width == 100 && focused.width == 120);
        CHECK(controller_focus_node(&controller, target)
              && session.incremental_relayouts == relayouts + 1u
              && session.performance.layout_reuse_full_resets == resets
              && layout_box_for_node(&session.page.layout, target)->width == 120
              && navigation_current(&session)->scroll_y == 0);
        navigation_destroy(&session);
        CHECK(budget.current == 0);
    }

    {
        puts("test: same-card focus keeps a shared ancestor styled");
        static const char page[] =
            "<!doctype html><meta name=viewport content='width=device-width'>"
            "<style>body{margin:0}.card{height:48px}.rail:has(:focus-visible) .card{padding-top:4px}"
            ".card:is(:focus-visible,:has(:focus-visible)){height:64px}"
            "a{display:inline-block;width:64px;height:20px}"
            "a:focus{outline:2px solid red}</style>"
            "<section class=rail><div class=card id=card1>"
            "<a id=a href=/a>A</a><a id=b href=/b>B</a></div>"
            "<div class=card id=card2><a id=c href=/c>C</a></div></section>"
            "<a id=outside href=/out>Out</a>";
        static NavigationSession session;
        CHECK(navigation_init(&session, &budget, 2));
        navigation_enable_scripts(&session, 4 * MIB, 1000);
        CHECK(navigation_commit_html(&session, navigation_begin(&session),
            "https://focus.test/cards", page, sizeof(page) - 1u, 480,
            NULL, NULL, true));
        BrowserController controller;
        CHECK(controller_init(&controller, &session));
        lxb_dom_node_t *root =
            lxb_dom_interface_node(session.page.document.html);
        lxb_dom_node_t *a = find_id(root, "a"), *b = find_id(root, "b");
        lxb_dom_node_t *c = find_id(root, "c");
        lxb_dom_node_t *card1 = find_id(root, "card1");
        lxb_dom_node_t *card2 = find_id(root, "card2");
        CHECK(layout_box_for_node(&session.page.layout, card1)->height == 48);
        CHECK(controller_focus_node(&controller, a)
              && layout_box_for_node(&session.page.layout, card1)->height == 68);
        size_t relayouts = session.incremental_relayouts;
        CHECK(controller_focus_node(&controller, b)
              && session.incremental_relayouts == relayouts
              && layout_box_for_node(&session.page.layout, card1)->height == 68
              && navigation_current(&session)->scroll_y == 0);
        CHECK(controller_focus_node(&controller, c)
              && session.incremental_relayouts == relayouts + 1u
              && layout_box_for_node(&session.page.layout, card1)->height == 52
              && layout_box_for_node(&session.page.layout, card2)->height == 68);
        CHECK(controller_focus_node(&controller, find_id(root, "outside"))
              && layout_box_for_node(&session.page.layout, card1)->height == 48
              && layout_box_for_node(&session.page.layout, card2)->height == 48);
        /* Two records with opposite final values are not sufficient: a
           transient write can coalesce without changing the old marker. */
        relayouts = session.incremental_relayouts;
        ScriptResult result = {0};
        CHECK(script_runtime_evaluate_diagnostic(session.page.runtime,
            "let x=document.getElementById('a');"
            "x.setAttribute('data-tilefinch-focus','');x.removeAttribute('data-tilefinch-focus');"
            "document.getElementById('b').setAttribute('data-tilefinch-focus','');",
            "https://focus.test/move.js", &result) && navigation_relayout(&session)
            && session.incremental_relayouts == relayouts + 1u
            && layout_box_for_node(&session.page.layout, card1)->height == 68);
        navigation_destroy(&session);
        CHECK(budget.current == 0);
    }

    {
        puts("test: nonlocal focus retains unrelated styles only with inert variables");
        for (unsigned variant = 0; variant < 4; variant++) {
            char page[32768];
            size_t used = (size_t) snprintf(page, sizeof(page),
                "<!doctype html><meta name=viewport content='width=device-width'>"
                "<style>body{margin:0}button{width:80px;height:24px}"
                ".panel .actions{opacity:1;height:20px;background:red}"
                ".panel:focus-within .actions{opacity:.5}"
                ".unused:focus+span{--accent:red}%s",
                variant == 1 ? ".panel:focus-within{--h:30px}.actions{height:var(--h,20px)}"
                : variant == 2 ? ".panel:not(:focus-within){--h:30px}.actions{height:var(--h,20px)}"
                : variant == 3 ? ":scope:focus{--accent:red}"
                : "");
            /* Self-only rules must not exhaust the nonlocal plan's bounded
               keyless slots or invalidate unrelated paragraph styles. */
            for (unsigned i = 0; i < 80; i++) {
                int added = snprintf(page + used, sizeof(page) - used,
                    i < 65 ? ":focus{outline:%upx solid blue}"
                           : ".unused:focus .actions{outline:%upx solid blue}", i + 1u);
                CHECK(added > 0 && (size_t) added < sizeof(page) - used);
                used += (size_t) added;
            }
            int added = snprintf(page + used, sizeof(page) - used,
                "</style><section class=panel><button id=inside>Inside</button>"
                "<div class=actions>Actions</div></section><button id=outside>Outside</button>");
            CHECK(added > 0 && (size_t) added < sizeof(page) - used);
            used += (size_t) added;
            for (unsigned i = 0; i < 300; i++) {
                added = snprintf(page + used, sizeof(page) - used, "<p>Paragraph %u</p>", i);
                CHECK(added > 0 && (size_t) added < sizeof(page) - used);
                used += (size_t) added;
            }
            static NavigationSession session;
            CHECK(navigation_init(&session, &budget, 2));
            navigation_enable_scripts(&session, 4 * MIB, 1000);
            CHECK(navigation_commit_html(&session, navigation_begin(&session),
                "https://focus.test/nonlocal-variables", page, used, 480, NULL, NULL, true));
            BrowserController controller;
            CHECK(controller_init(&controller, &session));
            lxb_dom_node_t *root = lxb_dom_interface_node(session.page.document.html);
            lxb_dom_node_t *inside = find_id(root, "inside");
            CHECK(session.page.layout_reuse != NULL
                  && !style_focus_change_is_local(&session.page.stylesheet, inside)
                  && style_focus_custom_properties_unchanged(&session.page.stylesheet, inside)
                         == (variant == 0));
            size_t pixels = 480u * 272u;
            uint16_t *fast = budget_malloc(&budget, pixels * sizeof(*fast));
            uint16_t *full = budget_malloc(&budget, pixels * sizeof(*full));
            CHECK(fast && full);
            for (unsigned move = 0; move < 4; move++) {
                LayoutReuseStats before, after;
                layout_reuse_cache_stats(session.page.layout_reuse, &before);
                CHECK(controller_focus_node(&controller,
                    move % 2 ? find_id(root, "outside") : inside));
                layout_reuse_cache_stats(session.page.layout_reuse, &after);
                /* A bounded focus relayout resolves only its region's
                   paragraphs (about forty); a complete one all 300. */
                if (variant == 0) CHECK(after.full_resets == before.full_resets
                    && after.style_hits > before.style_hits
                        + (navigation_bounded_focus_region_end(&session) != 0
                           ? 20u : 200u));
                TileCache cache = {0};
                CHECK(tile_cache_init(&cache, &budget, &session.page.layout, 8)
                      && tile_cache_set_frame(&cache, fast, pixels)
                      && tile_cache_render_frame(&cache, 0, 480, 272, NULL));
                tile_cache_destroy(&cache);
                int height = session.page.layout.height;
                session.style_rebuild_required = true;
                CHECK(navigation_relayout(&session)
                      && session.page.layout.height == height
                      && navigation_current(&session)->scroll_y == 0
                      && tile_cache_init(&cache, &budget, &session.page.layout, 8)
                      && tile_cache_set_frame(&cache, full, pixels)
                      && tile_cache_render_frame(&cache, 0, 480, 272, NULL)
                      && memcmp(fast, full, pixels * sizeof(*fast)) == 0);
                tile_cache_destroy(&cache);
            }
            budget_free(&budget, fast); budget_free(&budget, full);
            navigation_destroy(&session);
            CHECK(budget.current == 0);
        }
    }

    {
        puts("test: unrelated and offscreen controls cannot exhaust visible focus ring slots");
        for (unsigned variant = 0; variant < 2; variant++) {
            char page[16384];
            size_t used = (size_t) snprintf(page, sizeof(page),
                "<!doctype html><meta name=viewport content='width=device-width'>"
                "<style>body{margin:0;height:2400px}button{border:0;border-radius:0;"
                "padding:6px;width:80px;height:30px}"
                "button:focus{outline:2px solid var(--outline,blue);box-shadow:none}"
                ".ring{display:inline-block}"
                ".ring:focus{box-shadow:inset 0 0 0 2px blue;outline:none}"
                "</style><body>%s",
                variant ? "<div style='height:2000px'></div>" : "");
            /* Large-page reuse owns the viewport admission hint (small pages
               deliberately avoid that cache and keep full-layout fallback). */
            for (unsigned i = 0; i < 300; i++) {
                int added = snprintf(page + used, sizeof(page) - used,
                    "<button class='%s'>Other %u</button>", variant ? "ring" : "", i);
                CHECK(added > 0 && (size_t) added < sizeof(page) - used);
                used += (size_t) added;
            }
            int added = snprintf(page + used, sizeof(page) - used,
                "<button class=ring id=visible>Visible</button>");
            CHECK(added > 0 && (size_t) added < sizeof(page) - used);
            used += (size_t) added;
            static NavigationSession session;
            CHECK(navigation_init(&session, &budget, 2));
            navigation_enable_scripts(&session, 4 * MIB, 1000);
            CHECK(navigation_commit_html(&session, navigation_begin(&session),
                "https://focus.test/admission", page, used, 480, NULL, NULL, true));
            lxb_dom_node_t *visible = find_id(
                lxb_dom_interface_node(session.page.document.html), "visible");
            const LayoutNodeBox *visible_box = layout_box_for_node(&session.page.layout, visible);
            CHECK(visible_box != NULL && navigation_set_scroll(&session, visible_box->y));
            session.style_rebuild_required = true;
            CHECK(navigation_relayout(&session));
            BrowserController controller;
            CHECK(controller_init(&controller, &session));
            size_t relayouts = session.incremental_relayouts;
            CHECK(controller_focus_node(&controller, visible)
                  && session.incremental_relayouts == relayouts
                  && session.performance.focus_paint_relayout_skips == 1u);
            navigation_destroy(&session);
            CHECK(budget.current == 0);
        }
    }

    puts("test: relational and inherited focus dependencies force layout");
    {
        static const char *const refusals[] = {
            "button:focus{box-shadow:inset 1px 0 0 2px #36c}",
            "button:focus{box-shadow:inset 0 0 2px 2px #36c}",
            "button:focus{box-shadow:inset 0 0 0 1px #36c,inset 0 0 0 2px #fff}",
            "button{position:relative;box-shadow:0 1px 2px #555}"
                "button:focus{z-index:1;box-shadow:0 1px 2px #555,0 0 0 2px blue}",
            "button{box-shadow:0 1px 2px #555}"
                "button:focus{box-shadow:0 1px 3px #555,0 0 0 2px blue}",
            "button{box-shadow:0 1px 2px #555}"
                "button:focus{box-shadow:0 1px 2px #555,inset 0 0 0 2px blue}",
            "body{opacity:.5}button:focus{box-shadow:inset 0 0 0 1px #36c}",
            "button{background:red;border-color:transparent}button:focus{border-color:blue}",
            "button::after{content:'text'}button:focus::after{transform:translateY(-2px)}",
            "button::after{content:'';position:absolute;width:10px;height:5px;background:red}"
                "button:focus::after{width:20px}",
            "body{height:600px}button::after{content:'';position:absolute;top:0;"
                "width:10px;height:5px;background:red}button:focus::after{transform:translateY(128px)}"
        };
        for (size_t i = 0; i < sizeof(refusals) / sizeof(refusals[0]); i++) {
            char page[1024];
            int length = snprintf(page, sizeof(page),
                "<!doctype html><style>button{border:1px solid #777;border-radius:2px}%s"
                "</style><body><button id=b>Button</button>", refusals[i]);
            CHECK(length > 0 && (size_t) length < sizeof(page));
            static NavigationSession session;
            CHECK(navigation_init(&session, &budget, 2));
            navigation_enable_scripts(&session, 4 * MIB, 1000);
            uint64_t generation = navigation_begin(&session);
            CHECK(navigation_commit_html(&session, generation, "https://focus.test/complex",
                                        page, (size_t) length, 480, NULL, NULL, true));
            BrowserController controller;
            CHECK(controller_init(&controller, &session));
            size_t relayouts = session.incremental_relayouts;
            CHECK(controller_focus_next(&controller)
                  && session.incremental_relayouts == relayouts + 1);
            navigation_destroy(&session);
            CHECK(budget.current == 0);
        }
    }
    static const char focus_dependency_page[] =
        "<!doctype html><style>"
        "body:has(.has-source:focus-visible) .has-target{color:#ff0000}"
        ".within:focus-within .within-target{color:#00ff00}"
        ".custom:focus{--descendant-focus:#ff0000}"
        ".custom span{color:var(--descendant-focus,#000000)}"
        "</style><body>"
        "<button class=has-source id=has-source>HAS</button>"
        "<span class=has-target>REMOTE</span>"
        "<div class=within><input id=within><span class=within-target>WITHIN</span></div>"
        "<button class=custom id=custom>CUSTOM<span>CHILD</span></button>";
    static NavigationSession focus_dependency_navigation;
    CHECK(navigation_init(&focus_dependency_navigation, &budget, 2));
    navigation_enable_scripts(&focus_dependency_navigation, 4 * MIB, 1000);
    uint64_t focus_dependency_generation =
        navigation_begin(&focus_dependency_navigation);
    CHECK(navigation_commit_html(
        &focus_dependency_navigation, focus_dependency_generation,
        "https://focus.test/dependencies", focus_dependency_page,
        strlen(focus_dependency_page), 480, NULL, NULL, true));
    BrowserController focus_dependency_controller;
    CHECK(controller_init(
        &focus_dependency_controller, &focus_dependency_navigation));
    lxb_dom_node_t *has_source = find_id(
        lxb_dom_interface_node(
            focus_dependency_navigation.page.document.html), "has-source");
    lxb_dom_node_t *within = find_id(
        lxb_dom_interface_node(
            focus_dependency_navigation.page.document.html), "within");
    lxb_dom_node_t *custom = find_id(
        lxb_dom_interface_node(
            focus_dependency_navigation.page.document.html), "custom");
    size_t focus_dependency_relayouts =
        focus_dependency_navigation.incremental_relayouts;
    CHECK(has_source != NULL && within != NULL && custom != NULL
          && controller_focus_node(&focus_dependency_controller, has_source)
          && focus_dependency_navigation.incremental_relayouts
                 == ++focus_dependency_relayouts
          && controller_focus_node(&focus_dependency_controller, within)
          && focus_dependency_navigation.incremental_relayouts
                 == ++focus_dependency_relayouts
          && controller_focus_node(&focus_dependency_controller, custom)
          && focus_dependency_navigation.incremental_relayouts
                 == ++focus_dependency_relayouts
          && focus_dependency_navigation.performance
                 .focus_paint_relayout_skips == 0);
    navigation_destroy(&focus_dependency_navigation);
    CHECK(budget.current == 0);

    puts("test: repeated host focus stays bounded and reflects activeElement");
    char focus_page[32768];
    size_t focus_page_length = (size_t) snprintf(
        focus_page, sizeof(focus_page),
        "<!doctype html><style>a{display:block;padding:2px}</style><body>"
        "<script>var focusRealm=1</script><div><div><div><section><article>");
    for (size_t i = 0; i < 200 && focus_page_length < sizeof(focus_page); i++) {
        int written = snprintf(
            focus_page + focus_page_length,
            sizeof(focus_page) - focus_page_length,
            "<p><a id=focus-%zu href=/%zu>focus %zu</a></p>", i, i, i);
        CHECK(written > 0
              && (size_t) written
                     < sizeof(focus_page) - focus_page_length);
        focus_page_length += (size_t) written;
    }
    static NavigationSession bounded_focus_navigation;
    CHECK(navigation_init(&bounded_focus_navigation, &budget, 2));
    navigation_enable_scripts(&bounded_focus_navigation, 4 * MIB, 1000);
    uint64_t bounded_focus_generation =
        navigation_begin(&bounded_focus_navigation);
    CHECK(navigation_commit_html(
        &bounded_focus_navigation, bounded_focus_generation,
        "https://focus.test/", focus_page, focus_page_length,
        480, NULL, NULL, true));
    BrowserController bounded_focus_controller;
    CHECK(controller_init(
        &bounded_focus_controller, &bounded_focus_navigation));
    size_t completed_focus_moves = 0;
    size_t failed_focus_dispatches = 0;
    for (; completed_focus_moves < 400; completed_focus_moves++) {
        if (!controller_focus_next(&bounded_focus_controller)) break;
        if (!bounded_focus_navigation.page.script_result.success)
            failed_focus_dispatches++;
    }
    size_t focused_id_length = 0;
    const char *focused_id = document_attribute(
        bounded_focus_controller.focus_node, "id", &focused_id_length);
    char active_focus_probe[256];
    snprintf(
        active_focus_probe, sizeof(active_focus_probe),
        "globalThis.pocSummary=document.activeElement?.id==='%.*s'"
        "?'bounded-focus:ok':'bounded-focus:'+(document.activeElement?.id||"
        "'none')",
        (int) focused_id_length, focused_id == NULL ? "" : focused_id);
    bool active_focus_evaluated = script_runtime_evaluate_diagnostic(
        bounded_focus_navigation.page.runtime, active_focus_probe,
        "<bounded-focus-probe>",
        &bounded_focus_navigation.page.script_result);
    if (completed_focus_moves != 400 || failed_focus_dispatches != 0
        || !active_focus_evaluated
        || strcmp(bounded_focus_navigation.page.script_result.summary,
                  "bounded-focus:ok") != 0) {
        fprintf(
            stderr,
            "bounded focus moves=%zu dispatch-failures=%zu index=%zu "
            "evaluated=%s summary=\"%s\" error=\"%s\"\n",
            completed_focus_moves, failed_focus_dispatches,
            bounded_focus_controller.focus_index,
            active_focus_evaluated ? "yes" : "no",
            bounded_focus_navigation.page.script_result.summary,
            bounded_focus_navigation.page.script_result.error);
    }
    CHECK(completed_focus_moves == 400 && failed_focus_dispatches == 0
          && active_focus_evaluated
          && bounded_focus_navigation.incremental_relayouts == 0
          && bounded_focus_navigation.performance
                 .focus_outline_relayout_skips == 400
          && strcmp(
              bounded_focus_navigation.page.script_result.summary,
              "bounded-focus:ok") == 0);
    navigation_destroy(&bounded_focus_navigation);
    CHECK(budget.current == 0);

    /* toggle comes in a task of its own, after the script. */
    puts("test: bounded dialog and popover state");
    static const char modal_page[] =
        "<!doctype html><style>body{margin:0;padding:0}dialog:modal{width:180px;"
        "height:40px}#pop:popover-open{width:120px;height:30px}</style><body>"
        "<dialog id=modal><button id=inside>OK</button></dialog>"
        "<dialog id=closed>CLOSED</dialog><div id=pop popover>MENU</div>"
        "<p id=result>WAIT</p><script>const modal=document.getElementById('modal'),"
        "inside=document.getElementById('inside'),pop=document.getElementById('pop'),"
        "events=[];let blocked=true;modal.addEventListener('cancel',event=>{events."
        "push('cancel:'+event.isTrusted);if(blocked){blocked=false;event.preventDefault();}});"
        "modal.addEventListener('close',event=>events.push('close:'+event.isTrusted));"
        "modal.showModal();const opened=modal.open&&modal.matches(':modal')&&modal."
        "matches(':open')&&document.activeElement===inside;modal.requestClose('blocked');"
        "const stayed=modal.open&&modal.returnValue==='';modal.requestClose('accepted');"
        "const closed=!modal.open&&modal.returnValue==='accepted';modal.showModal();"
        "let first=true;pop.addEventListener('beforetoggle',event=>{events.push('before:'"
        "+event.oldState+'>'+event.newState+':'+event.isTrusted);if(first){first=false;"
        "event.preventDefault();}});pop.addEventListener('toggle',event=>events.push('toggle:'"
        "+event.oldState+'>'+event.newState+':'+event.isTrusted));pop.showPopover();"
        "const popBlocked=!pop.matches(':popover-open');pop.showPopover();pop.hidePopover();"
        "pop.togglePopover(true);const popOpen=pop.matches(':popover-open')&&!pop.matches(':open');"
        "globalThis.pocSummary=opened&&stayed&&closed&&modal.matches(':modal')&&"
        "popBlocked&&popOpen&&events.filter(value=>value==='cancel:true').length===2&&"
        "!events.includes('close:true')&&!events.join().includes('toggle')"
        "?'modal-popover:ok':'modal-popover:'+events.join('|');document.getElementById('result')."
        "textContent=pocSummary;</script></body>";
    static NavigationSession modal_navigation;
    CHECK(navigation_init(&modal_navigation, &budget, 2));
    navigation_enable_scripts(&modal_navigation, 3 * MIB, 1000);
    uint64_t modal_generation = navigation_begin(&modal_navigation);
    CHECK(navigation_commit_html(
        &modal_navigation, modal_generation,
        "https://modal.test/", modal_page, strlen(modal_page),
        480, NULL, NULL, true));
    if (strcmp(modal_navigation.page.script_result.summary,
               "modal-popover:ok") != 0) {
        fprintf(stderr, "modal summary=%s error=%s\n",
                modal_navigation.page.script_result.summary,
                modal_navigation.page.script_result.error);
    }
    CHECK(strcmp(modal_navigation.page.script_result.summary,
                 "modal-popover:ok") == 0);
    lxb_dom_node_t *modal_root = lxb_dom_interface_node(
        modal_navigation.page.document.html);
    lxb_dom_node_t *modal_node = find_id(modal_root, "modal");
    lxb_dom_node_t *closed_node = find_id(modal_root, "closed");
    lxb_dom_node_t *popover_node = find_id(modal_root, "pop");
    ComputedStyle modal_style = style_for_node(
        &modal_navigation.page.stylesheet, modal_node, NULL);
    ComputedStyle closed_style = style_for_node(
        &modal_navigation.page.stylesheet, closed_node, NULL);
    ComputedStyle popover_style = style_for_node(
        &modal_navigation.page.stylesheet, popover_node, NULL);
    const LayoutNodeBox *modal_box = layout_box_for_node(
        &modal_navigation.page.layout, modal_node);
    const LayoutNodeBox *popover_box = layout_box_for_node(
        &modal_navigation.page.layout, popover_node);
    CHECK(modal_style.fixed_position && modal_style.has_z_index
          && modal_style.z_index > 1000000 && modal_style.width == 180
          && closed_style.display == DISPLAY_NONE
          && popover_style.fixed_position && popover_style.has_z_index
          && popover_style.z_index > modal_style.z_index
          && popover_style.width == 120
          && modal_box != NULL && modal_box->width == 218
          && popover_box != NULL && popover_box->width == 134
          && modal_navigation.page.layout.fixed_count == 2);
    navigation_destroy(&modal_navigation);
    CHECK(budget.current == 0);

    puts("test: details disclosure activation while background work is pending");
    static const char details_page[] =
        "<!doctype html><style>details p{display:block;position:fixed}</style>"
        "<body><details id=disclosure><summary id=summary>More"
        " information</summary><p id=secret>DISCLOSED CONTENT</p></details>"
        "<p id=result>WAIT</p><script>const details=document.getElementById("
        "'disclosure'),summary=document.getElementById('summary');let toggles=0;"
        "details.addEventListener('toggle',event=>details.setAttribute('data-toggle',"
        "++toggles+':'+event.oldState+'>'+event.newState+':'+event.isTrusted));summary.click();"
        "const opened=details.open&&details.matches(':open');summary.click();"
        "globalThis.pocSummary=opened&&!details.open&&summary instanceof "
        "HTMLSummaryElement&&details instanceof HTMLDetailsElement&&details."
        "getAttribute('data-toggle')===null?'details:ok':'details:fail';"
        "document.getElementById('result').textContent=pocSummary;"
        "let backgroundSteps=0;function backgroundStep(){backgroundSteps++;"
        "if(backgroundSteps<32)setTimeout(backgroundStep,0);}"
        "setTimeout(backgroundStep,0);</script></body>";
    static NavigationSession details_navigation;
    CHECK(navigation_init(&details_navigation, &budget, 2));
    navigation_enable_scripts(&details_navigation, 3 * MIB, 1000);
    uint64_t details_generation = navigation_begin(&details_navigation);
    CHECK(navigation_commit_html(
              &details_navigation, details_generation,
              "https://details.test/", details_page, strlen(details_page),
              480, NULL, NULL, true)
          && details_navigation.page.script_result.pending_tasks > 0
          && navigation_advance_runtime(&details_navigation, 1, 1)
          && details_navigation.page.script_result.pending_tasks > 0
          && strcmp(details_navigation.page.script_result.summary,
                    "details:ok") == 0
          && command_x(&details_navigation.page.layout,
                       "DISCLOSED") < 0);
    lxb_dom_node_t *details_root = lxb_dom_interface_node(
        details_navigation.page.document.html);
    lxb_dom_node_t *details_node = find_id(details_root, "disclosure");
    lxb_dom_node_t *summary_node = find_id(details_root, "summary");
    BrowserController details_controller;
    ControllerAction details_action;
    CHECK(attribute_equals(details_node, "data-toggle", "1:closed>closed:true")
          && controller_init(&details_controller, &details_navigation)
          && controller_focus_node(&details_controller, summary_node)
          && controller_activate(&details_controller, &details_action)
          && details_action.type == CONTROLLER_ACTION_CONTROL
          && lxb_dom_element_has_attribute(
                 lxb_dom_interface_element(details_node),
                 (const lxb_char_t *) "open", 4)
          && attribute_equals(details_node, "data-toggle",
                              "1:closed>closed:true")
          && command_x(&details_navigation.page.layout,
                       "DISCLOSED") >= 0
          && details_navigation.page.script_result.pending_tasks > 0);
    for (int i = 0; i < 4 && !attribute_equals(
             details_node, "data-toggle", "2:closed>open:true"); ++i)
        CHECK(navigation_advance_runtime(&details_navigation, 1, 1));
    CHECK(attribute_equals(details_node, "data-toggle", "2:closed>open:true"));
    CHECK(controller_focus_node(&details_controller, summary_node)
          && controller_activate(&details_controller, &details_action)
          && !lxb_dom_element_has_attribute(
                  lxb_dom_interface_element(details_node),
                  (const lxb_char_t *) "open", 4)
          && attribute_equals(details_node, "data-toggle",
                              "2:closed>open:true")
          && command_x(&details_navigation.page.layout,
                       "DISCLOSED") < 0
          && details_navigation.page.script_result.pending_tasks > 0);
    for (int i = 0; i < 4 && !attribute_equals(
             details_node, "data-toggle", "3:open>closed:true"); ++i)
        CHECK(navigation_advance_runtime(&details_navigation, 1, 1));
    CHECK(attribute_equals(details_node, "data-toggle", "3:open>closed:true"));
    navigation_destroy(&details_navigation);
    CHECK(budget.current == 0);

    puts("test: checkbox and radio activation defaults");
    static const char choice_page[] =
        "<!doctype html><style>#check:checked{width:77px}</style><body>"
        "<input id=check type=checkbox><input id=cancel type=checkbox>"
        "<input id=radio-a type=radio name=group checked>"
        "<input id=radio-b type=radio name=group><p id=result>WAIT</p><script>"
        "const check=document.getElementById('check'),cancel=document.getElementById("
        "'cancel'),a=document.getElementById('radio-a'),b=document.getElementById("
        "'radio-b'),events=[];for(const type of ['click','input','change'])check."
        "addEventListener(type,event=>events.push(type+':'+check.checked+':'"
        "+event.isTrusted));cancel.addEventListener('click',event=>{events.push("
        "'cancel-sees:'+cancel.checked);event.preventDefault();});b.addEventListener("
        "'click',event=>events.push('radio-click:'+a.checked+':'+b.checked));"
        "check.click();const checked=check.checked&&check.matches(':checked');"
        "const cancelled=!cancel.click()&&!cancel.checked;b.click();const radios="
        "!a.checked&&b.checked;globalThis.pocSummary=checked&&cancelled&&radios&&"
        "events.join('|')==='click:true:false|input:true:true|change:true:true|"
        "cancel-sees:true|radio-click:false:true'?'choices:ok':'choices:'+events."
        "join('|');document.getElementById('result').textContent=pocSummary;"
        "</script></body>";
    static NavigationSession choice_navigation;
    CHECK(navigation_init(&choice_navigation, &budget, 2));
    navigation_enable_scripts(&choice_navigation, 3 * MIB, 1000);
    uint64_t choice_generation = navigation_begin(&choice_navigation);
    bool choice_committed = navigation_commit_html(
        &choice_navigation, choice_generation,
        "https://choices.test/", choice_page, strlen(choice_page),
        480, NULL, NULL, true);
    if (!choice_committed
        || strcmp(choice_navigation.page.script_result.summary,
                  "choices:ok") != 0) {
        fprintf(stderr, "choice summary=\"%s\" error=\"%s\"\n",
                choice_navigation.page.script_result.summary,
                choice_navigation.page.script_result.error);
    }
    CHECK(choice_committed
          && strcmp(choice_navigation.page.script_result.summary,
                    "choices:ok") == 0);
    lxb_dom_node_t *choice_root = lxb_dom_interface_node(
        choice_navigation.page.document.html);
    lxb_dom_node_t *check_node = find_id(choice_root, "check");
    lxb_dom_node_t *radio_a_node = find_id(choice_root, "radio-a");
    lxb_dom_node_t *radio_b_node = find_id(choice_root, "radio-b");
    ComputedStyle checked_choice_style = style_for_node(
        &choice_navigation.page.stylesheet, check_node, NULL);
    BrowserController choice_controller;
    ControllerAction choice_action;
    bool radio_a_checked = document_control_checked(radio_a_node);
    bool radio_b_checked = document_control_checked(radio_b_node);
    if (!checked_choice_style.has_width || checked_choice_style.width != 77
        || radio_a_checked || !radio_b_checked) {
        fprintf(stderr,
                "choice pre-controller style_width=%s:%d radio_a=%s "
                "radio_b=%s summary=\"%s\"\n",
                checked_choice_style.has_width ? "yes" : "no",
                checked_choice_style.width,
                radio_a_checked ? "checked" : "unchecked",
                radio_b_checked ? "checked" : "unchecked",
                choice_navigation.page.script_result.summary);
    }
    bool choice_controller_initialized = controller_init(
        &choice_controller, &choice_navigation);
    bool choice_focused = choice_controller_initialized
        && controller_focus_node(&choice_controller, check_node);
    bool choice_activated = choice_focused
        && controller_activate(&choice_controller, &choice_action);
    bool check_still_checked = document_control_checked(check_node);
    if (!choice_controller_initialized || !choice_focused || !choice_activated
        || choice_action.type != CONTROLLER_ACTION_CONTROL
        || check_still_checked) {
        fprintf(stderr,
                "choice controller init=%s focus=%s activate=%s action=%d "
                "checked_after=%s last_cancelled=%s\n",
                choice_controller_initialized ? "yes" : "no",
                choice_focused ? "yes" : "no",
                choice_activated ? "yes" : "no",
                (int) choice_action.type,
                check_still_checked ? "yes" : "no",
                choice_navigation.page.script_result.last_event_cancelled
                    ? "yes" : "no");
    }
    CHECK(checked_choice_style.has_width && checked_choice_style.width == 77
          && !radio_a_checked
          && radio_b_checked
          && choice_controller_initialized
          && choice_focused
          && choice_activated
          && choice_action.type == CONTROLLER_ACTION_CONTROL
          && !check_still_checked);
    ComputedStyle unchecked_choice_style = style_for_node(
        &choice_navigation.page.stylesheet, check_node, NULL);
    CHECK(!unchecked_choice_style.has_width
          && attribute_equals(check_node, "data-tilefinch-focus", ""));
    navigation_destroy(&choice_navigation);
    CHECK(budget.current == 0);

    puts("test: select and option state model");
    static const char select_page[] =
        "<!doctype html><body><form id=form><select id=single name=choice>"
        "<option id=alpha value=a>ALPHA OPTION</option><optgroup>"
        "<option id=beta value=b>BETA OPTION</option></optgroup></select>"
        "<select id=multi name=many multiple><option value=x selected>X</option>"
        "<option value=y selected>Y</option></select></form><p id=result>WAIT</p>"
        "<script>const single=document.getElementById('single'),alpha=document."
        "getElementById('alpha'),beta=document.getElementById('beta'),multi="
        "document.getElementById('multi');const initial=single.value==='a'&&"
        "single.selectedIndex===0&&alpha.selected&&single.options.item(1)===beta&&"
        "beta.index===1;single.value='b';const changed=single.value==='b'&&"
        "single.selectedIndex===1&&!alpha.selected&&beta.selected&&single."
        "selectedOptions.length===1;const multiple=multi.multiple&&multi."
        "selectedOptions.length===2&&new FormData(document.getElementById('form'))."
        "getAll('many').join(',')==='x,y';globalThis.pocSummary=initial&&changed&&"
        "multiple?'select:ok':'select:fail';document.getElementById('result')."
        "textContent=pocSummary;</script></body>";
    static NavigationSession select_navigation;
    CHECK(navigation_init(&select_navigation, &budget, 2));
    navigation_enable_scripts(&select_navigation, 3 * MIB, 1000);
    uint64_t select_generation = navigation_begin(&select_navigation);
    bool select_committed = navigation_commit_html(
        &select_navigation, select_generation,
        "https://select.test/", select_page, strlen(select_page),
        480, NULL, NULL, true);
    if (!select_committed
        || strcmp(select_navigation.page.script_result.summary,
                  "select:ok") != 0
        || command_x(&select_navigation.page.layout, "BETA") < 0
        || command_x(&select_navigation.page.layout, "ALPHA") >= 0) {
        fprintf(stderr, "select committed=%d summary=%s error=%s beta=%d alpha=%d "
                "handles=%zu/%zu high=%zu exhaustions=%zu\n",
                select_committed,
                select_navigation.page.script_result.summary,
                select_navigation.page.script_result.error,
                command_x(&select_navigation.page.layout, "BETA"),
                command_x(&select_navigation.page.layout, "ALPHA"),
                select_navigation.page.script_result.dom_handle_slots_live,
                select_navigation.page.script_result.dom_handle_slots_peak,
                select_navigation.page.script_result.dom_handle_slots_high_water,
                select_navigation.page.script_result.dom_handle_exhaustions);
    }
    CHECK(select_committed
          && strcmp(select_navigation.page.script_result.summary,
                    "select:ok") == 0
          && command_x(&select_navigation.page.layout, "BETA") >= 0
          && command_x(&select_navigation.page.layout, "ALPHA") < 0);
    lxb_dom_node_t *select_root = lxb_dom_interface_node(
        select_navigation.page.document.html);
    lxb_dom_node_t *alpha_node = find_id(select_root, "alpha");
    lxb_dom_node_t *beta_node = find_id(select_root, "beta");
    CHECK(!lxb_dom_element_has_attribute(
              lxb_dom_interface_element(alpha_node),
              (const lxb_char_t *) "selected", 8)
          && !lxb_dom_element_has_attribute(
                 lxb_dom_interface_element(beta_node),
                 (const lxb_char_t *) "selected", 8));
    navigation_destroy(&select_navigation);
    CHECK(budget.current == 0);

    puts("test: bounded form constraint validation");
    static const char validation_page[] =
        "<!doctype html><body><form id=form><input id=field name=code required "
        "pattern='[0-9]{3}' minlength=3 maxlength=3><select id=kind required>"
        "<option value=''>Choose</option><option value=ok>Okay</option></select>"
        "<button id=submit>Send</button></form><p id=result>WAIT</p><script>"
        "const form=document.getElementById('form'),field=document.getElementById("
        "'field'),kind=document.getElementById('kind'),submit=document.getElementById("
        "'submit');let invalid=[];field.addEventListener('invalid',event=>invalid."
        "push('field:'+event.isTrusted+':'+event.bubbles));kind.addEventListener("
        "'invalid',event=>invalid.push('kind:'+event.isTrusted));const missing="
        "!form.checkValidity()&&field.validity.valueMissing&&kind.validity."
        "valueMissing;field.value='12';kind.value='ok';const pattern=!field."
        "checkValidity()&&field.validity.patternMismatch&&!field.validity.tooShort;"
        "field.value='123';field.setCustomValidity('Nope');const custom=!field."
        "checkValidity()&&field.validity.customError&&field.validationMessage==="
        "'Nope';field.setCustomValidity('');let submitted=false;form.addEventListener("
        "'submit',event=>{submitted=event.submitter===submit;event.preventDefault();});"
        "form.requestSubmit(submit);globalThis.pocSummary=missing&&pattern&&custom&&"
        "field.validity.valid&&submitted&&field instanceof HTMLInputElement&&field."
        "validity instanceof ValidityState&&invalid.join('|')==='field:true:false|"
        "kind:true|field:true:false|field:true:false'?'validation:ok':'validation:'"
        "+invalid.join('|');document.getElementById('result').textContent=pocSummary;"
        "</script></body>";
    static NavigationSession validation_navigation;
    CHECK(navigation_init(&validation_navigation, &budget, 2));
    navigation_enable_scripts(&validation_navigation, 3 * MIB, 1000);
    uint64_t validation_generation = navigation_begin(&validation_navigation);
    bool validation_committed = navigation_commit_html(
        &validation_navigation, validation_generation,
        "https://validation.test/", validation_page,
        strlen(validation_page), 480, NULL, NULL, true);
    if (!validation_committed
        || strcmp(validation_navigation.page.script_result.summary,
                  "validation:ok") != 0
        || command_x(&validation_navigation.page.layout,
                     "validation:ok") < 0) {
        fprintf(stderr, "validation committed=%d summary=%s error=%s x=%d\n",
                validation_committed,
                validation_navigation.page.script_result.summary,
                validation_navigation.page.script_result.error,
                command_x(&validation_navigation.page.layout,
                          "validation:ok"));
    }
    CHECK(validation_committed
          && strcmp(validation_navigation.page.script_result.summary,
                    "validation:ok") == 0
          && command_x(&validation_navigation.page.layout,
                       "validation:ok") >= 0);
    navigation_destroy(&validation_navigation);
    CHECK(budget.current == 0);

    puts("test: label control forwarding");
    static const char label_page[] =
        "<!doctype html><body><label id=label for=choice>Enable choice</label>"
        "<input id=choice type=checkbox><label id=blocked for=other>Blocked</label>"
        "<input id=other type=checkbox><p id=result>WAIT</p><script>const label="
        "document.getElementById('label'),choice=document.getElementById('choice'),"
        "blocked=document.getElementById('blocked'),other=document.getElementById("
        "'other'),events=[];for(const type of ['click','input','change'])choice."
        "addEventListener(type,event=>events.push(type+':'+choice.checked+':'"
        "+event.isTrusted));blocked.addEventListener('click',event=>event."
        "preventDefault());label.click();blocked.click();globalThis.pocSummary="
        "label.control===choice&&label.form===null&&choice.checked&&!other.checked&&"
        "events.join('|')==='click:true:false|input:true:true|change:true:true'"
        "?'label:ok':'label:'+events.join('|');document.getElementById('result')."
        "textContent=pocSummary;</script></body>";
    static NavigationSession label_navigation;
    CHECK(navigation_init(&label_navigation, &budget, 2));
    navigation_enable_scripts(&label_navigation, 3 * MIB, 1000);
    uint64_t label_generation = navigation_begin(&label_navigation);
    CHECK(navigation_commit_html(
              &label_navigation, label_generation,
              "https://label.test/", label_page, strlen(label_page),
              480, NULL, NULL, true)
          && strcmp(label_navigation.page.script_result.summary,
                    "label:ok") == 0);
    lxb_dom_node_t *label_root = lxb_dom_interface_node(
        label_navigation.page.document.html);
    lxb_dom_node_t *label_node = find_id(label_root, "label");
    lxb_dom_node_t *labeled_choice_node = find_id(label_root, "choice");
    BrowserController label_controller;
    ControllerAction label_action;
    CHECK(controller_init(&label_controller, &label_navigation)
          && controller_focus_node(&label_controller, label_node)
          && controller_activate(&label_controller, &label_action)
          && label_action.type == CONTROLLER_ACTION_CONTROL
          && !document_control_checked(labeled_choice_node)
          && attribute_equals(labeled_choice_node,
                              "data-tilefinch-focus", ""));
    navigation_destroy(&label_navigation);
    CHECK(budget.current == 0);

    puts("test: page capability tracing preserves behavior and freezes failures");
    static const char capability_trace_page[] =
        "<!doctype html><body><script id=trace-script></script></body>";
    static const char capability_trace_platform_source[] =
        "const array=new Array(2),xhr=new XMLHttpRequest();array[0]=7;"
        "const entries=performance.getEntries().map(entry=>({name:entry.name})),"
        "uaData=navigator.userAgentData.toJSON();let cloneable=true;"
        "try{postMessage({entries,uaData},'*')}catch(_){cloneable=false}"
        "let proxyRefused=false;try{postMessage(new Proxy({},{}),'*')}"
        "catch(error){proxyRefused=error?.name==='DataCloneError'}"
        "xhr.responseType='text';const workerURL=URL.createObjectURL(new Blob(["
        "'void 0'],{type:'text/javascript'})),worker=new Worker(workerURL);"
        "URL.revokeObjectURL(workerURL);worker.terminate();let refused=false;"
        "try{URL.createObjectURL({})}catch(error){refused=error instanceof "
        "TypeError}globalThis.pocSummary=array[0]===7&&xhr.responseType==='text'"
        "&&worker instanceof Worker&&refused&&cloneable&&proxyRefused"
        "?'TRACE-PLATFORM-OK':"
        "'TRACE-PLATFORM-BAD'";
    static NavigationSession capability_trace_platform_navigation;
    CHECK(navigation_init(&capability_trace_platform_navigation, &budget, 2));
    navigation_enable_scripts(&capability_trace_platform_navigation,
                              4 * MIB, 1000);
    navigation_enable_page_capability_trace(
        &capability_trace_platform_navigation, true);
    uint64_t capability_trace_platform_generation =
        navigation_begin(&capability_trace_platform_navigation);
    bool capability_trace_platform_committed = navigation_commit_html(
        &capability_trace_platform_navigation,
        capability_trace_platform_generation, "https://trace.test/",
        capability_trace_page, strlen(capability_trace_page),
        480, NULL, NULL, true);
    lxb_dom_node_t *capability_trace_platform_script =
        capability_trace_platform_committed
          ? find_id(lxb_dom_interface_node(
                        capability_trace_platform_navigation.page.document.html),
                    "trace-script")
          : NULL;
    bool capability_trace_platform_evaluated =
        capability_trace_platform_script != NULL
        && script_runtime_evaluate_external_typed(
            capability_trace_platform_navigation.page.runtime,
            capability_trace_platform_script,
            capability_trace_platform_source,
            strlen(capability_trace_platform_source),
            "https://trace.test/platform-probe.js", false,
            &capability_trace_platform_navigation.page.script_result);
    bool capability_trace_platform_collected =
        capability_trace_platform_evaluated
        && navigation_collect_page_capability_trace(
            &capability_trace_platform_navigation);
    CHECK(capability_trace_platform_collected
          && strcmp(capability_trace_platform_navigation.page.script_result.summary,
                    "TRACE-PLATFORM-OK") == 0
          && strstr(capability_trace_platform_navigation.last_page_trace,
                    "call:URL.createObjectURL") != NULL
          && strstr(capability_trace_platform_navigation.last_page_trace,
                    "new:Worker") != NULL);
    navigation_destroy(&capability_trace_platform_navigation);
    CHECK(budget.current == 0);

    static const char capability_trace_source[] =
        "const missing='tilefinchMissingProbe' in navigator,"
        "map=new Map([['answer',42]]),set=new Set(['present']),"
        "bytes=new Uint8Array(4);crypto.getRandomValues(bytes);"
        "trustedTypes.createPolicy('trace',{createHTML:value=>value});"
        "Math.max(1,2);"
        "setTimeout(()=>{Math.min(3,4);throw new Error('trace-freeze')},0);"
        "setTimeout(()=>{JSON.stringify({after:true})},0);"
        "globalThis.pocSummary=!missing&&map.get('answer')===42"
        "&&set.has('present')&&bytes instanceof Uint8Array"
        "&&document.documentElement.querySelectorAll('body').length===1"
        "?'TRACE-SEMANTICS-OK':'TRACE-SEMANTICS-BAD'";
    static NavigationSession capability_trace_navigation;
    CHECK(navigation_init(&capability_trace_navigation, &budget, 2));
    navigation_enable_scripts(&capability_trace_navigation, 4 * MIB, 1000);
    navigation_enable_page_capability_trace(
        &capability_trace_navigation, true);
    uint64_t capability_trace_generation =
        navigation_begin(&capability_trace_navigation);
    bool capability_trace_committed = navigation_commit_html(
        &capability_trace_navigation, capability_trace_generation,
        "https://trace.test/", capability_trace_page,
        strlen(capability_trace_page), 480, NULL, NULL, true);
    lxb_dom_node_t *capability_trace_script = capability_trace_committed
        ? find_id(lxb_dom_interface_node(
                      capability_trace_navigation.page.document.html),
                  "trace-script")
        : NULL;
    bool capability_trace_evaluated = capability_trace_script != NULL
        && script_runtime_evaluate_external_typed(
            capability_trace_navigation.page.runtime,
            capability_trace_script, capability_trace_source,
            strlen(capability_trace_source),
            "https://trace.test/probe.js", false,
            &capability_trace_navigation.page.script_result);
    bool capability_trace_advanced = capability_trace_evaluated
        && navigation_advance_runtime(&capability_trace_navigation, 1, 8);
    bool capability_trace_collected = capability_trace_advanced
        && navigation_collect_page_capability_trace(
            &capability_trace_navigation);
    bool capability_trace_has_missing = strstr(
        capability_trace_navigation.last_page_trace,
        "has:global.navigator.tilefinchMissingProbe") != NULL;
    bool capability_trace_has_failure_call = strstr(
        capability_trace_navigation.last_page_trace,
        "call:global.Math.min") != NULL;
    bool capability_trace_has_trusted_types = strstr(
        capability_trace_navigation.last_page_trace,
        "call:trustedTypes.createPolicy") != NULL;
    bool capability_trace_has_late_call = strstr(
        capability_trace_navigation.last_page_trace,
        "call:global.JSON.stringify") != NULL;
    if (!capability_trace_collected || !capability_trace_has_missing
        || !capability_trace_has_trusted_types
        || !capability_trace_has_failure_call || capability_trace_has_late_call
        || strcmp(capability_trace_navigation.page.script_result.summary,
                  "TRACE-SEMANTICS-OK") != 0) {
        fprintf(stderr, "capability trace committed=%d advanced=%d "
                "evaluated=%d collected=%d missing=%d trusted=%d failure=%d late=%d "
                "summary=\"%s\" error=\"%s\" trace=\"%s\"\n",
                capability_trace_committed, capability_trace_advanced,
                capability_trace_evaluated, capability_trace_collected,
                capability_trace_has_missing,
                capability_trace_has_trusted_types,
                capability_trace_has_failure_call, capability_trace_has_late_call,
                capability_trace_navigation.page.script_result.summary,
                capability_trace_navigation.page.script_result.error,
                capability_trace_navigation.last_page_trace);
    }
    CHECK(capability_trace_collected && capability_trace_has_missing
          && capability_trace_has_trusted_types
          && capability_trace_has_failure_call && !capability_trace_has_late_call
          && strcmp(capability_trace_navigation.page.script_result.summary,
                    "TRACE-SEMANTICS-OK") == 0);
    navigation_destroy(&capability_trace_navigation);
    CHECK(budget.current == 0);

    puts("test: reduced motion freezes stylesheet animation without relayouts");
    static const char motion_page[] =
        "<!doctype html><style>@keyframes spin{from{transform:rotate(0deg)}"
        "to{transform:rotate(360deg)}}#spinner{width:16px;height:16px;"
        "animation:spin 1s linear infinite}</style><body>"
        "<div id=spinner></div><script>globalThis.motionReady=true</script>"
        "</body>";
    static NavigationSession motion_navigation;
    CHECK(navigation_init(&motion_navigation, &budget, 2));
    navigation_enable_scripts(&motion_navigation, 4 * MIB, 1000);
    uint64_t motion_generation = navigation_begin(&motion_navigation);
    CHECK(navigation_commit_html(
        &motion_navigation, motion_generation, "https://motion.test/",
        motion_page, strlen(motion_page), 480, NULL, NULL, true)
          && motion_navigation.page.stylesheet.has_motion_keyframes);
    for (size_t frame = 0; frame < 260; frame++) {
        CHECK(navigation_advance_runtime(&motion_navigation, 16, 8));
    }
    CHECK(motion_navigation.incremental_relayouts == 0
          && motion_navigation.performance.full_relayouts == 0
          && motion_navigation.page.script_result.pending_tasks == 0);
    navigation_destroy(&motion_navigation);
    CHECK(budget.current == 0);

    puts("test: sparse scroll CSSOM and bounded smooth scrolling");
    static const char smooth_scroll_page[] =
        "<!doctype html><style>"
        "#shell{display:block;width:120px;height:50px;overflow:auto;"
        "scroll-behavior:smooth;scroll-snap-type:y mandatory;"
        "scroll-padding-top:7px;overscroll-behavior:contain;"
        "scrollbar-width:none}"
        "#target{display:block;height:180px;scroll-snap-align:start;"
        "scroll-margin-top:3px;cursor:pointer}</style><body>"
        "<div id=shell><div id=target>TARGET</div></div><script>"
        "const shell=document.getElementById('shell'),"
        "target=document.getElementById('target'),"
        "s=getComputedStyle(shell),t=getComputedStyle(target);"
        "globalThis.pocSummary=[s.scrollBehavior,s.scrollSnapType,"
        "s.scrollPaddingTop,s.overscrollBehavior,s.scrollbarWidth,"
        "t.scrollSnapAlign,t.scrollMarginTop,t.cursor,"
        "CSS.supports('scroll-snap-type','y mandatory'),"
        "CSS.supports('scroll-padding','4px 8px'),"
        "CSS.supports('cursor','pointer')].join('|');"
        "shell.scrollTo({top:100,behavior:'smooth'});"
        "setTimeout(()=>{globalThis.pocSummary+='|'+shell.scrollTop},240)"
        "</script></body>";
    static NavigationSession smooth_scroll_navigation;
    CHECK(navigation_init(&smooth_scroll_navigation, &budget, 2));
    navigation_enable_scripts(&smooth_scroll_navigation, 4 * MIB, 1000);
    uint64_t smooth_scroll_generation =
        navigation_begin(&smooth_scroll_navigation);
    bool smooth_committed = navigation_commit_html(
        &smooth_scroll_navigation, smooth_scroll_generation,
        "https://scroll.test/", smooth_scroll_page,
        strlen(smooth_scroll_page), 160, NULL, NULL, true);
    if (!smooth_committed) {
        fprintf(stderr, "smooth commit error=%s\n",
                smooth_scroll_navigation.last_error);
    }
    CHECK(smooth_committed);
    for (size_t frame = 0; frame < 20; frame++) {
        CHECK(navigation_advance_runtime(
            &smooth_scroll_navigation, 16, 8));
    }
    CHECK(strcmp(
              smooth_scroll_navigation.page.script_result.summary,
              "smooth|y mandatory|7px|contain|none|start|3px|pointer|"
              "true|true|true|100")
          == 0
          && smooth_scroll_navigation.page.layout.scroll_container_count == 1
          && smooth_scroll_navigation.page.layout.scroll_snap_candidate_count
             == 1);
    navigation_destroy(&smooth_scroll_navigation);
    CHECK(budget.current == 0);

    /* No stylesheet rule mentions a sparse scroll or cursor property: a
       CSSOM write alone must admit them to layout. */
    puts("test: sparse properties written only through CSSOM");
    static const char cssom_sparse_page[] =
        "<!doctype html><style>body{margin:0}</style><body>"
        "<div id=shell style=\"display:block;width:120px;height:50px;"
        "overflow:auto\"><div id=target style=\"display:block;"
        "height:180px\">TARGET</div></div><script>"
        "const shell=document.getElementById('shell'),"
        "target=document.getElementById('target');"
        "shell.style.scrollSnapType='y mandatory';"
        "target.style.scrollSnapAlign='start';"
        "target.style.cursor='pointer';"
        "target.style.userSelect='none';"
        "globalThis.pocSummary=getComputedStyle(shell).scrollSnapType"
        "</script></body>";
    static NavigationSession cssom_sparse_navigation;
    CHECK(navigation_init(&cssom_sparse_navigation, &budget, 2));
    navigation_enable_scripts(&cssom_sparse_navigation, 4 * MIB, 1000);
    uint64_t cssom_sparse_generation =
        navigation_begin(&cssom_sparse_navigation);
    CHECK(navigation_commit_html(
        &cssom_sparse_navigation, cssom_sparse_generation,
        "https://sparse.test/", cssom_sparse_page,
        strlen(cssom_sparse_page), 160, NULL, NULL, true));
    for (size_t frame = 0; frame < 4; frame++) {
        CHECK(navigation_advance_runtime(
            &cssom_sparse_navigation, 16, 8));
    }
    lxb_dom_node_t *cssom_sparse_target = find_id(
        lxb_dom_interface_node(cssom_sparse_navigation.page.document.html),
        "target");
    CHECK(strcmp(cssom_sparse_navigation.page.script_result.summary,
                 "y mandatory") == 0
          && cssom_sparse_navigation.page.layout.scroll_container_count == 1);
    CHECK(layout_cursor_for_node(
              &cssom_sparse_navigation.page.stylesheet,
              cssom_sparse_target) == LAYOUT_CURSOR_POINTER);
    CHECK(cssom_sparse_navigation.page.layout.scroll_snap_candidate_count
          == 1);
    navigation_destroy(&cssom_sparse_navigation);
    CHECK(budget.current == 0);

    /* No stylesheet rule names a modern-resolver property. A parse-time
       CSSOM write (#parse) and style attributes set after load through
       setAttribute (#attr) and cssText (#text) must still reach layout. */
    puts("test: modern properties from scripted style attributes");
    static const char inline_modern_page[] =
        "<!doctype html><style>body{margin:0}</style><body>"
        "<div id=parse>PARSE</div><script>"
        "const parse=document.getElementById('parse');"
        "parse.style.userSelect='none';parse.style.rotate='90deg';"
        "globalThis.pocSummary='';"
        "setTimeout(()=>{"
        "document.getElementById('attr').setAttribute('style',"
        "'display:block;width:40px;height:20px;position:sticky;top:0;"
        "background:#123456;translate:10px 5px;backdrop-filter:blur(4px);"
        "border-start-start-radius:7px');"
        "document.getElementById('text').style.cssText="
        "'display:block;user-select:none;rotate:90deg;text-wrap:balance;"
        "text-size-adjust:50%;font-size:20px';"
        "setTimeout(()=>{const p=getComputedStyle(parse),"
        "t=getComputedStyle(document.getElementById('text'));"
        "globalThis.pocSummary=[p.userSelect,t.userSelect,t.textWrap,"
        "t.textSizeAdjust].join('|')},40)},20)"
        "</script><div id=attr></div><div id=text>TEXT</div></body>";
    static NavigationSession inline_modern_navigation;
    CHECK(navigation_init(&inline_modern_navigation, &budget, 2));
    navigation_enable_scripts(&inline_modern_navigation, 4 * MIB, 1000);
    uint64_t inline_modern_generation =
        navigation_begin(&inline_modern_navigation);
    CHECK(navigation_commit_html(
        &inline_modern_navigation, inline_modern_generation,
        "https://modern.test/", inline_modern_page,
        strlen(inline_modern_page), 160, NULL, NULL, true));
    for (size_t frame = 0; frame < 12; frame++) {
        CHECK(navigation_advance_runtime(
            &inline_modern_navigation, 16, 8));
    }
    const LayoutDocument *inline_modern_layout =
        &inline_modern_navigation.page.layout;
    const DrawCommand *inline_modern_fill = NULL;
    const DrawCommand *inline_modern_parse = NULL;
    const DrawCommand *inline_modern_text = NULL;
    for (size_t i = 0; i < inline_modern_layout->count; i++) {
        const DrawCommand *command = &inline_modern_layout->commands[i];
        if (command->type == DRAW_FILL_RECT && command->color == 0x123456)
            inline_modern_fill = command;
        if (command->type == DRAW_TEXT && command->text_length == 5
            && memcmp(command->text, "PARSE", 5) == 0)
            inline_modern_parse = command;
        if (command->type == DRAW_TEXT && command->text_length == 4
            && memcmp(command->text, "TEXT", 4) == 0)
            inline_modern_text = command;
    }
    CHECK(strcmp(inline_modern_navigation.page.script_result.summary,
                 "none|none|balance|50%") == 0);
    CHECK(inline_modern_parse != NULL
          && draw_command_rotation_quadrants(inline_modern_parse) == 1u);
    CHECK(inline_modern_fill != NULL && inline_modern_fill->x == 10
          && draw_command_backdrop_blur(inline_modern_fill) == 3u
          && style_border_radius_corner(inline_modern_fill->radius, 0)
             == 7);
    CHECK(inline_modern_text != NULL
          && draw_command_rotation_quadrants(inline_modern_text) == 1u
          && inline_modern_text->font_size == 10);
    navigation_destroy(&inline_modern_navigation);
    CHECK(budget.current == 0);

    /* `name in element.style` answers the CSS properties Tilefinch
       supports, camelCase and dashed, and vendor-prefixed names only where
       supported: jQuery's and Modernizr's prefix detection probe the style
       object with `in`. (A navigation, not a bare script run, so the
       stylesheet engine that answers CSS.supports is bound.) */
    puts("test: 'name in element.style' answers supported properties");
    static const char style_in_page[] =
        "<!doctype html><body><script>"
        "const failures=[],expect=(name,ok)=>{if(!ok)failures.push(name)};"
        "const t=(name,f)=>{try{expect(name,f())}catch(e){failures.push(name+':'+e)}};"
        "const live=document.createElement('div').style;"
        "const detached=document.implementation.createHTMLDocument('d')"
        ".createElement('div').style;"
        "for(const [label,s] of [['live',live],['detached',detached]]){"
        "t(label+' supported',()=>['height','backgroundColor',"
        "'background-color','cssFloat','float','display','marginTop',"
        "'transform','opacity'].every(k=>k in s));"
        "t(label+' unsupported',()=>!['fooBar','foo-bar','MozTransform',"
        "'msTransform','--custom','Height'].some(k=>k in s));"
        "t(label+' own members',()=>['cssText','length','setProperty',"
        "'getPropertyValue','removeProperty'].every(k=>k in s));"
        "t(label+' vendor matches CSS.supports',()=>['webkitTransform',"
        "'WebkitTransform','webkitUserSelect','webkitLineClamp'].every(k=>"
        "(k in s)===CSS.supports('-webkit'+k.replace(/^[wW]ebkit/,'')"
        ".replace(/[A-Z]/g,c=>'-'+c.toLowerCase()),'revert-rule'))"
        "&&'webkitTransform' in s===CSS.supports('-webkit-transform',"
        "'revert-rule'));}"
        "live.cssText='color:red';"
        "t('indices',()=>('0' in live)&&!('1' in live));"
        "globalThis.pocSummary=failures.length?'FAIL '+failures.join(' | ')"
        ":'STYLE-IN-OK';"
        "</script></body>";
    static NavigationSession style_in_navigation;
    CHECK(navigation_init(&style_in_navigation, &budget, 2));
    navigation_enable_scripts(&style_in_navigation, 4 * MIB, 1000);
    uint64_t style_in_generation = navigation_begin(&style_in_navigation);
    CHECK(navigation_commit_html(
        &style_in_navigation, style_in_generation, "https://style.test/",
        style_in_page, strlen(style_in_page), 160, NULL, NULL, true));
    if (strcmp(style_in_navigation.page.script_result.summary,
               "STYLE-IN-OK") != 0)
        fprintf(stderr, "style in: summary=%s error=%s\n",
                style_in_navigation.page.script_result.summary,
                style_in_navigation.page.script_result.error);
    CHECK(strcmp(style_in_navigation.page.script_result.summary,
                 "STYLE-IN-OK") == 0);
    navigation_destroy(&style_in_navigation);
    CHECK(budget.current == 0);

    /* Shadow composition as far as Tilefinch's light-tree layout goes: a
       host's light child renders only through a slot that renders, so
       content assigned to a `hidden` slot, or to no slot, has no box, and
       opening the slot later shows it. MDN's Lit dropdown and icon-only
       buttons rely on this. Media queries also evaluate calc() lengths
       (MDN hides its sidebar with `width < calc(...)`). */
    puts("test: shadow slots gate light content; media calc() lengths");
    static const char shadow_slot_page[] =
        "<!doctype html><style>#wide{display:block}"
        "@media (width < calc(1rem * 2 + (15rem + 2rem) * 2 + 31rem))"
        "{#wide{display:none}}</style><body>"
        "<x-drop id=d><button slot=button>OPENER</button>"
        "<div slot=dropdown>MENUITEM</div></x-drop>"
        "<x-label id=l>LABELTEXT</x-label>"
        "<x-none id=n><p>UNASSIGNED</p></x-none>"
        "<x-show id=s><p>ASSIGNED</p></x-show>"
        "<div id=wide>WIDEONLY</div><p>PLAINTEXT</p><script>"
        "const d=document.getElementById('d').attachShadow({mode:'open'});"
        "d.innerHTML='<slot name=button></slot><slot name=dropdown hidden>"
        "</slot>';"
        "document.getElementById('l').attachShadow({mode:'open'}).innerHTML="
        "'<b>ICON</b><span hidden><slot></slot></span>';"
        "document.getElementById('n').attachShadow({mode:'open'}).innerHTML="
        "'<i>SHADOWN</i>';"
        "document.getElementById('s').attachShadow({mode:'open'}).innerHTML="
        "'<slot></slot>';"
        "const slot=d.querySelector('slot[name=dropdown]');"
        "globalThis.pocSummary=slot.assignedElements().map(e=>e.textContent)"
        ".join()+':'+Array.isArray(slot.assignedNodes());"
        "setTimeout(()=>{slot.hidden=false;globalThis.pocSummary+='|open'},20)"
        "</script></body>";
    static NavigationSession shadow_slot_navigation;
    CHECK(navigation_init(&shadow_slot_navigation, &budget, 2));
    navigation_enable_scripts(&shadow_slot_navigation, 4 * MIB, 1000);
    uint64_t shadow_slot_generation = navigation_begin(&shadow_slot_navigation);
    CHECK(navigation_commit_html(
        &shadow_slot_navigation, shadow_slot_generation,
        "https://shadow.test/", shadow_slot_page, strlen(shadow_slot_page),
        480, NULL, NULL, true));
    const LayoutDocument *shadow_layout = &shadow_slot_navigation.page.layout;
    bool shadow_initial = strcmp(
            shadow_slot_navigation.page.script_result.summary,
            "MENUITEM:true") == 0
        && command_x(shadow_layout, "OPENER") >= 0
        && command_x(shadow_layout, "MENUITEM") < 0
        && command_x(shadow_layout, "ICON") >= 0
        && command_x(shadow_layout, "LABELTEXT") < 0
        && command_x(shadow_layout, "UNASSIGNED") < 0
        && command_x(shadow_layout, "SHADOWN") >= 0
        && command_x(shadow_layout, "ASSIGNED") >= 0
        && command_x(shadow_layout, "WIDEONLY") < 0
        && command_x(shadow_layout, "PLAINTEXT") >= 0;
    if (!shadow_initial)
        fprintf(stderr,
                "shadow slots: summary=%s opener=%d menu=%d icon=%d "
                "label=%d unassigned=%d shadow=%d assigned=%d wide=%d\n",
                shadow_slot_navigation.page.script_result.summary,
                command_x(shadow_layout, "OPENER"),
                command_x(shadow_layout, "MENUITEM"),
                command_x(shadow_layout, "ICON"),
                command_x(shadow_layout, "LABELTEXT"),
                command_x(shadow_layout, "UNASSIGNED"),
                command_x(shadow_layout, "SHADOWN"),
                command_x(shadow_layout, "ASSIGNED"),
                command_x(shadow_layout, "WIDEONLY"));
    CHECK(shadow_initial);
    for (size_t frame = 0; frame < 6; frame++)
        CHECK(navigation_advance_runtime(&shadow_slot_navigation, 16, 8));
    shadow_layout = &shadow_slot_navigation.page.layout;
    CHECK(strcmp(shadow_slot_navigation.page.script_result.summary,
                 "MENUITEM:true|open") == 0
          && command_x(shadow_layout, "MENUITEM") >= 0
          && command_x(shadow_layout, "LABELTEXT") < 0);
    navigation_destroy(&shadow_slot_navigation);
    CHECK(budget.current == 0);

    /* Shadow encapsulation of styles (CSS Scoping 3): a shadow tree's own
       <style> applies inside that tree only; :host and :host(<compound>)
       reach the host and ::slotted(<compound>) its assigned light children,
       below the outer tree's own normal declarations (Cascade 5, 6.1).
       The same holds for a constructed sheet a shadow root adopts. A
       document sheet's :host never matches. MDN's Lit components declare
       `:host{display:contents}` and generic `a`/`button` resets this way. */
    puts("test: shadow styles are scoped; :host and ::slotted match");
    /* getComputedStyle of an unslotted light child reports its cascaded
       display, not the display:none layout resolves it to. */
    static const char shadow_style_page[] =
        "<!doctype html><style>p{color:#000000}:host{color:#ff00ff}</style>"
        "<body><x-card id=a class=wide><p slot=s>LIGHTP</p>"
        "<p id=unslotted>UNSLOTTED</p></x-card><p class=out>OUTSIDE</p>"
        "<x-tag id=t></x-tag><span id=probe>PROBE</span><script>"
        "const r=document.getElementById('a').attachShadow({mode:'open'});"
        "r.innerHTML='<style>:host{display:block;padding-left:40px}"
        ":host(.wide){padding-left:60px}p{color:#ff0000}"
        "::slotted(p){color:#00ff00;margin-left:20px}"
        ".out,span{color:#0000ff}</style>"
        "<p>INSIDE</p><slot name=s></slot>';"
        "const t=document.getElementById('t').attachShadow({mode:'open'});"
        "const sheet=new CSSStyleSheet();"
        "sheet.replaceSync(':host{display:block;padding-left:30px}"
        "b{color:#00aaaa}');t.adoptedStyleSheets=[sheet];"
        "t.innerHTML='<b>ADOPTED</b>';"
        "globalThis.pocSummary=getComputedStyle(document.getElementById("
        "'probe')).color+'|'+getComputedStyle(document.getElementById("
        "'unslotted')).display;"
        "</script></body>";
    static NavigationSession shadow_style_navigation;
    CHECK(navigation_init(&shadow_style_navigation, &budget, 2));
    navigation_enable_scripts(&shadow_style_navigation, 4 * MIB, 1000);
    uint64_t shadow_style_generation =
        navigation_begin(&shadow_style_navigation);
    CHECK(navigation_commit_html(
        &shadow_style_navigation, shadow_style_generation,
        "https://shadow-style.test/", shadow_style_page,
        strlen(shadow_style_page), 480, NULL, NULL, true));
    for (size_t frame = 0; frame < 4; frame++)
        CHECK(navigation_advance_runtime(&shadow_style_navigation, 16, 8));
    const LayoutDocument *style_layout =
        &shadow_style_navigation.page.layout;
    const DrawCommand *inside = text_command(style_layout, "INSIDE");
    const DrawCommand *light = text_command(style_layout, "LIGHTP");
    const DrawCommand *outside = text_command(style_layout, "OUTSIDE");
    const DrawCommand *adopted = text_command(style_layout, "ADOPTED");
    const DrawCommand *probe = text_command(style_layout, "PROBE");
    bool shadow_styles_ok = inside != NULL && light != NULL
        && outside != NULL && adopted != NULL && probe != NULL
        && inside->color == 0xff0000u && inside->x == 8 + 60
        /* The document's own p rule outranks ::slotted() (an inner
           context); its unopposed margin still applies. */
        && light->color == 0x000000u && light->x == 8 + 60 + 20
        && outside->color == 0x000000u && outside->x == 8
        && probe->color == 0x000000u
        && adopted->color == 0x00aaaau && adopted->x == 8 + 30
        && command_x(style_layout, "UNSLOTTED") < 0
        /* Unslotted: no box, but its cascaded display is reported. */
        && strcmp(shadow_style_navigation.page.script_result.summary,
                  "rgb(0, 0, 0)|block") == 0;
    if (!shadow_styles_ok)
        fprintf(stderr,
                "shadow styles: inside=%06x/%d light=%06x/%d "
                "outside=%06x/%d adopted=%06x/%d probe=%06x summary=%s\n",
                inside ? (unsigned) inside->color : 0u,
                inside ? inside->x : -1,
                light ? (unsigned) light->color : 0u, light ? light->x : -1,
                outside ? (unsigned) outside->color : 0u,
                outside ? outside->x : -1,
                adopted ? (unsigned) adopted->color : 0u,
                adopted ? adopted->x : -1,
                probe ? (unsigned) probe->color : 0u,
                shadow_style_navigation.page.script_result.summary);
    CHECK(shadow_styles_ok);
    navigation_destroy(&shadow_style_navigation);
    CHECK(budget.current == 0);

    /* Cascade contexts (CSS Cascade 5, 6.1): a normal declaration of the
       host's own tree beats its shadow tree's :host rule whatever their
       specificity, custom properties included (the Internet Archive sets
       --search-bar-width on a component whose :host rule defaults it to
       auto); an important :host declaration beats an important outer one. */
    puts("test: outer rules beat :host; important :host wins");
    static const char host_context_page[] =
        "<!doctype html><style>body{margin:0}"
        "x-a{color:#00aa00;padding-left:20px;--w:50px}"
        "x-a.imp{color:#0000aa !important}</style><body>"
        "<x-a id=n></x-a><x-a id=i class=imp></x-a><script>"
        "const s=new CSSStyleSheet();"
        "s.replaceSync(':host{display:block;color:#ff0000;padding-left:90px;"
        "--w:300px}:host(.imp){color:#aa00aa !important}"
        "#box{width:var(--w);height:4px;background:#000}');"
        "for(const id of ['n','i']){"
        "const r=document.getElementById(id).attachShadow({mode:'open'});"
        "r.adoptedStyleSheets=[s];"
        "r.innerHTML=(id==='n'?'NORMALHOST':'IMPHOST')+'<div id=box></div>';}"
        "setTimeout(()=>{globalThis.pocSummary=[...document.querySelectorAll("
        "'x-a')].map(h=>getComputedStyle(h).color+'/'"
        "+getComputedStyle(h).getPropertyValue('--w').trim()).join('|')});"
        "</script></body>";
    static NavigationSession host_context_navigation;
    CHECK(navigation_init(&host_context_navigation, &budget, 2));
    navigation_enable_scripts(&host_context_navigation, 4 * MIB, 1000);
    uint64_t host_context_generation =
        navigation_begin(&host_context_navigation);
    CHECK(navigation_commit_html(
        &host_context_navigation, host_context_generation,
        "https://host-context.test/", host_context_page,
        strlen(host_context_page), 480, NULL, NULL, true));
    for (size_t frame = 0; frame < 4; frame++)
        CHECK(navigation_advance_runtime(&host_context_navigation, 16, 8));
    const LayoutDocument *host_context_layout =
        &host_context_navigation.page.layout;
    const DrawCommand *normal_host =
        text_command(host_context_layout, "NORMALHOST");
    const DrawCommand *important_host =
        text_command(host_context_layout, "IMPHOST");
    bool host_context_ok = normal_host != NULL && important_host != NULL
        && normal_host->color == 0x00aa00u && normal_host->x == 20
        && important_host->color == 0xaa00aau && important_host->x == 20
        && strcmp(host_context_navigation.page.script_result.summary,
                  "rgb(0, 170, 0)/50px|rgb(170, 0, 170)/50px") == 0;
    if (!host_context_ok)
        fprintf(stderr, "host context: normal=%06x/%d important=%06x/%d "
                "summary=%s\n",
                normal_host ? (unsigned) normal_host->color : 0u,
                normal_host ? normal_host->x : -1,
                important_host ? (unsigned) important_host->color : 0u,
                important_host ? important_host->x : -1,
                host_context_navigation.page.script_result.summary);
    CHECK(host_context_ok);
    navigation_destroy(&host_context_navigation);
    CHECK(budget.current == 0);

    /* Lit sites adopt one constructed sheet per component class (the
       Internet Archive's search page: 54). Every one is a style source;
       the source table used to decline those past 48, so later
       components rendered unstyled. */
    puts("test: a page adopting 60 constructed sheets styles them all");
    static const char many_sheets_page[] =
        "<!doctype html><style>body{margin:0}</style>"
        "<style>p{margin:0}</style><body><div id=hosts></div><script>"
        "const hosts=document.getElementById('hosts');"
        "for(let i=0;i<60;i++){"
        "const s=new CSSStyleSheet();"
        "s.replaceSync(':host{display:block} b{color:#0000'+"
        "(i+16).toString(16)+'}');"
        "const h=document.createElement('x-h'+i);hosts.appendChild(h);"
        "const r=h.attachShadow({mode:'open'});r.adoptedStyleSheets=[s];"
        "r.innerHTML='<b>SHEET'+i+'</b>';}"
        "globalThis.pocSummary='SHEETS';"
        "</script></body>";
    static NavigationSession many_sheets_navigation;
    CHECK(navigation_init(&many_sheets_navigation, &budget, 2));
    navigation_enable_scripts(&many_sheets_navigation, 4 * MIB, 1000);
    uint64_t many_sheets_generation =
        navigation_begin(&many_sheets_navigation);
    CHECK(navigation_commit_html(
        &many_sheets_navigation, many_sheets_generation,
        "https://many-sheets.test/", many_sheets_page,
        strlen(many_sheets_page), 480, NULL, NULL, true));
    for (size_t frame = 0; frame < 4; frame++)
        CHECK(navigation_advance_runtime(&many_sheets_navigation, 16, 8));
    const DrawCommand *first_sheet = text_command(
        &many_sheets_navigation.page.layout, "SHEET0");
    const DrawCommand *last_sheet = text_command(
        &many_sheets_navigation.page.layout, "SHEET59");
    if (first_sheet == NULL || last_sheet == NULL
        || first_sheet->color != 0x000010u || last_sheet->color != 0x00004bu)
        fprintf(stderr, "many sheets: first=%06x last=%06x\n",
                first_sheet ? (unsigned) first_sheet->color : 0u,
                last_sheet ? (unsigned) last_sheet->color : 0u);
    CHECK(first_sheet != NULL && last_sheet != NULL
          && first_sheet->color == 0x000010u
          && last_sheet->color == 0x00004bu);
    navigation_destroy(&many_sheets_navigation);
    CHECK(budget.current == 0);

    /* Component libraries deep-clone their template fragments for every
       instance. A clone without a <template> inside it needs no JS walk;
       the walk wrapped every node of both trees, and connected wrappers
       keep their handles, so a long list exhausted the handle table. */
    puts("test: deep clones of template-free fragments keep few handles");
    static const char clone_handles_page[] =
        "<!doctype html><body><div id=list></div><script>"
        "const t=document.createElement('div');"
        "t.innerHTML='<p><b>x</b><i>y</i></p><span>z</span><em>w</em>';"
        "const list=document.getElementById('list');let made=0;"
        "try{for(let i=0;i<1800;i++){list.appendChild(t.cloneNode(true));"
        "made++;}}catch(e){}"
        "globalThis.pocSummary='CLONES '+made;"
        "</script></body>";
    static NavigationSession clone_handles_navigation;
    CHECK(navigation_init(&clone_handles_navigation, &budget, 2));
    /* This counts handles, so the script gets far longer than it needs: under
       sanitizers on a busy machine 1800 clones can outlast a second. */
    navigation_enable_scripts(&clone_handles_navigation, 6 * MIB, 20000);
    uint64_t clone_handles_generation =
        navigation_begin(&clone_handles_navigation);
    CHECK(navigation_commit_html(
        &clone_handles_navigation, clone_handles_generation,
        "https://clone-handles.test/", clone_handles_page,
        strlen(clone_handles_page), 480, NULL, NULL, true));
    for (size_t frame = 0; frame < 4; frame++)
        CHECK(navigation_advance_runtime(&clone_handles_navigation, 16, 8));
    if (strcmp(clone_handles_navigation.page.script_result.summary,
               "CLONES 1800") != 0)
        fprintf(stderr, "clone handles: %s\n",
                clone_handles_navigation.page.script_result.summary);
    CHECK(strcmp(clone_handles_navigation.page.script_result.summary,
                 "CLONES 1800") == 0);
    navigation_destroy(&clone_handles_navigation);
    CHECK(budget.current == 0);

    /* Flat-tree composition: a slotted light child lays out where its slot
       is in the shadow tree, between the tree's own content, in block,
       flex and inline formatting alike; a slot shows its fallback only
       when nothing is assigned to it. */
    puts("test: slotted content lays out at the slot's position");
    static const char flat_tree_page[] =
        "<!doctype html><style>body{margin:0}p{margin:0}</style><body>"
        "<x-block id=b><p>LIGHTB</p></x-block>"
        "<x-flex id=f style='display:flex'><span>FLEXB</span></x-flex>"
        "<p><x-inline id=i><b>INB</b></x-inline></p>"
        "<x-fall id=e></x-fall><script>"
        "document.getElementById('b').attachShadow({mode:'open'}).innerHTML="
        "'<p>BEFORE</p><slot></slot><p>AFTER</p>';"
        "document.getElementById('f').attachShadow({mode:'open'}).innerHTML="
        "'<span>FLEXA</span><slot></slot><span>FLEXC</span>';"
        "document.getElementById('i').attachShadow({mode:'open'}).innerHTML="
        "'<i>INA </i><slot></slot><i> INC</i>';"
        "document.getElementById('e').attachShadow({mode:'open'}).innerHTML="
        "'<slot>FALLBACK</slot>';"
        "globalThis.pocSummary='FLAT-OK';"
        "</script></body>";
    static NavigationSession flat_tree_navigation;
    CHECK(navigation_init(&flat_tree_navigation, &budget, 2));
    navigation_enable_scripts(&flat_tree_navigation, 4 * MIB, 1000);
    uint64_t flat_tree_generation = navigation_begin(&flat_tree_navigation);
    CHECK(navigation_commit_html(
        &flat_tree_navigation, flat_tree_generation,
        "https://flat-tree.test/", flat_tree_page, strlen(flat_tree_page),
        480, NULL, NULL, true));
    for (size_t frame = 0; frame < 4; frame++)
        CHECK(navigation_advance_runtime(&flat_tree_navigation, 16, 8));
    const LayoutDocument *flat_layout = &flat_tree_navigation.page.layout;
    const DrawCommand *before = text_command(flat_layout, "BEFORE");
    const DrawCommand *lightb = text_command(flat_layout, "LIGHTB");
    const DrawCommand *after = text_command(flat_layout, "AFTER");
    int flex_a = command_x(flat_layout, "FLEXA");
    int flex_b = command_x(flat_layout, "FLEXB");
    int flex_c = command_x(flat_layout, "FLEXC");
    int in_a = command_x(flat_layout, "INA");
    int in_b = command_x(flat_layout, "INB");
    int in_c = command_x(flat_layout, "INC");
    bool flat_ok = before != NULL && lightb != NULL && after != NULL
        && before->y < lightb->y && lightb->y < after->y
        && flex_a >= 0 && flex_a < flex_b && flex_b < flex_c
        && in_a >= 0 && in_a < in_b && in_b < in_c
        && command_x(flat_layout, "FALLBACK") >= 0;
    if (!flat_ok)
        fprintf(stderr,
                "flat tree: y=%d/%d/%d flex=%d/%d/%d inline=%d/%d/%d "
                "fallback=%d summary=%s\n",
                before ? before->y : -1, lightb ? lightb->y : -1,
                after ? after->y : -1, flex_a, flex_b, flex_c, in_a, in_b,
                in_c, command_x(flat_layout, "FALLBACK"),
                flat_tree_navigation.page.script_result.summary);
    CHECK(flat_ok);
    navigation_destroy(&flat_tree_navigation);
    CHECK(budget.current == 0);

    puts("test: attribute replacement releases superseded native text");
    size_t attribute_text_baseline = budget.current;
    PocDocument attribute_text_document = {0};
    static const char attribute_text_page[] =
        "<!doctype html><div id=target data-state=original></div>";
    CHECK(document_parse(&attribute_text_document, &budget, attribute_text_page,
                         sizeof(attribute_text_page) - 1u, 17));
    lxb_dom_node_t *attribute_text_target = find_id(
        lxb_dom_interface_node(attribute_text_document.html), "target");
    CHECK(attribute_text_target != NULL);
    lxb_dom_element_t *attribute_text_element =
        lxb_dom_interface_element(attribute_text_target);
    lxb_dom_document_t *attribute_text_owner = attribute_text_target->owner_document;
    CHECK(attribute_text_owner->attr_mutation->change != NULL);
    size_t attribute_text_refs = attribute_text_owner->text->ref_count;
    uint64_t attribute_text_generation = document_style_generation();
    for (size_t i = 0; i < 2048u; i++) {
        const char *value = i % 2u == 0 ? "changed" : "original";
        CHECK(lxb_dom_element_set_attribute(attribute_text_element,
            (const lxb_char_t *) "data-state", 10,
            (const lxb_char_t *) value, strlen(value)) != NULL);
    }
    CHECK(document_style_generation() != attribute_text_generation);
    printf("attribute native text refs=%zu->%zu\n", attribute_text_refs,
           attribute_text_owner->text->ref_count);
    CHECK(attribute_text_owner->text->ref_count == attribute_text_refs);
    /* A large replacement needs a fresh pool chunk. A refusal must leave
       both the linked attribute identity and its old value intact. */
    char refused_attribute_text[65536];
    memset(refused_attribute_text, 'x', sizeof(refused_attribute_text));
    lxb_dom_attr_t *attribute_text_attr = lxb_dom_element_attr_by_name(
        attribute_text_element, (const lxb_char_t *) "data-state", 10);
    budget_inject_failure_after(&budget, 0);
    lxb_dom_attr_t *attribute_text_refused = lxb_dom_element_set_attribute(
        attribute_text_element, (const lxb_char_t *) "data-state", 10,
        (const lxb_char_t *) refused_attribute_text, sizeof(refused_attribute_text));
    budget_clear_failure_injection(&budget);
    CHECK(attribute_text_refused == NULL);
    CHECK(lxb_dom_element_attr_by_name(attribute_text_element,
        (const lxb_char_t *) "data-state", 10) == attribute_text_attr);
    size_t attribute_text_length = 0;
    const lxb_char_t *attribute_text_value = lxb_dom_element_get_attribute(
        attribute_text_element, (const lxb_char_t *) "data-state", 10,
        &attribute_text_length);
    CHECK(attribute_text_value != NULL && attribute_text_length == 8u
          && memcmp(attribute_text_value, "original", 8u) == 0
          && attribute_text_owner->text->ref_count == attribute_text_refs);
    const lxb_dom_document_attr_mutation_cb_t *attribute_text_callbacks =
        attribute_text_owner->attr_mutation;
    lxb_dom_document_attr_mutation_cb_t attribute_text_custom_callbacks =
        *attribute_text_callbacks;
    attribute_text_custom_callbacks.change = test_attribute_value_change;
    TestAttributeValueLifetime attribute_text_probe = {
        .attribute = attribute_text_attr, .valid = true
    };
    test_attribute_value_lifetime = &attribute_text_probe;
    attribute_text_owner->attr_mutation = &attribute_text_custom_callbacks;
    CHECK(lxb_dom_attr_set_value(attribute_text_attr,
        (const lxb_char_t *) "outer", 5) == LXB_STATUS_OK);
    CHECK(attribute_text_probe.calls == 2u && attribute_text_probe.valid
          && attribute_text_attr->value->length == 5u
          && memcmp(attribute_text_attr->value->data, "inner", 5u) == 0
          && attribute_text_owner->text->ref_count == attribute_text_refs);
    attribute_text_probe.fail = true;
    CHECK(lxb_dom_attr_set_value(attribute_text_attr,
        (const lxb_char_t *) "failed", 6) == LXB_STATUS_ERROR);
    CHECK(attribute_text_probe.calls == 3u
          && attribute_text_owner->text->ref_count == attribute_text_refs);
    attribute_text_owner->attr_mutation = attribute_text_callbacks;
    test_attribute_value_lifetime = NULL;
    document_destroy(&attribute_text_document);
    CHECK(budget.current == attribute_text_baseline);

    puts("test: fragment clones retain their complete native interface");
    size_t fragment_clone_baseline = budget.current;
    static const char fragment_clone_page[] =
        "<!doctype html><body><template id=source><p>Clone text</p></template>";
    PocDocument fragment_clone_document = {0};
    CHECK(document_parse(&fragment_clone_document, &budget,
                         fragment_clone_page, sizeof(fragment_clone_page) - 1u,
                         17));
    lxb_dom_node_t *fragment_template = find_id(
        lxb_dom_interface_node(fragment_clone_document.html), "source");
    CHECK(fragment_template != NULL);
    lxb_dom_document_fragment_t *fragment_source =
        lxb_html_interface_template(fragment_template)->content;
    CHECK(fragment_source != NULL && fragment_source->host != NULL);
    for (unsigned deep = 0; deep < 2u; deep++) {
        lxb_dom_node_t *fragment_clone = lxb_dom_node_clone(
            lxb_dom_interface_node(fragment_source), deep != 0);
        CHECK(fragment_clone != NULL
              && fragment_clone->type == LXB_DOM_NODE_TYPE_DOCUMENT_FRAGMENT);
        /* Check storage before reading the derived interface. A generic
           Node allocation cannot represent a DocumentFragment's host. */
        CHECK(lexbor_mraw_data_size(fragment_clone)
              >= sizeof(lxb_dom_document_fragment_t));
        CHECK(lxb_dom_interface_document_fragment(fragment_clone)->host == NULL
              && fragment_clone->parent == NULL
              && fragment_clone->owner_document
                     == fragment_source->node.owner_document);
        CHECK((fragment_clone->first_child != NULL) == (deep != 0));
        if (deep != 0) {
            CHECK(fragment_clone->first_child != fragment_source->node.first_child
                  && fragment_clone->first_child->parent == fragment_clone);
            size_t cloned_text_length = 0;
            const char *cloned_text = document_text_data(
                fragment_clone->first_child->first_child, &cloned_text_length);
            CHECK(cloned_text != NULL && cloned_text_length == 10u
                  && memcmp(cloned_text, "Clone text", 10u) == 0);
        }
        lxb_dom_node_destroy_deep(fragment_clone);
    }
    document_destroy(&fragment_clone_document);
    CHECK(budget.current == fragment_clone_baseline);

    puts("test: style/layout");
    CHECK(stylesheet_build(&sheet, &budget, &document, 480));
    CHECK(sheet.count >= 3);
    static const char user_css[] = "body{padding:7px}.box{color:#112233}";
    CHECK(stylesheet_add_css(&sheet, user_css, strlen(user_css)));
    CHECK(sheet.count >= 5);
    LayoutDocument layout;
    CHECK(layout_build(&layout, &budget, &document, &sheet, NULL, NULL, 480));
    CHECK(layout.count > 5 && layout.height >= 272);
    CHECK(layout.link_count >= 3);
    CHECK(layout_link_at(&layout, layout.links[0].x, layout.links[0].y) != NULL);

    ScriptResult scripts;
    puts("test: JavaScript");
    bool scripts_ok = scripts_run_document(&document, &budget, 4 * MIB,
                                           1000, &scripts);
    if (!scripts_ok) fprintf(stderr, "JavaScript runtime failed: %s\n",
                             scripts.error);
    CHECK(scripts_ok);
    CHECK(scripts.success && scripts.scripts_evaluated == 1);
    CHECK(scripts.dom_content_loaded_dispatched);
    CHECK(strstr(scripts.summary, "Test:2-4-6:") != NULL);

    puts("test: handle rebinding is not reachable from page script");
    size_t rebind_gate_baseline = budget.current;
    static const char rebind_gate_page[] =
        "<!doctype html><body><p id=first>one</p><p id=second>two</p></body>";
    PocDocument rebind_gate_document = {0};
    ScriptResult rebind_gate_result = {0};
    ScriptRuntimeOptions rebind_gate_options = {0};
    CHECK(document_parse(&rebind_gate_document, &budget, rebind_gate_page,
                         strlen(rebind_gate_page), 31)
          && viewport_context_init(
                 &rebind_gate_options.viewport, 480, 272, 480, 272));
    ScriptRuntime *rebind_gate_runtime = script_runtime_create_configured(
        &rebind_gate_document, &budget, 4 * MIB, 1000,
        "https://example.test/rebind", &rebind_gate_options,
        &rebind_gate_result);
    /* A wrapper's handle is fixed for its life: __handle is a read-only,
       non-configurable data property, and no wrapper carries a way to
       repoint it at another node. */
    static const char rebind_gate_source[] =
        "(()=>{const first=document.getElementById('first'),"
        "second=document.getElementById('second'),"
        "before=first.__handle;"
        "let threw=false;"
        "try{'use strict';first.__handle=second.__handle;}"
        "catch(error){threw=error instanceof TypeError;}"
        "const descriptor=Object.getOwnPropertyDescriptor("
        "first,'__handle');"
        "globalThis.pocSummary=first.__handle===before"
        "&&first.textContent==='one'"
        "&&descriptor&&descriptor.writable===false"
        "&&descriptor.configurable===false"
        "&&!('__tilefinchRebindHandle' in first)"
        "?'REBIND-GATED':'REBIND-FAILED:'+threw+','"
        "+(first.__handle===before)+','+first.textContent;})()";
    CHECK(rebind_gate_runtime != NULL && rebind_gate_result.success
          && script_runtime_evaluate_diagnostic(
                 rebind_gate_runtime, rebind_gate_source,
                 "<rebind-gate-probe>", &rebind_gate_result)
          && strcmp(rebind_gate_result.summary, "REBIND-GATED") == 0);
    script_runtime_destroy(rebind_gate_runtime);
    document_destroy(&rebind_gate_document);
    CHECK(budget.current == rebind_gate_baseline);

    puts("test: cyclic detached ancestry cannot hang an ancestor walk");
    size_t ancestor_cycle_baseline = budget.current;
    static const char ancestor_cycle_page[] =
        "<!doctype html><body><p id=host>text</p></body>";
    PocDocument ancestor_cycle_document = {0};
    ScriptResult ancestor_cycle_result = {0};
    ScriptRuntimeOptions ancestor_cycle_options = {0};
    CHECK(document_parse(&ancestor_cycle_document, &budget,
                         ancestor_cycle_page, strlen(ancestor_cycle_page), 29)
          && viewport_context_init(
                 &ancestor_cycle_options.viewport, 480, 272, 480, 272));
    ScriptRuntime *ancestor_cycle_runtime = script_runtime_create_configured(
        &ancestor_cycle_document, &budget, 4 * MIB, 1000,
        "https://example.test/cycle", &ancestor_cycle_options,
        &ancestor_cycle_result);
    /* __tilefinchDetachedParent is a writable property on the wrapper and both
       parentNode and parentElement return it verbatim, so two assignments
       make each node its own ancestor.  Every ancestor walk must terminate
       on that shape; an unbounded one spins until the watchdog fires. */
    static const char ancestor_cycle_source[] =
        "(()=>{const a=document.createElement('div'),"
        "b=document.createElement('div');"
        "a.__tilefinchDetachedParent=b;b.__tilefinchDetachedParent=a;"
        "const checks=[a.parentNode===b,b.parentNode===a,"
        "document.body.contains(a)===false,"
        "document.body.contains(b)===false,"
        "a.closest('#absent')===null,"
        "a.isContentEditable===false,"
        "a.getRootNode()!=null];"
        "globalThis.pocSummary=checks.every(Boolean)"
        "?'CYCLE-BOUNDED':'CYCLE-FAILED:'+checks.join(',');})()";
    CHECK(ancestor_cycle_runtime != NULL && ancestor_cycle_result.success
          && script_runtime_evaluate_diagnostic(
                 ancestor_cycle_runtime, ancestor_cycle_source,
                 "<ancestor-cycle-probe>", &ancestor_cycle_result)
          && strcmp(ancestor_cycle_result.summary, "CYCLE-BOUNDED") == 0);
    script_runtime_destroy(ancestor_cycle_runtime);
    document_destroy(&ancestor_cycle_document);
    CHECK(budget.current == ancestor_cycle_baseline);

    puts("test: native closest keeps parentElement semantics");
    size_t closest_baseline = budget.current;
    static const char closest_page[] =
        "<!doctype html><body><section id=sec class=s><div id=mid class=m>"
        "<p id=leaf class=l>t</p></div></section></body>";
    PocDocument closest_document = {0};
    ScriptResult closest_result = {0};
    ScriptRuntimeOptions closest_options = {0};
    CHECK(document_parse(&closest_document, &budget, closest_page,
                         strlen(closest_page), 31)
          && viewport_context_init(
                 &closest_options.viewport, 480, 272, 480, 272));
    ScriptRuntime *closest_runtime = script_runtime_create_configured(
        &closest_document, &budget, 4 * MIB, 1000,
        "https://example.test/closest", &closest_options, &closest_result);
    static const char closest_source[] =
        "(()=>{const leaf=document.getElementById('leaf'),"
        "mid=document.getElementById('mid'),"
        "sec=document.getElementById('sec');"
        "const host=document.createElement('div');host.className='h';"
        "document.body.append(host);"
        "const root=host.attachShadow({mode:'open'}),"
        "inner=document.createElement('span');root.append(inner);"
        "const outer=document.createElement('div');outer.className='outer';"
        "const child=document.createElement('p');outer.append(child);"
        "const loose=document.createElement('i');"
        "loose.__tilefinchDetachedParent=outer;"
        "const checks=[leaf.closest('.l')===leaf,leaf.closest('.m')===mid,"
        "leaf.closest('section.s')===sec,"
        "leaf.closest('body > section')===sec,"
        "leaf.closest('x-none, .m')===mid,"
        "leaf.closest('html')===document.documentElement,"
        "leaf.closest('#absent')===null,leaf.closest(':scope')===leaf,"
        "inner.closest('span')===inner,inner.closest('.h')===null,"
        "inner.closest('div')===null,child.closest('.outer')===outer,"
        "child.closest('body')===null,loose.closest('.outer')===outer];"
        "let threw=false;try{leaf.closest('[')}catch(e){"
        "threw=e.name==='SyntaxError'}checks.push(threw);"
        "globalThis.pocSummary=checks.every(Boolean)"
        "?'CLOSEST-OK':'CLOSEST-FAILED:'+checks.join(',');})()";
    CHECK(closest_runtime != NULL && closest_result.success
          && script_runtime_evaluate_diagnostic(
                 closest_runtime, closest_source, "<closest-probe>",
                 &closest_result));
    if (strcmp(closest_result.summary, "CLOSEST-OK") != 0)
        printf("closest summary: %s error: %s\n", closest_result.summary,
               closest_result.error);
    CHECK(strcmp(closest_result.summary, "CLOSEST-OK") == 0);
    script_runtime_destroy(closest_runtime);
    document_destroy(&closest_document);
    CHECK(budget.current == closest_baseline);

    puts("test: native node getters answer as the script getters do");
    size_t getter_baseline = budget.current;
    static const char getter_page[] =
        "<!doctype html><!--c--><html><head></head><body><div id=d>"
        "<p id=p>t<b id=b>x</b></p><svg id=s><circle id=c /></svg>"
        "</div></body></html>";
    PocDocument getter_document = {0};
    ScriptResult getter_result = {0};
    ScriptRuntimeOptions getter_options = {0};
    CHECK(document_parse(&getter_document, &budget, getter_page,
                         strlen(getter_page), 31)
          && viewport_context_init(
                 &getter_options.viewport, 480, 272, 480, 272));
    ScriptRuntime *getter_runtime = script_runtime_create_configured(
        &getter_document, &budget, 4 * MIB, 1000,
        "https://getters.test/", &getter_options, &getter_result);
    static const char getter_source[] =
        "(()=>{const $=(i)=>document.getElementById(i),d=$('d'),p=$('p'),"
        "b=$('b'),text=p.firstChild,html=document.documentElement;"
        "const host=document.createElement('section');d.append(host);"
        "const root=host.attachShadow({mode:'open'}),inner=document."
        "createElement('i');root.append(inner);"
        "const frag=document.createDocumentFragment(),fchild=document."
        "createElement('u');frag.append(fchild);"
        "const loose=document.createElement('em');"
        "const comment=[...document.childNodes].find((n)=>n.nodeType===8);"
        "const checks=[b.parentNode===p,p.parentNode===d,b.parentElement===p,"
        "text.parentNode===p,text.nodeType===3,p.nodeType===1,"
        "document.body.parentElement===html,document.body.parentNode===html,"
        "html.parentNode===document,html.parentElement===null,"
        "comment.nodeType===8&&comment.parentNode===document,"
        "document.head.parentElement===html,"
        "p.tagName==='P',$('s').tagName==='svg',$('c').tagName==='circle',"
        "text.tagName===undefined||text.tagName==='',"
        "inner.parentNode===root,inner.parentElement===null,"
        "fchild.parentNode===frag,fchild.parentElement===null,"
        "loose.parentNode===null,loose.parentElement===null,"
        "d.parentElement===document.body,"
        "b.parentNode===b.parentNode,"
        "p.getAttribute('ID')==='p',p.getAttribute('id')==='p',"
        "p.getAttribute('missing')===null,(()=>{p.setAttribute('data-e','');"
        "return p.getAttribute('data-e')===''&&p.hasAttribute('DATA-E')})(),"
        "p.getAttribute({toString(){return 'id'}})==='p',"
        "(()=>{p.setAttribute('7','n');return p.getAttribute(7)==='n'})(),"
        "p.getAttribute('\\u00e9')===null,"
        "(()=>{const s=$('s');s.setAttribute('viewBox','0 0 1 1');"
        "return s.getAttribute('viewBox')==='0 0 1 1'})(),"
        "!p.hasAttribute('nope'),"
        "btoa('')==='',btoa('hello')==='aGVsbG8=',"
        "btoa('\\u00e9\\u00ff')==='6f8=',"
        "(()=>{try{btoa('a\\u0100');return false}catch(e){"
        "return e.name==='InvalidCharacterError'"
        "&&!/index=|code=/.test(String(e.message))}})(),"
        "(()=>{const q=document.createElement('div');d.append(q);"
        "q.setAttribute('a','1');q.setAttribute('b','2');"
        "const m=q.attributes,n0=m.length,first=m[0];"
        "q.setAttribute('c','3');const grew=m.length===n0+1"
        "&&m[2].name==='c'&&m[0]===first;"
        "q.removeAttribute('a');const shrank=m.length===2&&m[0].name==='b';"
        "q.setAttributeNS('urn:x','x:k','v');"
        "const ns=[...m].some((at)=>at.name==='x:k'&&at.value==='v');"
        "const arr=Array.from(q.attributes).map((at)=>at.name).join();"
        "q.setAttribute('b','9');const val=m.getNamedItem('b').value==='9';"
        "return grew&&shrank&&ns&&arr==='b,c,x:k'&&val})()];"
        "globalThis.__keepB=b;"
        "globalThis.pocSummary=checks.every(Boolean)?'GETTERS-OK':"
        "'GETTERS-FAILED:'+checks.map((c,i)=>c?'':i).filter(String)"
        ".join(',')})()";
    CHECK(getter_runtime != NULL && getter_result.success
          && script_runtime_evaluate_diagnostic(
                 getter_runtime, getter_source, "<getter-probe>",
                 &getter_result));
    if (strcmp(getter_result.summary, "GETTERS-OK") != 0)
        printf("getters: %s %s\n", getter_result.summary,
               getter_result.error);
    CHECK(strcmp(getter_result.summary, "GETTERS-OK") == 0);
    static const char local_name_source[] =
        /* The shared receiver descriptor nearest the wrapper: <p> has its
           own (member-less) interface prototype above the native layer. */
        "(()=>{const p=document.getElementById('p'),"
        "inherited=(o,k)=>{for(let at=Object.getPrototypeOf(o);at;"
        "at=Object.getPrototypeOf(at)){const d=Object.getOwnPropertyDescriptor"
        "(at,k);if(d)return d}},get=inherited(p,'localName').get,"
        "checks=[p.localName==='p',"
        "document.getElementById('s').localName==='svg',"
        "document.getElementById('c').localName==='circle',"
        "(()=>{try{get.call({tagName:'BORROWED'});return false}"
        "catch(e){return e instanceof TypeError}})()];"
        /* An element's own name does not follow a tagName the page
           redefines (as in Chromium). */
        "const q=document.createElement('div');"
        "Object.defineProperty(q,'tagName',{configurable:true,"
        "get(){return 'OVERRIDE'}});checks.push(q.localName==='div');"
        "const err=new Error('tag');Object.defineProperty(q,'tagName',"
        "{configurable:true,get(){throw err}});"
        "try{checks.push(q.localName==='div')}catch(e){checks.push(false)}"
        "const proxy=new Proxy(p,{getOwnPropertyDescriptor(){"
        "throw new Error('unexpected descriptor trap')}});"
        "checks.push(get.call(proxy)==='p');"
        "try{get.call(Element.prototype);checks.push(false)}"
        "catch(e){checks.push(e instanceof TypeError)}"
        "Object.defineProperty(q,'localName',{value:'author'});"
        "checks.push(q.localName==='author');"
        "globalThis.pocSummary=checks.every(Boolean)?'LOCAL-NAME-OK':"
        "'LOCAL-NAME-FAILED:'+checks.map((c,i)=>c?'':i).filter(String)"
        ".join(',')})()";
    bool local_name_ok = script_runtime_evaluate_diagnostic(
              getter_runtime, local_name_source, "<local-name-probe>",
              &getter_result);
    if (!local_name_ok) printf("local name exception: %s\n", getter_result.error);
    CHECK(local_name_ok);
    if (strcmp(getter_result.summary, "LOCAL-NAME-OK") != 0)
        printf("local name: %s %s\n", getter_result.summary,
               getter_result.error);
    CHECK(strcmp(getter_result.summary, "LOCAL-NAME-OK") == 0);
    /* After a collection drops the parent's wrapper, the getter builds one
       that script sees as the same node. */
    (void) script_runtime_collect_and_trim(getter_runtime);
    CHECK(script_runtime_evaluate_diagnostic(
              getter_runtime,
              "globalThis.pocSummary=(__keepB.parentNode===document."
              "getElementById('p')&&__keepB.parentNode.id==='p')?"
              "'REWRAP-OK':'REWRAP-FAILED'",
              "<getter-rewrap>", &getter_result)
          && strcmp(getter_result.summary, "REWRAP-OK") == 0);
    script_runtime_destroy(getter_runtime);
    document_destroy(&getter_document);
    CHECK(budget.current == getter_baseline);

    puts("test: native sibling getters and wrapper creation match script");
    static const char sibling_page[] =
        "<!doctype html><html><head></head><body><div id=k>a<!--m-->"
        "<span id=s1>s</span>b</div><div id=h><i id=l0></i></div>"
        "<p id=r>x</p><svg id=g><circle id=c></circle><foreignObject "
        "id=fo><div id=fd></div></foreignObject></svg><math id=mt><mi "
        "id=mi>x</mi></math><section id=u></section></body></html>";
    static const char sibling_source[] =
        "(()=>{const $=(i)=>document.getElementById(i),k=$('k'),"
        "a=k.firstChild,m=a.nextSibling,s1=$('s1'),b=k.lastChild;"
        "const h=$('h'),l0=$('l0'),root=h.attachShadow({mode:'open'}),"
        "l1=document.createElement('b');h.append(l1);"
        "const inner=document.createElement('em');root.append(inner);"
        "const frag=document.createDocumentFragment(),f1=document."
        "createElement('u'),f2=document.createTextNode('t');"
        "frag.append(f1,f2);const r=$('r');r.remove();"
        "class MyEl extends HTMLElement{};customElements.define('my-el',"
        "MyEl);class XB extends HTMLButtonElement{};customElements.define("
        "'x-b',XB,{extends:'button'});const u=$('u');u.innerHTML="
        "'<my-el id=ce></my-el><button is=x-b id=cb></button><span></span>'"
        ";const ce=u.firstChild,cb=ce.nextSibling,sp=u.lastChild,"
        "X='http://www.w3.org/1999/xhtml';"
        "const checks=[a.nodeType===3&&a.data==='a',"
        "m.nodeType===8&&m instanceof Comment,m.nextSibling===s1,"
        "s1.previousSibling===m,s1.nextSibling===b,b.data==='b',"
        "b.nextSibling===null,a.previousSibling===null,k.firstChild===a,"
        "k.lastChild===b,m.previousSibling===a,a.nextSibling===m,"
        "a instanceof Text,"
        "l0.nextSibling===l1,l1.previousSibling===l0,l1.nextSibling===null,"
        "h.firstChild===l0,h.lastChild===l1,root.firstChild===inner,"
        "root.lastChild===inner,inner.nextSibling===null,"
        "inner.previousSibling===null,frag.firstChild===f1,"
        "f1.nextSibling===f2,f2.previousSibling===f1,frag.lastChild===f2,"
        "r.nextSibling===null&&r.previousSibling===null,"
        "r.firstChild.data==='x'&&r.firstChild===r.lastChild,"
        "document.createElement('p').firstChild===null,"
        "k instanceof HTMLDivElement&&k.namespaceURI===X&&k.tagName==='DIV',"
        "a.namespaceURI===null,"
        "$('g') instanceof SVGElement&&$('c') instanceof SVGElement,"
        "$('c').namespaceURI==='http://www.w3.org/2000/svg',"
        "$('fo').tagName==='foreignObject',"
        "$('fd') instanceof HTMLDivElement&&$('fd').namespaceURI===X,"
        "$('mi') instanceof Element&&!($('mi') instanceof HTMLElement),"
        "$('mi').namespaceURI==='http://www.w3.org/1998/Math/MathML',"
        "ce instanceof MyEl,cb instanceof XB,"
        "sp instanceof HTMLElement&&!(sp instanceof HTMLDivElement),"
        "b instanceof Text&&!(b instanceof Element),"
        "Object.prototype.toString.call(k)==='[object HTMLDivElement]',"
        "Object.prototype.toString.call(sp)==='[object HTMLSpanElement]',"
        "Object.prototype.toString.call(root)==='[object ShadowRoot]',"
        "Object.prototype.toString.call(frag)==='[object DocumentFragment]',"
        "Object.prototype.toString.call(a)==='[object Text]',"
        "Object.prototype.toString.call(k.children)==='[object HTMLCollection]',"
        "Object.prototype.toString.call(ce)==='[object HTMLElement]',"
        "Object.prototype.toString.call(cb)==='[object HTMLButtonElement]'];"
        "Object.assign(globalThis,{__k:k,__u:u,__l0:l0,__h:h,__inner:inner,"
        "__MyEl:MyEl,__XB:XB,__creates:__tilefinchRetentionStats."
        "wrapperCreates});"
        "globalThis.pocSummary=checks.every(Boolean)?'SIBLINGS-OK':"
        "'SIBLINGS-FAILED:'+checks.map((c,i)=>c?'':i).filter(String)"
        ".join(',')})()";
    /* After a collection drops the unreferenced wrappers, the getters
       build new ones that are the same nodes with the same prototypes. */
    static const char sibling_rewrap_source[] =
        "(()=>{const $=(i)=>document.getElementById(i),a=__k.firstChild,"
        "m=a.nextSibling,ce=__u.firstChild;"
        "const checks=[__tilefinchRetentionStats.wrapperCreates>__creates,"
        "a.data==='a'&&__k.firstChild===a,m.nodeType===8,"
        "m.nextSibling===$('s1'),$('s1').previousSibling===m,"
        "__k.lastChild.previousSibling===$('s1'),"
        "ce===$('ce')&&ce instanceof __MyEl,"
        "ce.nextSibling===$('cb')&&$('cb') instanceof __XB,"
        "__l0.nextSibling===__h.lastChild,"
        "__inner.parentNode.firstChild===__inner];"
        "globalThis.pocSummary=checks.every(Boolean)?'REWRAP-OK':"
        "'REWRAP-FAILED:'+checks.map((c,i)=>c?'':i).filter(String)"
        ".join(',')})()";
    {
        size_t sibling_baseline = budget.current;
        PocDocument sibling_document = {0};
        ScriptResult sibling_result = {0};
        ScriptRuntimeOptions sibling_options = {0};
        CHECK(document_parse(&sibling_document, &budget, sibling_page,
                             strlen(sibling_page), 31)
              && viewport_context_init(
                     &sibling_options.viewport, 480, 272, 480, 272));
        ScriptRuntime *sibling_runtime = script_runtime_create_configured(
            &sibling_document, &budget, 4 * MIB, 1000,
            "https://siblings.test/", &sibling_options, &sibling_result);
        CHECK(sibling_runtime != NULL && sibling_result.success);
        CHECK(script_runtime_evaluate_diagnostic(
            sibling_runtime, sibling_source, "<sibling-probe>",
            &sibling_result));
        if (strcmp(sibling_result.summary, "SIBLINGS-OK") != 0)
            printf("siblings: %s %s\n",
                   sibling_result.summary, sibling_result.error);
        CHECK(strcmp(sibling_result.summary, "SIBLINGS-OK") == 0);
        (void) script_runtime_collect_and_trim(sibling_runtime);
        CHECK(script_runtime_evaluate_diagnostic(
            sibling_runtime, sibling_rewrap_source, "<sibling-rewrap>",
            &sibling_result));
        if (strcmp(sibling_result.summary, "REWRAP-OK") != 0)
            printf("sibling rewrap: %s %s\n",
                   sibling_result.summary, sibling_result.error);
        CHECK(strcmp(sibling_result.summary, "REWRAP-OK") == 0);
        script_runtime_destroy(sibling_runtime);
        document_destroy(&sibling_document);
        CHECK(budget.current == sibling_baseline);
    }

    /* The adopted owner document belongs to the native node, not to its
       wrapper: after a collection recreates the wrappers, adopted subtrees,
       their attributes, nodes inserted or parsed into them later and
       template contents still report the adopted document. */
    puts("test: adopted owner documents survive wrapper collection");
    size_t owner_baseline = budget.current;
    static const char owner_page[] =
        "<!doctype html><html><body><template id=t><p x=1><b>q</b></p>"
        "</template></body></html>";
    static const char owner_source[] =
        "(()=>{const d=document,nd=d.implementation.createHTMLDocument(''),"
        "el=d.createElement('div');el.setAttribute('a','1');"
        "el.innerHTML='<p q=1><i></i><em><tt></tt></em></p><s></s>';"
        "nd.adoptNode(el);"
        "const t=d.getElementById('t'),tp=t.content.firstChild,"
        "host=d.createElement('section');host.innerHTML='<em><u></u></em>';"
        "nd.body.appendChild(host);el.__mark=el.firstChild.__mark="
        "host.firstChild.__mark=1;const many=[];"
        "for(let i=0;i<20;i++){const dd=d.implementation.createHTMLDocument"
        "(''),x=d.createElement('i');x.innerHTML='<b></b>';dd.adoptNode(x);"
        "if(i%9===0)many.push([x.firstChild,dd])}"
        "const checks=[el.ownerDocument===nd,el.firstChild.ownerDocument"
        "===nd,tp.ownerDocument!==d,host.firstChild.ownerDocument===nd];"
        "Object.assign(globalThis,{__nd:nd,__many:many,"
        "__i:el.firstChild.firstChild,__tpLease:tp.__tilefinchHandleLease,"
        "__tb:tp.firstChild,__host:host,__tod:tp.ownerDocument,"
        "__creates:__tilefinchRetentionStats.wrapperCreates});"
        "globalThis.pocSummary=checks.every(Boolean)?'OWNER-OK':"
        "'OWNER-FAILED:'+checks.map((c,i)=>c?'':i).filter(String)"
        ".join(',')})()";
    static const char owner_rewrap_source[] =
        "(()=>{const d=document,nd=__nd,p=__i.parentNode,el=p.parentNode,"
        "s=el.lastChild,tp=__tb.parentNode,em=__host.firstChild;"
        "const fresh=p.__mark===undefined&&el.__mark===undefined"
        "&&tp.__tilefinchHandleLease!==__tpLease&&em.__mark===undefined"
        "&&__tilefinchRetentionStats.wrapperCreates>__creates;"
        "const n=d.createElement('u');p.appendChild(n);"
        "el.insertAdjacentHTML('beforeend','<kbd><var></var></kbd>');"
        "const kbd=el.lastChild;el.removeChild(kbd);el.removeChild(s);"
        "tp.insertAdjacentHTML('beforeend','<q></q>');"
        "const checks=[fresh,el.ownerDocument===nd,p.ownerDocument===nd,"
        "__i.ownerDocument===nd,el.getAttributeNode('a').ownerDocument===nd,"
        "p.getAttributeNode('q').ownerDocument===nd,n.ownerDocument===nd,"
        "s.ownerDocument===nd,kbd.ownerDocument===nd,"
        "kbd.firstChild.ownerDocument===nd,tp.ownerDocument===__tod,"
        "__tb.ownerDocument===__tod,tp.lastChild.ownerDocument===__tod,"
        "tp.getAttributeNode('x').ownerDocument===__tod,"
        "d.getElementById('t').content.ownerDocument===__tod,"
        "em.ownerDocument===nd,em.firstChild.ownerDocument===nd,"
        "d.importNode(tp,true).ownerDocument===d];for(let i=0;i<20;i++){"
        "const dd=d.implementation.createHTMLDocument(''),"
        "x=d.createElement('i');dd.adoptNode(x);__many.push([x,dd])}"
        "checks.push(__many.every(([x,dd])=>(x.parentNode||x)."
        "ownerDocument===dd&&x.ownerDocument===dd));"
        "d.body.appendChild(el);checks.push(el.ownerDocument===d,"
        "p.ownerDocument===d,n.ownerDocument===d,s.ownerDocument===nd);"
        "globalThis.__creates=__tilefinchRetentionStats.wrapperCreates;"
        "globalThis.pocSummary=checks.every(Boolean)?'OWNER-REWRAP-OK':"
        "'OWNER-REWRAP-FAILED:'+checks.map((c,i)=>c?'':i).filter(String)"
        ".join(',')})()";
    static const char owner_return_source[] =
        "(()=>{const p=__i.parentNode,el=p.parentNode,em=__i.nextSibling;"
        "const checks=[__tilefinchRetentionStats.wrapperCreates>__creates,"
        "el.ownerDocument===document,p.ownerDocument===document,"
        "__i.ownerDocument===document,em.ownerDocument===document,"
        "em.firstChild.ownerDocument===document,"
        "el.getAttributeNode('a').ownerDocument===document,"
        "__tb.parentNode.ownerDocument===__tod,"
        "__many.every(([x,dd])=>(x.parentNode||x).ownerDocument===dd)];"
        "globalThis.pocSummary=checks.every(Boolean)?'OWNER-RETURN-OK':"
        "'OWNER-RETURN-FAILED:'+checks.map((c,i)=>c?'':i).filter(String)"
        ".join(',')})()";
    {
        PocDocument owner_document = {0};
        ScriptResult owner_result = {0};
        ScriptRuntimeOptions owner_options = {0};
        CHECK(document_parse(&owner_document, &budget, owner_page,
                             strlen(owner_page), 29)
              && viewport_context_init(
                     &owner_options.viewport, 480, 272, 480, 272));
        ScriptRuntime *owner_runtime = script_runtime_create_configured(
            &owner_document, &budget, 4 * MIB, 1000,
            "https://owners.test/", &owner_options, &owner_result);
        CHECK(owner_runtime != NULL && owner_result.success);
        /* The pass after the first collection runs the wrapper
           finalizers, releasing the dropped adopted nodes, so the next
           adoptions reuse their documents' tags. */
        static const char *const owner_stages[][2] = {
            {owner_source, "OWNER-OK"},
            {"globalThis.pocSummary='TICK'", "TICK"},
            {owner_rewrap_source, "OWNER-REWRAP-OK"},
            {owner_return_source, "OWNER-RETURN-OK"},
        };
        for (size_t stage = 0; stage < 4; stage++) {
            if (stage != 0)
                (void) script_runtime_collect_and_trim(owner_runtime);
            bool evaluated = script_runtime_evaluate_diagnostic(
                owner_runtime, owner_stages[stage][0], "<owner-probe>",
                &owner_result);
            if (!evaluated
                || strcmp(owner_result.summary, owner_stages[stage][1]) != 0)
                printf("owners(%zu): %s %s\n", stage, owner_result.summary,
                       owner_result.error);
            CHECK(evaluated
                  && strcmp(owner_result.summary,
                            owner_stages[stage][1]) == 0);
        }
        /* Same-document adoption must not materialize an otherwise unseen
           subtree merely to re-stamp its owner. Cross-document ownership,
           Attr identity and collection are exercised immediately above. */
        CHECK(script_runtime_evaluate_diagnostic(
            owner_runtime,
            "globalThis.__sameOwner=document.createElement('section');"
            "__sameOwner.innerHTML='<span a=1><b>text</b></span>'.repeat(64)",
            "<same-owner-setup>", &owner_result));
        (void) script_runtime_collect_and_trim(owner_runtime);
        CHECK(script_runtime_evaluate_diagnostic(
            owner_runtime,
            "(()=>{const before=__tilefinchRetentionStats.wrapperCreates;"
            "const same=document.adoptNode(__sameOwner)===__sameOwner;"
            "globalThis.pocSummary=same&&__sameOwner.ownerDocument===document"
            "&&__tilefinchRetentionStats.wrapperCreates===before"
            "?'SAME-OWNER-OK':'SAME-OWNER-WALKED'})()",
            "<same-owner-adoption>", &owner_result));
        if (strcmp(owner_result.summary, "SAME-OWNER-OK") != 0)
            printf("same owner: %s %s\n", owner_result.summary,
                   owner_result.error);
        CHECK(strcmp(owner_result.summary, "SAME-OWNER-OK") == 0);
        CHECK(script_runtime_evaluate_diagnostic(
            owner_runtime,
            "(()=>{const before=__tilefinchRetentionStats.wrapperCreates;"
            "__tilefinchResyncCustomElementFormState(__sameOwner);"
            "globalThis.pocSummary="
            "__tilefinchRetentionStats.wrapperCreates===before"
            "?'NO-DEFINITION-OK':'NO-DEFINITION-WALKED'})()",
            "<no-definition-form-resync>", &owner_result));
        CHECK(strcmp(owner_result.summary, "NO-DEFINITION-OK") == 0);
        /* Connecting a large plain subtree visits only the elements a
           reaction can concern (native candidate walk), shadow trees
           included, in shadow-including tree order. */
        CHECK(script_runtime_evaluate_diagnostic(
            owner_runtime,
            "(()=>{const seen=[];class Walk extends HTMLElement{"
            "connectedCallback(){seen.push(this.id)}}"
            "customElements.define('x-walk-probe',Walk);"
            "const box=document.createElement('section');"
            "box.innerHTML='<span a=1><b>text</b></span>'.repeat(64)+"
            "'<p><x-walk-probe id=light></x-walk-probe></p><div id=host></div>';"
            "box.querySelector('#host').attachShadow({mode:'open'}).innerHTML="
            "'<i><x-walk-probe id=shadow></x-walk-probe></i>';"
            "const before=__tilefinchRetentionStats.wrapperCreates;"
            "document.body.appendChild(box);"
            "const created=__tilefinchRetentionStats.wrapperCreates-before;"
            "globalThis.pocSummary=seen.join()==='light,shadow'&&created<=8"
            "?'CANDIDATE-WALK-OK':'CANDIDATE-WALK-'+seen.join('/')+'-'+created;"
            "box.remove()})()",
            "<custom-element-candidate-walk>", &owner_result));
        if (strcmp(owner_result.summary, "CANDIDATE-WALK-OK") != 0)
            printf("candidate walk: %s %s\n", owner_result.summary,
                   owner_result.error);
        CHECK(strcmp(owner_result.summary, "CANDIDATE-WALK-OK") == 0);
        CHECK(script_runtime_evaluate_diagnostic(
            owner_runtime,
            "(()=>{let adoptions=0;const disabled=[];"
            "class Field extends HTMLElement{static formAssociated=true;"
            "constructor(){super();this.attachInternals()}"
            "adoptedCallback(){adoptions++}"
            "formDisabledCallback(value){disabled.push(value)}}"
            "customElements.define('x-adoption-field',Field);"
            "const field=document.createElement('x-adoption-field'),"
            "other=document.implementation.createHTMLDocument(''),"
            "box=other.createElement('fieldset');"
            "box.appendChild(field);"
            "box.removeChild(field);other.adoptNode(field);"
            "__tilefinchSetAttribute(field.__handle,'disabled','');"
            "__tilefinchResyncCustomElementFormState(field);"
            "__tilefinchRemoveAttribute(field.__handle,'disabled');"
            "__tilefinchResyncCustomElementFormState(field);"
            "globalThis.pocSummary=adoptions===1"
            "&&field.ownerDocument===other&&disabled.join(',')==='true,false'"
            "?'ADOPTION-REACTIONS-OK':'ADOPTION-REACTIONS-FAILED:'"
            "+adoptions+':'+disabled.join(',')})()",
            "<adoption-reactions>", &owner_result));
        if (strcmp(owner_result.summary, "ADOPTION-REACTIONS-OK") != 0)
            printf("adoption reactions: %s %s\n", owner_result.summary,
                   owner_result.error);
        CHECK(strcmp(owner_result.summary, "ADOPTION-REACTIONS-OK") == 0);
        script_runtime_destroy(owner_runtime);
        document_destroy(&owner_document);
        CHECK(budget.current == owner_baseline);
    }

    puts("test: detached reclamation retires only its own journal records");
    size_t journal_scope_baseline = budget.current;
    static const char journal_scope_page[] =
        "<!doctype html><body><p id=first><span>one</span></p>"
        "<p id=second><span>two</span></p></body>";
    PocDocument journal_scope_document = {0};
    ScriptResult journal_scope_result = {0};
    ScriptRuntimeOptions journal_scope_options = {0};
    CHECK(document_parse(&journal_scope_document, &budget,
                         journal_scope_page, strlen(journal_scope_page), 23)
          && viewport_context_init(
                 &journal_scope_options.viewport, 480, 272, 480, 272));
    ScriptRuntime *journal_scope_runtime = script_runtime_create_configured(
        &journal_scope_document, &budget, 4 * MIB, 1000,
        "https://example.test/journal", &journal_scope_options,
        &journal_scope_result);
    /* Each textContent assignment detaches the old children and reclaims the
       unretained ones, and the TEXT record is appended afterwards.  So from
       the second assignment onward the reclamation runs against a non-empty
       journal.  It may retire only the records whose target it is actually
       destroying: clearing the whole journal also raises `overflowed`, which
       the history runtime reads as a destructive tick and answers with a
       layout-reuse reset plus a full-document resource scan. */
    static const char journal_scope_source[] =
        "document.getElementById('first').textContent='alpha';"
        "document.getElementById('second').textContent='beta'";
    ScriptMutationJournal journal_scope_journal = {0};
    CHECK(journal_scope_runtime != NULL && journal_scope_result.success
          && script_runtime_evaluate_diagnostic(
                 journal_scope_runtime, journal_scope_source,
                 "<journal-scope-probe>", &journal_scope_result)
          && script_runtime_consume_mutations(
                 journal_scope_runtime, &journal_scope_journal)
          && journal_scope_journal.count == 2
          && !journal_scope_journal.overflowed
          && journal_scope_journal.records[0].kind == SCRIPT_MUTATION_TEXT
          && journal_scope_journal.records[0].node != NULL
          && journal_scope_journal.records[1].kind == SCRIPT_MUTATION_TEXT
          && journal_scope_journal.records[1].node != NULL);
    script_runtime_destroy(journal_scope_runtime);
    document_destroy(&journal_scope_document);
    CHECK(budget.current == journal_scope_baseline);

    puts("test: JavaScript request policy forwarding");
    size_t request_policy_baseline = budget.current;
    static const char request_policy_page[] =
        "<!doctype html><title>Request policy</title><body></body>";
    PocDocument request_policy_document = {0};
    ScriptResult request_policy_result = {0};
    CHECK(document_parse(&request_policy_document, &budget,
                         request_policy_page, strlen(request_policy_page),
                         17));
    ScriptRuntimeOptions request_policy_options = {
        .allow_test_network_primitive_overrides = true
    };
    CHECK(viewport_context_init(
        &request_policy_options.viewport, 480, 272, 480, 272));
    ScriptRuntime *request_policy_runtime = script_runtime_create_configured(
        &request_policy_document, &budget, 4 * MIB, 1000,
        "https://example.test/policy", &request_policy_options,
        &request_policy_result);
    static const char request_policy_source[] =
        "(()=>{const calls=[],asyncNative=__tilefinchFetchAsync,"
        "syncNative=__tilefinchFetchSync;try{"
        "__tilefinchFetchAsync=(...args)=>{calls.push('fetch:'+args[5]+':'"
        "+args[6]);throw new Error('captured');};"
        "fetch('/data',{mode:'same-origin',credentials:'omit'}).catch(()=>{});"
        "__tilefinchFetchSync=(...args)=>{calls.push('xhr:'+args[5]+':'"
        "+args[6]);return{status:204,url:'/xhr',headers:'',body:''};};"
        "const xhr=new XMLHttpRequest;xhr.open('GET','/xhr',false);"
        "xhr.withCredentials=true;xhr.send();"
        "const checks=[];try{new Request('/bad',{credentials:'invalid'});"
        "checks.push(false);}catch(error){checks.push(error instanceof TypeError);}"
        "try{new Request('/bad',{method:'GET\\r\\nX-Injected: yes'});"
        "checks.push(false);}catch(error){checks.push(error instanceof TypeError);}"
        "try{new Headers({'Bad Name':'value'});checks.push(false);}"
        "catch(error){checks.push(error instanceof TypeError);}"
        "try{new Headers({'X-Test':'safe\\r\\nX-Injected: yes'});"
        "checks.push(false);}catch(error){checks.push(error instanceof TypeError);}"
        "const badMethodXhr=new XMLHttpRequest;try{"
        "badMethodXhr.open('GET\\r\\nX-Injected: yes','/bad');"
        "checks.push(false);}catch(error){checks.push(error instanceof DOMException"
        "&&error.name==='SyntaxError');}"
        "const forbiddenXhr=new XMLHttpRequest;try{"
        "forbiddenXhr.open('TRACE','/bad');checks.push(false);}catch(error){"
        "checks.push(error instanceof DOMException&&error.name==='SecurityError');}"
        "const badHeaderXhr=new XMLHttpRequest;badHeaderXhr.open('GET','/bad');"
        "try{badHeaderXhr.setRequestHeader('X-Test','safe\\nInjected');"
        "checks.push(false);}catch(error){checks.push(error instanceof DOMException"
        "&&error.name==='SyntaxError');}"
        "try{syncNative('POST','/bad','x',"
        "'text/plain\\r\\nX-Injected: yes','','cors','same-origin');"
        "checks.push(false);}catch(error){checks.push(error instanceof TypeError);}"
        "try{syncNative('GET','/bad',undefined,'text/plain\\x00hidden',"
        "'','cors','same-origin');checks.push(false);}catch(error){"
        "checks.push(error instanceof TypeError);}"
        "try{syncNative('GET','/bad',undefined,'','Host: attacker.test',"
        "'cors','same-origin');checks.push(false);}catch(error){"
        "checks.push(error instanceof TypeError);}"
        "try{asyncNative('GET\\nX-Injected: yes','/bad');"
        "checks.push(false);}catch(error){checks.push(error instanceof TypeError);}"
        "globalThis.pocSummary='pending';"
        "fetch('/bad',{method:'bad method'}).then("
        "()=>{globalThis.pocSummary='unexpected-resolution';},"
        "error=>{globalThis.pocSummary=calls.join('|')+':'"
        "+checks.join(',')+':'+(error instanceof TypeError);});"
        "}finally{__tilefinchFetchAsync=asyncNative;"
        "__tilefinchFetchSync=syncNative;}})()";
    CHECK(request_policy_runtime != NULL && request_policy_result.success
          && script_runtime_evaluate_diagnostic(
                 request_policy_runtime, request_policy_source,
                 "<request-policy-probe>", &request_policy_result)
          && strcmp(request_policy_result.summary,
                    "fetch:same-origin:omit|xhr:cors:include:"
                    "true,true,true,true,true,true,true,true,true,true,true:"
                    "true") == 0);
    script_runtime_destroy(request_policy_runtime);
    document_destroy(&request_policy_document);
    CHECK(budget.current == request_policy_baseline);

    puts("test: streamed EventSource and bounded WebSocket lifecycle");
    size_t live_network_baseline = budget.current;
    char live_network_trace_error[256] = {0};
    CHECK(fetch_trace_replay_begin(
        TILEFINCH_TEST_SOURCE_DIR "/fixtures/http-event-source",
        live_network_trace_error, sizeof(live_network_trace_error)));
    static const char live_network_page[] =
        "<!doctype html><title>Live network</title><body></body>";
    PocDocument live_network_document = {0};
    ScriptResult live_network_result = {0};
    CHECK(document_parse(
        &live_network_document, &budget, live_network_page,
        strlen(live_network_page), 17));
    ScriptRuntimeOptions live_network_options = {
        .allow_test_network_primitive_overrides = true
    };
    CHECK(viewport_context_init(
        &live_network_options.viewport, 480, 272, 480, 272));
    ScriptRuntime *live_network_runtime = script_runtime_create_configured(
        &live_network_document, &budget, 5 * MIB, 1000,
        "https://events.test/page", &live_network_options,
        &live_network_result);
    static const char live_network_source[] =
        "(()=>{const seen=[];let socketClosed=false,sourceDone=false,"
        "socketChecks=true,socketSends=0;"
        "const mark=value=>{seen.push(value);globalThis.pocSummary="
        "'live-network:seen:'+seen.join('|');};"
        "const finish=()=>{if(socketClosed&&sourceDone)"
        "globalThis.pocSummary=socketChecks?'live-network-ok':'socket-bad';};"
        "const source=new EventSource('/feed');"
        "source.onopen=()=>mark('open');"
        "source.addEventListener('status',event=>mark("
        "'status:'+event.data+':'+event.lastEventId));"
        "source.onmessage=event=>{mark('message:'+event.data+':'"
        "+event.lastEventId);sourceDone=true;source.close();finish();};"
        "source.onerror=()=>{if(!sourceDone)mark('source-error');};"
        "__tilefinchWebSocketStart=(url,protocols)=>{socketChecks&&="
        "url==='wss://events.test/socket'&&protocols==='chat';return 77;};"
        "__tilefinchWebSocketSend=(id,buffer,binary)=>{const bytes="
        "new Uint8Array(buffer),first=socketSends++===0;socketChecks&&="
        "id===77&&(first?(!binary&&new TextDecoder().decode(buffer)==="
        "'bird'):(binary&&bytes.join(',')==='1,2,3'));queueMicrotask(()=>{"
        "__tilefinchDeliverWebSocket(77,'drain',bytes.length,'',0,false);"
        "if(first)__tilefinchDeliverWebSocket(77,'text',new TextEncoder()"
        ".encode('echo:bird').buffer,'',0,false);else "
        "__tilefinchDeliverWebSocket(77,'binary',new Uint8Array([3,2,1])"
        ".buffer,'',0,false);});return true;};"
        "__tilefinchWebSocketClose=(id,code,reason)=>{socketChecks&&="
        "id===77&&code===1000&&reason==='done';queueMicrotask(()=>"
        "__tilefinchDeliverWebSocket(77,'close',undefined,'done',1000,true));"
        "return true;};"
        "const socket=new WebSocket('wss://events.test/socket',['chat']);"
        "socket.onopen=()=>{socketChecks&&=socket.protocol==='chat';"
        "socket.send('bird');socketChecks&&=socket.bufferedAmount===4;};"
        "socket.onmessage=event=>{if(typeof event.data==='string'){"
        "socketChecks&&=event.data==='echo:bird'&&socket.bufferedAmount===0;"
        "socket.binaryType='arraybuffer';socket.send(new Uint8Array([1,2,3]));"
        "socketChecks&&=socket.bufferedAmount===3;}else{socketChecks&&="
        "event.data instanceof ArrayBuffer&&new Uint8Array(event.data)"
        ".join(',')==='3,2,1'&&socket.bufferedAmount===0;"
        "socket.close(1000,'done');}};"
        "socket.onclose=event=>{socketClosed=event.code===1000"
        "&&event.wasClean&&event.reason==='done';finish();};"
        "queueMicrotask(()=>__tilefinchDeliverWebSocket("
        "77,'open',undefined,'chat',0,false));"
        "let invalidClose=false;try{new WebSocket("
        "'wss://events.test/socket#bad');}"
        "catch(error){invalidClose=error instanceof DOMException"
        "&&error.name==='SyntaxError';}"
        "let invalidCode=false;try{socket.close(NaN);}catch(error){"
        "invalidCode=error instanceof DOMException&&"
        "error.name==='InvalidAccessError';}"
        "let iteratorClosed=false,nexts=0,bounded=false;try{new WebSocket("
        "'wss://events.test/overflow',{[Symbol.iterator](){return{next(){"
        "nexts++;return{value:'p'+nexts,done:false};},return(){iteratorClosed="
        "true;return{done:true};}};}});}catch(error){bounded=error instanceof "
        "DOMException&&error.name==='SyntaxError';}socketChecks&&="
        "invalidClose&&invalidCode&&bounded&&iteratorClosed&&nexts===17;"
        "if(!socketChecks)mark('socket-validation-failed');"
        "globalThis.pocSummary='live-network:pending';})()";
    bool live_network_evaluated = live_network_runtime != NULL
        && live_network_result.success
        && script_runtime_evaluate_diagnostic(
            live_network_runtime, live_network_source,
            "<live-network-probe>", &live_network_result);
    if (!live_network_evaluated) {
        fprintf(stderr, "live network setup error=%s\n",
                live_network_result.error);
    }
    CHECK(live_network_evaluated);
    for (size_t tick = 0;
         tick < 32
         && strcmp(
                live_network_result.summary,
                "live-network-ok") != 0;
         tick++) {
        CHECK(script_runtime_advance(
            live_network_runtime, 1, 4, &live_network_result));
    }
    if (strcmp(
            live_network_result.summary,
            "live-network-ok") != 0) {
        fprintf(stderr, "live network summary=%s error=%s trace=%s\n",
                live_network_result.summary, live_network_result.error,
                live_network_trace_error);
    }
    CHECK(strcmp(
        live_network_result.summary,
        "live-network-ok") == 0);
    script_runtime_destroy(live_network_runtime);
    document_destroy(&live_network_document);
    fetch_trace_end();
    CHECK(budget.current == live_network_baseline);

    /* NW-09: a 107 KiB stream, more than the 64 KiB EventSource buffer.
       The first message handler makes a synchronous XHR, whose wait pumps
       the scheduler while script still holds the first chunk; the stream
       must wait for script rather than fail, and lose no bytes. */
    puts("test: EventSource waits for script when its buffer is full");
    size_t pressure_baseline = budget.current;
    char pressure_trace_error[256] = {0};
    CHECK(fetch_trace_replay_begin(
        TILEFINCH_TEST_SOURCE_DIR "/fixtures/http-event-source-backpressure",
        pressure_trace_error, sizeof(pressure_trace_error)));
    PocDocument pressure_document = {0};
    ScriptResult pressure_result = {0};
    CHECK(document_parse(
        &pressure_document, &budget, live_network_page,
        strlen(live_network_page), 17));
    ScriptRuntimeOptions pressure_options = {0};
    CHECK(viewport_context_init(
        &pressure_options.viewport, 480, 272, 480, 272));
    ScriptRuntime *pressure_runtime = script_runtime_create_configured(
        &pressure_document, &budget, 5 * MIB, 1000,
        "https://events.test/page", &pressure_options, &pressure_result);
    static const char pressure_source[] =
        "(()=>{let messages=0,ordered=true,synced='';"
        "const source=new EventSource('/feed');"
        "source.onmessage=event=>{if(messages===0){const xhr="
        "new XMLHttpRequest();xhr.open('GET','/sync',false);xhr.send();"
        "synced=xhr.responseText;}"
        "if(event.data==='final'){source.close();"
        "globalThis.pocSummary=ordered&&messages===1500&&synced==='ok'"
        "?'pressure-ok':'pressure-bad:'+messages+':'+synced;return;}"
        "ordered&&=event.data.startsWith('event-'"
        "+String(messages).padStart(4,'0')+'-');messages++;};"
        "source.onerror=()=>{globalThis.pocSummary='pressure-error:'"
        "+messages;source.close();};"
        "globalThis.pocSummary='pressure-pending';})()";
    CHECK(pressure_runtime != NULL && pressure_result.success
          && script_runtime_evaluate_diagnostic(
                 pressure_runtime, pressure_source, "<pressure-probe>",
                 &pressure_result));
    for (size_t tick = 0;
         tick < 64
         && strcmp(pressure_result.summary, "pressure-pending") == 0;
         tick++) {
        CHECK(script_runtime_advance(
            pressure_runtime, 1, 4, &pressure_result));
    }
    if (strcmp(pressure_result.summary, "pressure-ok") != 0) {
        fprintf(stderr, "event source pressure summary=%s trace=%s\n",
                pressure_result.summary, pressure_trace_error);
    }
    CHECK(strcmp(pressure_result.summary, "pressure-ok") == 0);
    script_runtime_destroy(pressure_runtime);
    document_destroy(&pressure_document);
    fetch_trace_end();
    CHECK(budget.current == pressure_baseline);

    puts("test: installed-game multiplayer channel lifecycle");
    size_t multiplayer_baseline = budget.current;
    static const char multiplayer_page[] =
        "<!doctype html><title>Installed game</title><body></body>";
    PocDocument multiplayer_document = {0};
    ScriptResult multiplayer_result = {0};
    CHECK(document_parse(
        &multiplayer_document, &budget, multiplayer_page,
        strlen(multiplayer_page), 17));
    ScriptRuntimeOptions multiplayer_options = {
        .allow_test_network_primitive_overrides = true
    };
    CHECK(viewport_context_init(
        &multiplayer_options.viewport, 480, 272, 480, 272));
    ScriptRuntime *multiplayer_runtime = script_runtime_create_configured(
        &multiplayer_document, &budget, 5 * MIB, 1000,
        "https://tilefinch.local/offline/app?id=7", &multiplayer_options,
        &multiplayer_result);
    static const char multiplayer_source[] =
        "(()=>{let good=true,sends=0;"
        "__tilefinchMultiplayerStart=(mode,game,name,code)=>{good&&="
        "mode==='host'&&game==='treadline-arena'&&name==='Bird'&&!code;"
        "return 91;};"
        "__tilefinchMultiplayerSend=(id,buffer,binary)=>{const bytes="
        "new Uint8Array(buffer);good&&=id===91&&!binary&&"
        "new TextDecoder().decode(buffer)==='hello';sends++;"
        "queueMicrotask(()=>{__tilefinchDeliverMultiplayer(91,'drain',"
        "bytes.length,'',0,false,0,'','');"
        "__tilefinchDeliverMultiplayer(91,'binary',new Uint8Array([4,5])"
        ".buffer,'',0,false,0,'','');});return true;};"
        "__tilefinchMultiplayerAccept=(id,peer,yes)=>"
        "(good&&=id===91&&peer===7&&yes,true);"
        "__tilefinchMultiplayerAddRemoteCode=(id,code)=>"
        "(good&&=id===91&&code==='123456789012',true);"
        "__tilefinchMultiplayerClose=(id,code,reason)=>{good&&="
        "id===91&&code===1000&&reason==='done';queueMicrotask(()=>"
        "__tilefinchDeliverMultiplayer(91,'close',undefined,'done',1000,"
        "true,0,'',''));return true;};"
        "const channel=navigator.tilefinchMultiplayer.host({"
        "gameId:'treadline-arena',name:'Bird'});"
        "good&&=channel.readyState==='connecting'&&!channel.ordered&&"
        "channel.maxRetransmits===0&&navigator.tilefinchMultiplayer."
        "maxMessageSize===512;"
        "channel.oninvitecode=e=>{good&&=e.code==='123456789012';"
        "good&&=channel.addRemoteCode(e.code);};"
        "channel.onpeerrequest=e=>{good&&=e.peerIdentity===7&&"
        "e.name==='Finch';good&&=channel.accept(e.peerIdentity);};"
        "channel.onopen=()=>{channel.send('hello');good&&="
        "channel.bufferedAmount===5&&!channel.addRemoteCode('123456789012');};"
        "channel.onmessage=e=>{good&&=e.data instanceof ArrayBuffer&&"
        "new Uint8Array(e.data).join(',')==='4,5'&&"
        "channel.bufferedAmount===0&&sends===1;channel.close(1000,'done');};"
        "channel.onclose=e=>{globalThis.pocSummary=good&&e.wasClean&&"
        "e.code===1000?'multiplayer-ok':'multiplayer-bad';};"
        "queueMicrotask(()=>{__tilefinchDeliverMultiplayer(91,'invitecode',"
        "undefined,'direct',0,false,0,'123456789012','');"
        "__tilefinchDeliverMultiplayer(91,'peerrequest',undefined,'lan',0,"
        "false,7,'','Finch');__tilefinchDeliverMultiplayer(91,'open',"
        "undefined,'',0,false,7,'','Finch');});"
        "globalThis.pocSummary='multiplayer-pending';})()";
    CHECK(multiplayer_runtime != NULL && multiplayer_result.success
          && script_runtime_evaluate_diagnostic(
                 multiplayer_runtime, multiplayer_source,
                 "<multiplayer-probe>", &multiplayer_result));
    for (size_t tick = 0;
         tick < 16u
         && strcmp(multiplayer_result.summary, "multiplayer-ok") != 0;
         tick++) {
        CHECK(script_runtime_advance(
            multiplayer_runtime, 1, 4, &multiplayer_result));
    }
    CHECK(strcmp(multiplayer_result.summary, "multiplayer-ok") == 0);
    script_runtime_destroy(multiplayer_runtime);
    document_destroy(&multiplayer_document);
    CHECK(budget.current == multiplayer_baseline);

    puts("test: cooperative script cancellation and recovery");
    size_t script_cancellation_baseline = budget.current;
    LayoutCooperateProbe script_probe = {.cancel_script_at = 1};
    TilefinchPlatformServices script_services = {
        .context = &script_probe,
        .cooperate = test_layout_cooperate
    };
    tilefinch_platform_set_services(&script_services);
    ScriptResult cancelled_scripts;
    CHECK(!scripts_run_document(&document, &budget, 4 * MIB, 1000,
                                &cancelled_scripts)
          && script_probe.script_calls == 1
          && cancelled_scripts.interrupted
          && budget.current == script_cancellation_baseline);
    script_probe = (LayoutCooperateProbe) {0};
    ScriptResult recovered_scripts;
    CHECK(scripts_run_document(&document, &budget, 4 * MIB, 1000,
                               &recovered_scripts)
          && recovered_scripts.success
          && script_probe.script_calls
             == recovered_scripts.script_cooperative_yields
          && recovered_scripts.script_cooperative_yields >= 6
          && recovered_scripts.script_max_slice_us > 0
          && budget.current == script_cancellation_baseline);
    tilefinch_platform_set_services(NULL);

    puts("test: window.location assignment requests navigation");
    size_t location_assignment_baseline = budget.current;
    static const char location_assignment_page[] =
        "<!doctype html><body><script>"
        "window.location='/assigned?from=window';"
        "location.href='/assigned?from=href';"
        "</script></body>";
    PocDocument location_assignment_document;
    CHECK(document_parse(&location_assignment_document, &budget,
                         location_assignment_page,
                         strlen(location_assignment_page), 17));
    ScriptResult location_assignment_result;
    ScriptRuntime *location_assignment_runtime = script_runtime_create(
        &location_assignment_document, &budget, 4 * MIB, 1000,
        "https://example.test/start", &location_assignment_result);
    char assigned_url[NAVIGATION_URL_LIMIT];
    bool assigned_replace = true;
    CHECK(location_assignment_runtime != NULL
          && script_runtime_consume_navigation(
              location_assignment_runtime, assigned_url,
              sizeof(assigned_url), &assigned_replace, NULL)
          && strcmp(assigned_url,
                    "https://example.test/assigned?from=href") == 0
          && !assigned_replace);
    script_runtime_destroy(location_assignment_runtime);
    document_destroy(&location_assignment_document);
    CHECK(budget.current == location_assignment_baseline);

    puts("test: HTMLMetaElement reflects its content attribute");
    /* The shared native element receiver answered meta.content with the
       <template> fragment getter (null); ChatGPT's keyboard bootstrap
       called .includes() on it. */
    size_t meta_content_baseline = budget.current;
    static const char meta_content_page[] =
        "<!doctype html><head><meta name=viewport "
        "content='width=device-width, initial-scale=1'></head><body><script>"
        "var m=document.querySelector('meta[name=viewport]');"
        "var before=m.content;m.content='width=320';"
        "globalThis.pocSummary=[typeof before,before,m.getAttribute('content'),"
        "m instanceof HTMLMetaElement,m.name].join('|');"
        "</script></body>";
    PocDocument meta_content_document;
    CHECK(document_parse(&meta_content_document, &budget, meta_content_page,
                         strlen(meta_content_page), 17));
    ScriptResult meta_content_result;
    ScriptRuntime *meta_content_runtime = script_runtime_create(
        &meta_content_document, &budget, 4 * MIB, 1000,
        "https://example.test/meta", &meta_content_result);
    CHECK(meta_content_runtime != NULL
          && strcmp(meta_content_result.summary,
                    "string|width=device-width, initial-scale=1|"
                    "width=320|true|viewport") == 0);
    script_runtime_destroy(meta_content_runtime);
    document_destroy(&meta_content_document);
    CHECK(budget.current == meta_content_baseline);

    puts("test: Element.setHTMLUnsafe replaces children like innerHTML");
    /* chatgpt.com's partial-update script refused to start its composer
       without setHTMLUnsafe, then failed to fetch the polyfill on the PSP,
       so Send was never wired up. Its probe for native declarative partial
       updates must still see "before" and pick its own transport. */
    size_t set_html_baseline = budget.current;
    static const char set_html_page[] =
        "<!doctype html><body><div id=t><i>old</i></div><script>"
        "var t=document.getElementById('t');"
        "t.setHTMLUnsafe('<b>new</b><span>x</span>');"
        "var p=document.createElement('div');"
        "p.setHTMLUnsafe('<?start name=\"p\">before<?end>"
        "<template for=\"p\">after</template>');"
        "var d=Document.parseHTMLUnsafe('<p id=q>parsed</p>');"
        "globalThis.pocSummary=[typeof Element.prototype.setHTMLUnsafe,"
        "t.children.length,t.firstChild.tagName,t.textContent,p.textContent,"
        "d.getElementById('q').textContent].join('|');"
        "</script></body>";
    PocDocument set_html_document;
    CHECK(document_parse(&set_html_document, &budget, set_html_page,
                         strlen(set_html_page), 17));
    ScriptResult set_html_result;
    ScriptRuntime *set_html_runtime = script_runtime_create(
        &set_html_document, &budget, 4 * MIB, 1000,
        "https://example.test/set-html", &set_html_result);
    CHECK(set_html_runtime != NULL
          && strcmp(set_html_result.summary,
                    "function|2|B|newx|before|parsed") == 0);
    if (set_html_runtime != NULL
        && strcmp(set_html_result.summary,
                  "function|2|B|newx|before|parsed") != 0)
        printf("set-html summary=%s\n", set_html_result.summary);
    script_runtime_destroy(set_html_runtime);
    document_destroy(&set_html_document);
    CHECK(budget.current == set_html_baseline);

    puts("test: DOM APIs chatgpt.com calls without feature tests");
    /* Found by diffing the member calls in chatgpt.com's bundles against
       Chromium: its composer positioning calls getAnimations(), and its
       streaming renderer splits text nodes and clones/intersects ranges.
       Its frame runtime walks parentNode until null, so document's Node
       members must be null rather than missing. */
    size_t chat_api_baseline = budget.current;
    static const char chat_api_page[] =
        "<!doctype html><body><p id=p>hello world</p>"
        "<div id=r><b>a</b><i>b</i><u>c</u></div><script>"
        "var o=[],p=document.getElementById('p'),r=document.getElementById('r');"
        "o.push(p.getAnimations().length,document.getAnimations().length,"
        "typeof KeyframeEffect,typeof reportError);"
        "var tail=p.firstChild.splitText(5);"
        "o.push(p.childNodes.length,p.firstChild.data,tail.data,"
        "tail.previousSibling===p.firstChild);"
        "var g=document.createRange();"
        "g.setStartAfter(r.firstChild);g.setEndBefore(r.lastChild);"
        "var f=g.cloneContents();"
        "o.push(f.childNodes.length,f.firstChild.tagName,r.childNodes.length,"
        "g.intersectsNode(r.children[1]),g.intersectsNode(r.firstChild),"
        "g.intersectsNode(r.lastChild),g.intersectsNode(p));"
        "p.inert=true;o.push(p.hasAttribute('inert'),p.inert);"
        "var seen='';addEventListener('error',function(e){seen=e.error;});"
        "reportError('boom');o.push(seen);"
        "var a=p.animate([{opacity:0},{opacity:1}],"
        "{duration:200,delay:50,fill:'both'});"
        "var t=a.effect.getTiming(),ct=a.effect.getComputedTiming();"
        "o.push(t.delay,t.duration,t.fill,ct.endTime,ct.activeDuration,"
        "typeof a.updatePlaybackRate);"
        "a.updatePlaybackRate(2);o.push(a.playbackRate);"
        "var st=document.createElement('div').style;"
        "st.cssText='color:red;margin-top:3px';"
        "o.push(st.length,st[0],st.item(1),[...st].join(','));"
        "p.style.cssText='opacity:0.5';o.push(p.style.length,[...p.style][0]);"
        "var x=document.createElement('div');"
        "x.innerHTML='<p>ab<b>cd</b></p><p>ef</p>';document.body.appendChild(x);"
        "var cr=document.createRange();cr.setStart(x.firstChild.firstChild,1);"
        "cr.setEnd(x.lastChild.firstChild,1);var hold=document.createElement('div');"
        "hold.appendChild(cr.cloneContents());o.push(hold.innerHTML,x.innerHTML);"
        "hold.innerHTML='';hold.appendChild(cr.extractContents());"
        "o.push(hold.innerHTML,x.innerHTML,cr.collapsed,cr.startContainer===x,cr.startOffset);"
        "var up=0;for(var n=p;n!==null;n=n.parentNode)up++;"
        "o.push(up,String(document.parentElement),String(document.previousSibling),"
        "String(document.nextSibling),String(document.nodeValue),"
        "String(document.textContent),document.hasChildNodes(),"
        "p.hasChildNodes(),document.createElement('i').hasChildNodes());"
        "globalThis.pocSummary=o.join('|');"
        "</script></body>";
    PocDocument chat_api_document;
    CHECK(document_parse(&chat_api_document, &budget, chat_api_page,
                         strlen(chat_api_page), 17));
    ScriptResult chat_api_result;
    ScriptRuntime *chat_api_runtime = script_runtime_create(
        &chat_api_document, &budget, 4 * MIB, 1000,
        "https://example.test/chat-api", &chat_api_result);
    static const char chat_api_expected[] =
        "0|0|function|function|2|hello| world|true|1|I|3|"
        "true|false|false|false|true|true|boom|50|200|both|250|200|"
        "function|2|2|color|margin-top|color,margin-top|1|opacity|"
        "<p>b<b>cd</b></p><p>e</p>|<p>ab<b>cd</b></p><p>ef</p>|"
        "<p>b<b>cd</b></p><p>e</p>|<p>a</p><p>f</p>|true|true|1|"
        "4|null|null|null|null|null|true|true|false";
    CHECK(chat_api_runtime != NULL
          && strcmp(chat_api_result.summary, chat_api_expected) == 0);
    if (chat_api_runtime != NULL
        && strcmp(chat_api_result.summary, chat_api_expected) != 0)
        printf("chat-api summary=%s\n", chat_api_result.summary);
    script_runtime_destroy(chat_api_runtime);
    document_destroy(&chat_api_document);
    CHECK(budget.current == chat_api_baseline);

    puts("test: unhandled rejection text names a SyntaxError's source");
    /* chatgpt.com's startup failed on the PSP with a stackless SyntaxError
       from a deferred compile; the error's fileName/lineNumber/columnNumber
       are its only location. */
    size_t rejection_baseline = budget.current;
    static const char rejection_page[] =
        "<!doctype html><body><script>"
        "Promise.reject(Object.assign(new SyntaxError('invalid assignment'),"
        "{fileName:'https://site.test/m.js',lineNumber:3,columnNumber:14}));"
        "</script></body>";
    PocDocument rejection_document;
    CHECK(document_parse(&rejection_document, &budget, rejection_page,
                         strlen(rejection_page), 17));
    ScriptResult rejection_result;
    ScriptRuntime *rejection_runtime = script_runtime_create(
        &rejection_document, &budget, 4 * MIB, 1000,
        "https://site.test/", &rejection_result);
    CHECK(rejection_runtime != NULL);
    CHECK(script_runtime_advance(rejection_runtime, 0, 8,
                                 &rejection_result));
    if (strstr(rejection_result.last_promise_rejection,
               "\n@ https://site.test/m.js:3:14") == NULL)
        printf("rejection text=%s\n", rejection_result.last_promise_rejection);
    CHECK(strstr(rejection_result.last_promise_rejection,
                 "\n@ https://site.test/m.js:3:14") != NULL);
    script_runtime_destroy(rejection_runtime);
    document_destroy(&rejection_document);
    CHECK(budget.current == rejection_baseline);

    puts("test: form.elements lists the form's listed controls in tree order");
    /* chatgpt.com reads form.elements.namedItem() on every composer update;
       collecting it walked every descendant through script (6 ms a call on
       the host). The list is the HTML "listed elements" minus image inputs,
       including fieldset/object and form="" owners outside the form. */
    {
        size_t controls_baseline = budget.current;
        static const char controls_page[] =
            "<!doctype html><body><input form=f name=before>"
            "<form id=f><fieldset id=fs><input name=a></fieldset>"
            "<input type=image name=img><object name=o></object>"
            "<output name=out></output><div><select name=s></select></div>"
            "<form id=nested><input name=inner></form></form>"
            "<input form=f name=ext><textarea name=t2 form=f></textarea>"
            "<input name=other><script>"
            "var f=document.getElementById('f'),e=f.elements;"
            "globalThis.pocSummary=e.map(function(x){return x.name||x.tagName}).join()"
            "+'|'+e.length+'|'+(e.namedItem('s')&&e.namedItem('s').tagName)"
            "+'|'+(e.namedItem('img')===null)+'|'+Array.isArray(e)"
            "+'|'+document.getElementById('fs').elements.map(function(x){return x.name}).join();"
            "var n=document.createElement('input');n.name='late';f.appendChild(n);"
            "var c=[f.elements.length];"
            "document.querySelector('[name=other]').setAttribute('form','f');"
            "c.push(f.elements.length);n.remove();c.push(f.elements.length);"
            "c.push(f.elements===f.elements);"
            "try{f.elements.push(n)}catch(_){}c.push(f.elements.length);"
            "var d=document.createElement('form');d.appendChild(document.createElement('input'));"
            "c.push(d.elements.length);d.appendChild(document.createElement('select'));"
            "c.push(d.elements.length);"
            "globalThis.pocSummary+='|'+c.join();"
            "</script></body>";
        PocDocument controls_document;
        CHECK(document_parse(&controls_document, &budget, controls_page,
                             strlen(controls_page), 17));
        ScriptResult controls_result;
        ScriptRuntime *controls_runtime = script_runtime_create(
            &controls_document, &budget, 4 * MIB, 1000,
            "https://controls.test/", &controls_result);
        CHECK(controls_runtime != NULL);
        static const char controls_expected[] =
            "before,FIELDSET,a,o,out,s,inner,ext,t2|9|SELECT|true|true|a"
            "|10,11,10,true,10,1,2";
        if (strcmp(controls_result.summary, controls_expected) != 0)
            printf("form elements: %s\n", controls_result.summary);
        CHECK(strcmp(controls_result.summary, controls_expected) == 0);
        script_runtime_destroy(controls_runtime);
        document_destroy(&controls_document);
        CHECK(budget.current == controls_baseline);
    }

    puts("test: event paths, roots and ancestry match with and without shadow roots");
    /* Until a realm creates a shadow root, dispatch skips retargeting and
       getRootNode, contains() and the pre-insert ancestor check walk native
       parents. The same probe must answer alike on those fast paths and on
       the script walks a shadow root brings back (a detached host already
       disables them), and shadow retargeting, closed-root composedPath()
       and slots must keep working. form.elements survives class/style churn
       but not id/form/type or tree changes; adoption stamps the Attr objects
       script holds and a later one takes the adopted document. */
    {
        size_t tree_baseline = budget.current;
#define TREE_PROBE_BODY \
        "<div id=mid><p><span id=deep>t</span></p></div><form id=f>" \
        "<div id=box><input id=a name=a><select name=s></select></div>" \
        "<textarea name=t></textarea></form><form id=g></form>" \
        "<input id=ext name=ext>"
#define TREE_PROBE_SCRIPT \
        "var __probe=function(){var F=[],d=document,b=d.body;function ok(n," \
        "v){if(!v)F.push(n)}function hre(n,fn){var e=null;try{fn()}catch(x){" \
        "e=x}ok(n,e&&e.name==='HierarchyRequestError')}" \
        "var mid=d.getElementById('mid'),deep=d.getElementById('deep')," \
        "f=d.getElementById('f'),g=d.getElementById('g');" \
        "var x=d.createElement('div'),y=d.createElement('span');x.append(y);" \
        "var fr=d.createDocumentFragment(),t=d.createTextNode('t');" \
        "fr.append(t);var tpl=d.createElement('template');tpl.innerHTML='<i>" \
        "a</i>';var loose=d.createElement('i'),inner=d.createElement('b')," \
        "outer=d.createElement('div');loose.append(inner);" \
        "loose.__tilefinchDetachedParent=outer;ok('g1'," \
        "deep.getRootNode()===d);ok('g2'," \
        "d.documentElement.getRootNode()===d);ok('g3',d.getRootNode()===d);" \
        "ok('g4',y.getRootNode()===x&&x.getRootNode()===x);ok('g5'," \
        "t.getRootNode()===fr&&fr.getRootNode()===fr);ok('g6'," \
        "tpl.content.firstChild.getRootNode()===tpl.content);ok('g7'," \
        "inner.getRootNode()===outer&&loose.getRootNode()===outer);ok('g8'," \
        "deep.getRootNode({composed:true})===d&&y.getRootNode({composed:true}" \
        ")===x);ok('c1',b.contains(deep)&&mid.contains(deep)&&deep.contains(d" \
        "eep));ok('c2',!deep.contains(mid)&&!b.contains(null)&&!b.contains(y)" \
        ");ok('c3',x.contains(y)&&!y.contains(x));ok('c4'," \
        "outer.contains(inner)&&!inner.contains(outer));ok('c5'," \
        "deep.parentNode.contains(deep.firstChild)&&!tpl.contains(tpl.content" \
        ".firstChild));hre('h1',function(){b.appendChild(b)});hre('h2'," \
        "function(){deep.appendChild(mid)});hre('h3',function(){" \
        "y.appendChild(x)});hre('h4',function(){inner.appendChild(outer)});" \
        "hre('h5',function(){deep.insertBefore(mid,null)});hre('h6'," \
        "function(){fr.appendChild(fr)});hre('h7',function(){deep.append(b)}" \
        ");ok('h8',deep.parentNode===mid.firstElementChild||mid.contains(deep" \
        "));var z=d.createElement('em');x.appendChild(z);" \
        "y.appendChild(d.createElement('u'));deep.appendChild(z);ok('h9'," \
        "z.parentNode===deep&&x.childNodes.length===1);" \
        "var w=d.createElement('q');inner.appendChild(w);ok('h10'," \
        "w.parentNode===inner);loose.__tilefinchDetachedParent=null;ok('g9'," \
        "inner.getRootNode()===loose);loose.__tilefinchDetachedParent=outer;" \
        "var log=[],other=d.createElement('a');function L(n){" \
        "return function(e){log.push(n+(e.target===deep?'':'!t')+(e.relatedTa" \
        "rget===other?'':'!r')+(e.composedPath().length===(n==='w'?7:7)?'':'!" \
        "p'+e.composedPath().length))}}[[window,'w'],[d,'d'],[b,'b'],[mid," \
        "'m'],[deep,'x']].forEach(function(p){" \
        "p[0].addEventListener('mouseover',L(p[1]+'c'),true);" \
        "p[0].addEventListener('mouseover',L(p[1]),false)});" \
        "var ev=new MouseEvent('mouseover',{bubbles:true,composed:true," \
        "relatedTarget:other});deep.dispatchEvent(ev);ok('e1'," \
        "log.join()==='wc,dc,bc,mc,xc,x,m,b,d,w');ok('e2'," \
        "ev.target===deep&&ev.composedPath().length===0&&ev.relatedTarget===o" \
        "ther);var seen=[];x.addEventListener('ping',function(e){" \
        "seen.push(e.target===y,e.composedPath().length,e.currentTarget===x)}" \
        ");y.dispatchEvent(new Event('ping',{bubbles:true}));ok('e3'," \
        "seen.join()==='true,2,true');var p3=[];" \
        "outer.addEventListener('pong',function(e){p3.push(e.target===inner," \
        "e.composedPath().length)});inner.dispatchEvent(new Event('pong',{" \
        "bubbles:true}));ok('e4',p3.join()==='true,3');var E=f.elements," \
        "ext=d.getElementById('ext'),a=d.getElementById('a');a.className='k';" \
        "a.style.color='red';a.setAttribute('aria-label','q');" \
        "a.setAttribute('data-x','1');ok('f1',f.elements===E&&E.length===3);" \
        "a.name='renamed';ok('f2',f.elements.namedItem('renamed')===a);" \
        "ext.setAttribute('form','f');ok('f3'," \
        "f.elements.length===4&&f.elements[3]===ext);f.id='f2';ok('f4'," \
        "f.elements.length===3);f.id='f';ok('f5',f.elements.length===4);" \
        "ext.removeAttribute('form');ok('f6',f.elements.length===3);" \
        "a.type='image';ok('f7',f.elements.length===2);a.type='text';ok('f8'," \
        "f.elements.length===3&&f.elements[0]===a);g.appendChild(a);ok('f9'," \
        "f.elements.length===2&&g.elements[0]===a);f.prepend(a);ok('f10'," \
        "f.elements[0]===a&&g.elements.length===0);" \
        "d.getElementById('box').textContent='';ok('f11'," \
        "f.elements.length===2);var el=d.createElement('p');" \
        "el.setAttribute('a','1');el.setAttribute('b','2');" \
        "var kid=d.createElement('i');kid.setAttribute('c','3');" \
        "el.append(kid);var A=el.getAttributeNode('a')," \
        "C=kid.getAttributeNode('c'),nd=d.implementation.createHTMLDocument('" \
        "');nd.adoptNode(el);ok('a1',el.ownerDocument===nd&&kid.ownerDocument" \
        "===nd&&A.ownerDocument===nd&&C.ownerDocument===nd);" \
        "var B=el.getAttributeNode('b');ok('a2'," \
        "B.ownerDocument===nd&&el.attributes.length===2);" \
        "el.removeAttribute('a');ok('a3'," \
        "A.ownerElement===null&&A.ownerDocument===nd);d.adoptNode(el);" \
        "ok('a4',el.ownerDocument===d&&B.ownerDocument===d&&A.ownerDocument==" \
        "=nd&&kid.getAttributeNode('c').ownerDocument===d);" \
        "el.removeAttribute('b');ok('a5'," \
        "B.ownerDocument===d&&el.attributes.length===0);" \
        "tpl.innerHTML='<b x=1></b>';var bb=tpl.content.firstChild," \
        "X=bb.getAttributeNode('x');var od=bb.ownerDocument;ok('a6'," \
        "od!==d&&X.ownerDocument===od&&tpl.content.firstChild.getAttributeNod" \
        "e('x')===X);bb.removeAttribute('x');ok('a7',X.ownerDocument===od);" \
        "var leaf=d.createElement('i'),top=leaf;for(var i=0;i<300;i++){" \
        "var n=d.createElement('i');n.appendChild(top);top=n}var dh=null;try{" \
        "leaf.appendChild(d.createElement('b'))}catch(e){dh=e.name}ok('h11'," \
        "dh==='HierarchyRequestError');return F.length?'FAIL:'+F.join():'OK'}" \
        ";"
#define TREE_SHADOW_SCRIPT \
        "var __shadow=function(){var F=[],d=document,b=d.body;function ok(n," \
        "v){if(!v)F.push(n)}var host=d.createElement('div');b.append(host);" \
        "var root=host.attachShadow({mode:'open'})," \
        "inner=d.createElement('span');root.append(inner);ok('s1'," \
        "inner.getRootNode()===root&&root.getRootNode()===root&&inner.getRoot" \
        "Node({composed:true})===d&&host.getRootNode()===d);ok('s2'," \
        "!host.contains(inner));var log=[];function L(n){return function(e){" \
        "log.push(n+':'+(e.target===inner?'i':e.target===host?'h':'?')+e.comp" \
        "osedPath().length)}}inner.addEventListener('hit',L('in'));" \
        "root.addEventListener('hit',L('r'));host.addEventListener('hit'," \
        "L('h'));d.addEventListener('hit',L('d'));" \
        "inner.dispatchEvent(new Event('hit',{bubbles:true,composed:true}));" \
        "ok('s3',log.join()==='in:i7,r:i7,h:h7,d:h7');log=[];" \
        "inner.dispatchEvent(new Event('hit',{bubbles:true}));ok('s4'," \
        "log.join()==='in:i2,r:i2');var h2=d.createElement('div');" \
        "b.append(h2);var cr=h2.attachShadow({mode:'closed'})," \
        "in2=d.createElement('b');cr.append(in2);var l2=[];" \
        "in2.addEventListener('hit',function(e){" \
        "l2.push('in:'+(e.target===in2)+e.composedPath().length)});" \
        "d.addEventListener('hit',function(e){" \
        "if(e.target===h2)l2.push('d:'+e.composedPath().length+(e.composedPat" \
        "h().indexOf(in2)<0))});in2.dispatchEvent(new Event('hit',{" \
        "bubbles:true,composed:true}));ok('s5',l2.join()==='in:true7," \
        "d:5true');var h3=d.createElement('div'),light=d.createElement('i');" \
        "h3.append(light);b.append(h3);var r3=h3.attachShadow({mode:'open'});" \
        "r3.innerHTML='<p><slot></slot></p>';" \
        "var slot=r3.querySelector('slot'),l3=[];slot.addEventListener('hit'," \
        "function(e){l3.push('slot:'+(e.target===light))});" \
        "h3.addEventListener('hit',function(e){" \
        "l3.push('h:'+(e.target===light)+e.composedPath().length)});" \
        "light.dispatchEvent(new Event('hit',{bubbles:true}));ok('s6'," \
        "l3.join()==='slot:true,h:true9'&&light.assignedSlot===slot);" \
        "var other=d.createElement('a'),rt=[];" \
        "host.addEventListener('mouseover',function(e){" \
        "rt.push(e.target===host,e.relatedTarget===other)});" \
        "inner.dispatchEvent(new MouseEvent('mouseover',{bubbles:true," \
        "composed:true,relatedTarget:other}));ok('s7',rt.join()==='true," \
        "true');var x=d.createElement('div'),y=d.createElement('i');" \
        "x.append(y);var e3=null;try{y.appendChild(x)}catch(e){e3=e.name}" \
        "ok('s8',e3==='HierarchyRequestError');" \
        "return F.length?'FAIL:'+F.join():'OK'};"
        static const char *const tree_pages[] = {
            "<!doctype html><html><body>" TREE_PROBE_BODY "<script>"
            TREE_PROBE_SCRIPT "globalThis.pocSummary=__probe();"
            "</script></body></html>",
            "<!doctype html><html><body>" TREE_PROBE_BODY "<script>"
            TREE_PROBE_SCRIPT TREE_SHADOW_SCRIPT
            "document.createElement('div').attachShadow({mode:'open'});"
            "globalThis.pocSummary=__probe()+'|'+__shadow();"
            "</script></body></html>",
        };
#undef TREE_PROBE_BODY
#undef TREE_PROBE_SCRIPT
#undef TREE_SHADOW_SCRIPT
        static const char *const tree_expected[] = {"OK", "OK|OK"};
        for (size_t i = 0; i < 2; i++) {
            PocDocument tree_document;
            CHECK(document_parse(&tree_document, &budget, tree_pages[i],
                                 strlen(tree_pages[i]), 17));
            ScriptResult tree_result;
            ScriptRuntime *tree_runtime = script_runtime_create(
                &tree_document, &budget, 4 * MIB, 1000,
                "https://tree.test/", &tree_result);
            CHECK(tree_runtime != NULL);
            if (strcmp(tree_result.summary, tree_expected[i]) != 0)
                printf("tree probe %zu: %s %s\n", i, tree_result.summary,
                       tree_result.error);
            CHECK(strcmp(tree_result.summary, tree_expected[i]) == 0);
            script_runtime_destroy(tree_runtime);
            document_destroy(&tree_document);
        }
        CHECK(budget.current == tree_baseline);
    }

    puts("test: mutation delivery survives observer-backed Promise polyfills");
    {
        size_t polyfill_baseline = budget.current;
        static const char polyfill_page[] =
            "<!doctype html><body><script>"
            "var signal=document.createTextNode('0'),queued=[];"
            "var observer=new MutationObserver(function(){"
            "var jobs=queued.splice(0);jobs.forEach(function(fn){fn()})});"
            "observer.observe(signal,{characterData:true});"
            "globalThis.Promise={resolve:function(){return{then:function(fn){"
            "queued.push(fn);signal.data=signal.data==='0'?'1':'0'}}}};"
            "Promise.resolve().then(function(){pocSummary='delivered';"
            "observer.disconnect()});"
            "</script></body>";
        PocDocument polyfill_document;
        CHECK(document_parse(&polyfill_document, &budget, polyfill_page,
                             strlen(polyfill_page), 17));
        ScriptResult polyfill_result;
        ScriptRuntime *polyfill_runtime = script_runtime_create(
            &polyfill_document, &budget, 4 * MIB, 1000,
            "https://polyfill.test/", &polyfill_result);
        CHECK(polyfill_runtime != NULL);
        for (size_t i = 0; i < 4 && strcmp(polyfill_result.summary,
                                         "delivered") != 0; i++)
            CHECK(script_runtime_advance(polyfill_runtime, 16, 64,
                                         &polyfill_result));
        CHECK(strcmp(polyfill_result.summary, "delivered") == 0);
        script_runtime_destroy(polyfill_runtime);
        document_destroy(&polyfill_document);
        CHECK(budget.current == polyfill_baseline);
    }

    puts("test: transient mutation registrations end at every delivery");
    /* DOM "notify mutation observers" removes every observer's transient
       registrations, including observers with no records. Kept, they piled
       up (64 per observer) on chatgpt.com and every attribute write walked
       the ancestors once per root: ~840 us a setAttribute on the host. */
    {
        size_t transient_baseline = budget.current;
        static const char transient_page[] =
            "<!doctype html><body><div id=x><p id=c></p></div><script>"
            "var log=[],x=document.getElementById('x'),c=document.getElementById('c');"
            "new MutationObserver(function(r){log.push('A'+r.length)})"
            ".observe(x,{attributes:true,subtree:true});"
            "new MutationObserver(function(r){log.push('B'+r.length)})"
            ".observe(x,{childList:true});"
            "x.removeChild(c);"
            "setTimeout(function(){c.setAttribute('late','1');"
            "setTimeout(function(){globalThis.pocSummary=log.join()},0)},0);"
            "</script></body>";
        PocDocument transient_document;
        CHECK(document_parse(&transient_document, &budget, transient_page,
                             strlen(transient_page), 17));
        ScriptResult transient_result;
        ScriptRuntime *transient_runtime = script_runtime_create(
            &transient_document, &budget, 4 * MIB, 1000,
            "https://transient.test/", &transient_result);
        CHECK(transient_runtime != NULL);
        for (size_t turn = 0; turn < 8u; turn++)
            CHECK(script_runtime_advance(transient_runtime, 1, 8,
                                         &transient_result));
        if (strcmp(transient_result.summary, "B1") != 0)
            printf("transient registrations: %s\n", transient_result.summary);
        CHECK(strcmp(transient_result.summary, "B1") == 0);
        script_runtime_destroy(transient_runtime);
        document_destroy(&transient_document);
        CHECK(budget.current == transient_baseline);
    }

    puts("test: microtasks wait for the script stack to empty");
    /* chatgpt.com's signals engine threw "Signals cannot be changed during a
       computation, render, or adoption frame" because a host path reached
       from its render drained the microtask queue mid-render. HTML runs the
       checkpoint only once the JavaScript stack is empty. */
    {
        size_t order_baseline = budget.current;
        static const char order_page[] =
            "<!doctype html><body><button id=b>b</button><input id=i>"
            "<script>"
            "var o=[],b=document.getElementById('b'),i=document.getElementById('i');"
            "queueMicrotask(()=>o.push('m1'));"
            "b.addEventListener('click',()=>o.push('click'));"
            "i.addEventListener('focus',()=>o.push('focus'));"
            "b.click();i.focus();"
            "Promise.resolve().then(()=>o.push('m2'));"
            "b.dispatchEvent(new Event('click'));"
            "o.push('end');"
            "setTimeout(()=>{globalThis.pocSummary=o.join()},0);"
            "</script></body>";
        PocDocument order_document;
        CHECK(document_parse(&order_document, &budget, order_page,
                             strlen(order_page), 17));
        ScriptResult order_result;
        ScriptRuntime *order_runtime = script_runtime_create(
            &order_document, &budget, 4 * MIB, 1000,
            "https://order.test/", &order_result);
        CHECK(order_runtime != NULL);
        for (size_t turn = 0; turn < 8u; turn++)
            CHECK(script_runtime_advance(order_runtime, 1, 8,
                                         &order_result));
        static const char order_expected[] = "click,focus,click,end,m1,m2";
        if (strcmp(order_result.summary, order_expected) != 0)
            printf("microtask order: %s\n", order_result.summary);
        CHECK(strcmp(order_result.summary, order_expected) == 0);
        script_runtime_destroy(order_runtime);
        document_destroy(&order_document);
        CHECK(budget.current == order_baseline);
    }

    puts("test: the page heap grows under demand and returns what it frees");
    /* A realm's configured heap is a floor, not a ceiling: on the PSP
       chatgpt.com's client needs ~12 MB of a 5 MB (+4 MB boot) realm to
       finish starting. Growth stops where the page Budget would lose its
       work reserve or at the ceiling, and collections give it back. */
    {
        static const char grow_page[] =
            "<!doctype html><body><script>"
            "globalThis.hold=[];globalThis.fill=(n)=>{try{"
            "for(let i=0;i<n;i++)hold.push(new ArrayBuffer(256*1024));"
            "return 'ok'}catch(e){return String(e)}};"
            "globalThis.pocSummary='ready';</script></body>";
        const struct {
            size_t occupied;   /* Budget taken by other page work */
            size_t buffers;    /* 256 KiB buffers the page retains */
            const char *expected;
        } cases[] = {
            {0u, 16u, "ok"},                         /* 4 MiB: grows */
            {0u, 40u, "InternalError: out of memory"}, /* past ceiling */
            {6u * MIB, 24u, "InternalError: out of memory"}, /* reserve */
            {9u * MIB, 16u, "ok"}, /* held by a cache that gives way */
        };
        for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
            size_t grow_baseline = budget.current;
            void *occupied = cases[c].occupied == 0 ? NULL
                : budget_malloc(&budget, cases[c].occupied);
            CHECK(cases[c].occupied == 0 || occupied != NULL);
            if (c == 3) {
                grow_test_cache = occupied;
                grow_test_budget = &budget;
                occupied = NULL;
                budget_set_reclaim_hook(&budget, grow_test_reclaim, NULL);
            }
            PocDocument grow_document;
            CHECK(document_parse(&grow_document, &budget, grow_page,
                                 strlen(grow_page), 17));
            ScriptResult grow_result;
            ScriptRuntime *grow_runtime = script_runtime_create(
                &grow_document, &budget, 2 * MIB + 64 * 1024, 1000,
                "https://grow.test/", &grow_result);
            CHECK(grow_runtime != NULL);
            size_t reserve = (budget.limit - grow_baseline) / 5u;
            script_runtime_enable_heap_growth(grow_runtime, 8 * MIB,
                                              reserve);
            /* Refusal decisions see the growable headroom, collection
               triggers only the room under the current limit. */
            CHECK(c == 2 || c == 3
                  || script_runtime_heap_available(grow_runtime)
                         > script_runtime_heap_remaining(grow_runtime) + MIB);
            char call[64];
            snprintf(call, sizeof(call), "pocSummary=fill(%zu)",
                     cases[c].buffers);
            CHECK(script_runtime_evaluate_diagnostic(
                grow_runtime, call, "<grow>", &grow_result));
            ScriptHeapGrowth growth;
            script_runtime_heap_growth(grow_runtime, &growth);
            if (strcmp(grow_result.summary, cases[c].expected) != 0
                || growth.limit > 8 * MIB)
                printf("heap growth case %zu: %s limit=%zu raises=%zu "
                       "refusals=%zu free=%zu\n", c, grow_result.summary,
                       growth.limit, growth.raises, growth.refusals,
                       budget_remaining(&budget));
            CHECK(strcmp(grow_result.summary, cases[c].expected) == 0);
            CHECK(growth.limit <= 8 * MIB);
            CHECK(c != 0 || (growth.raises != 0 && growth.limit > 4 * MIB));
            CHECK(c == 0 || c == 3 || growth.refusals != 0);
            CHECK(c != 3 || (grow_test_cache == NULL && growth.raises != 0));
            /* Growth never spends the reserve; allocator bookkeeping for
               the admitted blocks may take a little of it. */
            if (budget_remaining(&budget) + 128u * 1024u < reserve)
                printf("heap growth case %zu reserve: free=%zu reserve=%zu "
                       "limit=%zu budget=%zu\n", c,
                       budget_remaining(&budget), reserve, growth.limit,
                       budget.limit);
            CHECK(budget_remaining(&budget) + 128u * 1024u >= reserve);
            CHECK(c != 2 || growth.raises != 0);
            if (c == 0) {
                /* Dropped: later collections return the growth. The
                   returned limit keeps GC pacing headroom over the live
                   bootstrap, so it is judged against the 4 MiB the page
                   held rather than a fixed distance above the floor. */
                size_t peak_limit = growth.limit;
                CHECK(script_runtime_evaluate_diagnostic(
                    grow_runtime, "hold.length=0;pocSummary='dropped'",
                    "<drop>", &grow_result));
                for (size_t turn = 0; turn < 600u; turn++)
                    CHECK(script_runtime_advance(grow_runtime, 1, 4,
                                                 &grow_result));
                script_runtime_heap_growth(grow_runtime, &growth);
                bool returned = growth.returns != 0
                    && growth.limit <= peak_limit - 2u * MIB
                    && growth.limit <= growth.floor + 2u * MIB;
                if (!returned)
                    printf("heap growth return: limit=%zu peak=%zu "
                           "floor=%zu returns=%zu\n", growth.limit,
                           peak_limit, growth.floor, growth.returns);
                CHECK(returned);
            }
            script_runtime_destroy(grow_runtime);
            document_destroy(&grow_document);
            budget_free(&budget, occupied);
            budget_set_reclaim_hook(&budget, NULL, NULL);
            budget_free(&budget, grow_test_cache);
            grow_test_cache = NULL;
            CHECK(budget.current == grow_baseline);
        }
    }

    puts("test: heap growth counts headroom the realm already holds");
    /* Unused headroom under the current limit can still be drawn from the
       Budget after a raise. A request larger than that headroom must not
       be admitted merely because the remainder fits the spare memory: the
       whole request would then dig into the page reserve. */
    {
        static const char held_page[] =
            "<!doctype html><body><script>"
            "globalThis.take=(n)=>{try{globalThis.big=new ArrayBuffer(n);"
            "return 'ok'}catch(e){return String(e)}};"
            "globalThis.pocSummary='ready';</script></body>";
        size_t held_baseline = budget.current;
        PocDocument held_document;
        CHECK(document_parse(&held_document, &budget, held_page,
                             strlen(held_page), 17));
        ScriptResult held_result;
        ScriptRuntime *held_runtime = script_runtime_create(
            &held_document, &budget, 3 * MIB + 64 * 1024, 1000,
            "https://held.test/", &held_result);
        CHECK(held_runtime != NULL);
        size_t headroom = script_runtime_heap_remaining(held_runtime);
        size_t reserve = budget_remaining(&budget) - MIB;
        CHECK(headroom > MIB && budget_remaining(&budget) > 2u * MIB);
        script_runtime_enable_heap_growth(held_runtime, 8 * MIB, reserve);
        char call[64];
        snprintf(call, sizeof(call), "pocSummary=take(%zu)",
                 headroom + 512u * 1024u);
        CHECK(script_runtime_evaluate_diagnostic(
            held_runtime, call, "<held>", &held_result));
        if (budget_remaining(&budget) + 64u * 1024u < reserve)
            printf("held headroom: %s free=%zu reserve=%zu headroom=%zu\n",
                   held_result.summary, budget_remaining(&budget), reserve,
                   headroom);
        CHECK(budget_remaining(&budget) + 64u * 1024u >= reserve);
        script_runtime_destroy(held_runtime);
        document_destroy(&held_document);
        CHECK(budget.current == held_baseline);
    }

    puts("test: queries and tree walkers are not truncated at 128 nodes");
    /* chatgpt.com's partial-update polyfill finds the answer's
       <?start name=...> markers with a comment TreeWalker over the whole
       document; querySelectorAll and TreeWalker stopped at 128 results, so
       the streamed answer was never applied. */
    size_t walk_baseline = budget.current;
    char walk_page[16384];
    size_t walk_length = (size_t) snprintf(
        walk_page, sizeof(walk_page), "%s", "<!doctype html><body>");
    for (int i = 0; i < 300; i++)
        walk_length += (size_t) snprintf(
            walk_page + walk_length, sizeof(walk_page) - walk_length,
            "<div><!--c%d--></div>", i);
    walk_length += (size_t) snprintf(
        walk_page + walk_length, sizeof(walk_page) - walk_length, "%s",
        "<script>var w=document.createTreeWalker(document,128),c=0,last='';"
        "while(w.nextNode()){c++;last=w.currentNode.nodeValue}"
        "globalThis.pocSummary=document.querySelectorAll('div').length+'|'"
        "+c+'|'+last;</script></body>");
    CHECK(walk_length < sizeof(walk_page));
    PocDocument walk_document;
    CHECK(document_parse(&walk_document, &budget, walk_page, walk_length, 17));
    ScriptResult walk_result;
    ScriptRuntime *walk_runtime = script_runtime_create(
        &walk_document, &budget, 4 * MIB, 1000,
        "https://example.test/walk", &walk_result);
    CHECK(walk_runtime != NULL
          && strcmp(walk_result.summary, "300|300|c299") == 0);
    if (walk_runtime != NULL
        && strcmp(walk_result.summary, "300|300|c299") != 0)
        printf("walk summary=%s\n", walk_result.summary);
    script_runtime_destroy(walk_runtime);
    document_destroy(&walk_document);
    CHECK(budget.current == walk_baseline);

    puts("test: NodeFilter, TreeWalker and NodeIterator follow the DOM standard");
    /* fixtures/dom-traversal.html asserts filters (function and
       acceptNode), whatToShow, FILTER_REJECT vs FILTER_SKIP, live walking
       under mutation, NodeIterator reference adjustment on removal, the
       document root (nodes outside <html>), and 5,000-node walks. */
    size_t traversal_baseline = budget.current;
    FILE *traversal_file = fopen(
        TILEFINCH_TEST_SOURCE_DIR "/fixtures/dom-traversal.html", "rb");
    char *traversal_page = NULL;
    size_t traversal_length = 0;
    if (traversal_file != NULL) {
        traversal_page = malloc(64 * 1024);
        if (traversal_page != NULL)
            traversal_length = fread(traversal_page, 1, 64 * 1024,
                                     traversal_file);
        fclose(traversal_file);
    }
    CHECK(traversal_page != NULL && traversal_length > 0
          && traversal_length < 64 * 1024);
    PocDocument traversal_document;
    bool traversal_parsed = traversal_page != NULL
        && document_parse(&traversal_document, &budget, traversal_page,
                          traversal_length, 4096);
    free(traversal_page);
    CHECK(traversal_parsed);
    ScriptResult traversal_result;
    ScriptRuntime *traversal_runtime = !traversal_parsed ? NULL
        : script_runtime_create(&traversal_document, &budget, 8 * MIB, 5000,
                                "https://example.test/traversal",
                                &traversal_result);
    bool traversal_ok = traversal_runtime != NULL
        && strcmp(traversal_result.summary, "traversal-ok") == 0;
    if (!traversal_ok)
        printf("traversal summary=%s error=%s\n",
               traversal_runtime != NULL ? traversal_result.summary : "",
               traversal_runtime != NULL ? traversal_result.error : "");
    CHECK(traversal_ok);
    script_runtime_destroy(traversal_runtime);
    if (traversal_parsed) document_destroy(&traversal_document);
    CHECK(budget.current == traversal_baseline);

    puts("test: a realm's heap limit grows in bounded steps");
    size_t grow_baseline = budget.current;
    static const char grow_page[] = "<!doctype html><p>x</p>";
    PocDocument grow_document;
    CHECK(document_parse(&grow_document, &budget, grow_page,
                         strlen(grow_page), 17));
    ScriptResult grow_result;
    ScriptRuntime *grow_runtime = script_runtime_create(
        &grow_document, &budget, 4 * MIB, 1000,
        "https://example.test/grow", &grow_result);
    CHECK(grow_runtime != NULL);
    size_t grow_before = script_runtime_heap_remaining(grow_runtime);
    CHECK(script_runtime_grow_heap_limit(grow_runtime, MIB, 5 * MIB)
          && script_runtime_heap_remaining(grow_runtime)
                 >= grow_before + MIB - 64u * 1024u);
    CHECK(!script_runtime_grow_heap_limit(grow_runtime, MIB, 5 * MIB));
    script_runtime_destroy(grow_runtime);
    document_destroy(&grow_document);
    CHECK(budget.current == grow_baseline);

    puts("test: deterministic clock advances during synchronous JavaScript");
    size_t deterministic_clock_baseline = budget.current;
    static const char deterministic_clock_page[] =
        "<!doctype html><html><body><script>"
        "const started=Date.now();let iterations=0;"
        "while(Date.now()-started<5)iterations++;"
        "const elapsed=Date.now()-started;"
        "const performanceStarted=performance.now();let performanceIterations=0;"
        "while(performance.now()-performanceStarted<5)performanceIterations++;"
        "const performanceElapsed=performance.now()-performanceStarted;"
        "const afterPerformanceDate=Date.now();"
        "globalThis.pocSummary=(elapsed===6&&performanceStarted===0"
        "&&performanceElapsed===6&&afterPerformanceDate-started===7"
        "&&iterations===4&&performanceIterations===4)"
        "?'clock-advanced':'clock-frozen';"
        "</script></body></html>";
    PocDocument deterministic_clock_document;
    CHECK(document_parse(&deterministic_clock_document, &budget,
                         deterministic_clock_page,
                         strlen(deterministic_clock_page), 17));
    ScriptResult deterministic_clock_result;
    script_runtime_configure_deterministic_replay(true, 42);
    bool deterministic_clock_ok = scripts_run_document_at(
        &deterministic_clock_document, &budget, 4 * MIB, 1000,
        "https://clock-loop.test/", &deterministic_clock_result);
    script_runtime_configure_deterministic_replay(false, 1);
    CHECK(deterministic_clock_ok
          && deterministic_clock_result.success
          && deterministic_clock_result.date_now_calls > 2
          && deterministic_clock_result.performance_now_calls >= 1
          && strcmp(deterministic_clock_result.summary,
                    "clock-advanced") == 0);
    document_destroy(&deterministic_clock_document);
    CHECK(budget.current == deterministic_clock_baseline);

    puts("test: ordinary high-resolution time is reduced for non-isolated pages");
    size_t reduced_clock_baseline = budget.current;
    static const char reduced_clock_page[] =
        "<!doctype html><html><body><script>"
        "let aligned=true,monotonic=true,last=performance.now();"
        "for(let i=0;i<512;i++){const value=performance.now(),units=value*10;"
        "if(Math.abs(units-Math.round(units))>1e-7)aligned=false;"
        "if(value<last)monotonic=false;last=value;}"
        "globalThis.pocSummary=aligned&&monotonic"
        "&&globalThis.crossOriginIsolated===false"
        "?'REDUCED-CLOCK-OK':'REDUCED-CLOCK-FAILED';"
        "</script></body></html>";
    PocDocument reduced_clock_document;
    CHECK(document_parse(&reduced_clock_document, &budget,
                         reduced_clock_page,
                         strlen(reduced_clock_page), 17));
    ScriptResult reduced_clock_result;
    CHECK(scripts_run_document_at(
              &reduced_clock_document, &budget, 4 * MIB, 1000,
              "https://clock-precision.test/", &reduced_clock_result)
          && reduced_clock_result.success
          && strcmp(reduced_clock_result.summary,
                    "REDUCED-CLOCK-OK") == 0);
    document_destroy(&reduced_clock_document);
    CHECK(budget.current == reduced_clock_baseline);

    puts("test: WebAssembly exported memory stays coherent across calls");
    size_t wasm_memory_baseline = budget.current;
    static const char wasm_memory_page[] =
        "<!doctype html><html><body><script>"
        "const bytes=Uint8Array.from(["
        "0,97,115,109,1,0,0,0,1,11,2,96,1,127,1,127,96,2,127,127,0,"
        "3,3,2,0,1,5,4,1,1,1,2,7,25,3,6,109,101,109,111,114,121,2,0,"
        "4,108,111,97,100,0,0,5,115,116,111,114,101,0,1,10,19,2,7,0,"
        "32,0,45,0,0,11,9,0,32,0,32,1,58,0,0,11]);"
        "const invalid=Uint8Array.from([0,97,115,109,0,0,0,0]),"
        "syncModule=new WebAssembly.Module(bytes),"
        "shape=WebAssembly.validate(bytes)&&!WebAssembly.validate(invalid)"
        "&&syncModule instanceof WebAssembly.Module"
        "&&Object.prototype.toString.call(syncModule)==='[object WebAssembly.Module]'"
        "&&Object.prototype.toString.call(WebAssembly)==='[object WebAssembly]';"
        "Promise.all([WebAssembly.compile(bytes),"
        "WebAssembly.instantiate(syncModule),WebAssembly.instantiate(bytes),"
        "WebAssembly.compile(invalid).then(()=>false,"
        "error=>error instanceof WebAssembly.CompileError)]).then(values=>{"
        "const compiled=values[0],instance=values[1],pair=values[2],"
        "memory=new Uint8Array(instance.exports.memory.buffer);"
        "memory[9]=42;const fromScript=instance.exports.load(9);"
        "instance.exports.store(10,77);"
        "const storedBeforeGrow=memory[10];"
        "const oldBuffer=instance.exports.memory.buffer,oldPages=instance.exports.memory.grow(1),"
        "grown=instance.exports.memory.buffer;"
        "const api=shape&&compiled instanceof WebAssembly.Module"
        "&&instance instanceof WebAssembly.Instance"
        "&&instance.exports.memory instanceof WebAssembly.Memory"
        "&&oldPages===1&&oldBuffer.byteLength===0&&grown.byteLength===131072"
        "&&pair.module instanceof WebAssembly.Module"
        "&&pair.instance instanceof WebAssembly.Instance&&values[3];"
        "globalThis.pocSummary=api&&fromScript===42&&storedBeforeGrow===77"
        "?'WASM-MEMORY-COHERENT':'WASM-MEMORY-STALE';"
        "},error=>{globalThis.pocSummary='WASM-MEMORY-ERROR:'+error;});"
        "</script></body></html>";
    PocDocument wasm_memory_document;
    CHECK(document_parse(&wasm_memory_document, &budget,
                         wasm_memory_page, strlen(wasm_memory_page), 17));
    ScriptResult wasm_memory_result;
    CHECK(scripts_run_document_at(
              &wasm_memory_document, &budget, 8 * MIB, 2000,
              "https://wasm-memory.test/", &wasm_memory_result)
          && wasm_memory_result.success
          && strcmp(wasm_memory_result.summary,
                    "WASM-MEMORY-COHERENT") == 0);
    document_destroy(&wasm_memory_document);
    CHECK(budget.current == wasm_memory_baseline);

    puts("test: WebAssembly links each Instance from one load and reflects from the Module");
    size_t wasm_link_baseline = budget.current;
    /* Hand-assembled: import env.f: () -> i32; export call: () -> i32 which
       returns f(). Two instances of one Module bind different imports, and
       Module.imports/exports answer from the descriptors captured at
       compile time (no load), so they must agree before and after
       instantiation. */
    static const char wasm_link_page[] =
        "<!doctype html><html><body><script>"
        "const bytes=Uint8Array.from([0,97,115,109,1,0,0,0,1,5,1,96,0,1,127,"
        "2,9,1,3,101,110,118,1,102,0,0,3,2,1,0,7,8,1,4,99,97,108,108,0,1,"
        "10,6,1,4,0,16,0,11]);"
        "const module=new WebAssembly.Module(bytes),"
        "imports=WebAssembly.Module.imports(module),"
        "exports=WebAssembly.Module.exports(module);"
        "const a=new WebAssembly.Instance(module,{env:{f:()=>7}}),"
        "b=new WebAssembly.Instance(module,{env:{f:()=>42}});"
        "const again=WebAssembly.Module.imports(module);"
        "let missing='none';"
        "try{new WebAssembly.Instance(module,{});}catch(e){missing=e.constructor.name;}"
        "globalThis.pocSummary=[imports.length===1&&imports[0].module==='env'"
        "&&imports[0].name==='f'&&imports[0].kind==='function',"
        "exports.length===1&&exports[0].name==='call'&&exports[0].kind==='function',"
        "a.exports.call(),b.exports.call(),a.exports.call(),"
        "again.length===1&&again[0].name==='f',missing].join(',');"
        "</script></body></html>";
    PocDocument wasm_link_document;
    CHECK(document_parse(&wasm_link_document, &budget,
                         wasm_link_page, strlen(wasm_link_page), 17));
    ScriptResult wasm_link_result;
    CHECK(scripts_run_document_at(
              &wasm_link_document, &budget, 6 * MIB, 2000,
              "https://wasm-link.test/", &wasm_link_result)
          && wasm_link_result.success
          && strcmp(wasm_link_result.summary,
                    "true,true,7,42,7,true,LinkError") == 0);
    document_destroy(&wasm_link_document);
    CHECK(budget.current == wasm_link_baseline);

    puts("test: frame scripts share live bindings, not copied values");
    const size_t frame_binding_baseline = budget.current;
    const char frame_binding_page[] =
        "<!doctype html><html><body><script>"
        "const bindingFrame=document.createElement('iframe');"
        "const detachedNull=bindingFrame.contentWindow===null;"
        "let refusedFrames=0;const refused=[];"
        /* Host-only: the next 20 frame realm setups fail part way. */
        "__tilefinchRefuseFrameSetups(20);"
        "try{for(let i=0;i<20;i++){try{const frame=document.createElement("
        "'iframe');refused.push(frame);document.body.appendChild(frame);"
        "frame.contentWindow;}"
        "catch(error){refusedFrames++;}}}finally{__tilefinchRefuseFrameSetups(0);}"
        "for(const frame of refused)frame.remove();"
        "document.body.appendChild(bindingFrame);"
        "const frameEval=bindingFrame.contentWindow.eval;"
        "const connected=()=>document.body.appendChild("
        "document.createElement('iframe')).contentWindow;"
        "const descriptorFrame=connected();"
        "const descriptor=Object.getOwnPropertyDescriptor(descriptorFrame,'Promise');"
        "const reflected=descriptor&&typeof descriptor.value==='function'"
        "&&descriptor.value!==Promise&&Reflect.ownKeys(descriptorFrame).includes('Date');"
        "const assignedFrame=connected();"
        "assignedFrame.Promise=17;assignedFrame.eval('var ready=1');"
        "const preserved=assignedFrame.Promise===17&&assignedFrame.ready===1;"
        "frameEval('var count=0, second=2; function increment(){return ++count;}');"
        "const closure=frameEval('increment()')===1&&frameEval('count')===1"
        "&&bindingFrame.contentWindow.count===1&&frameEval('second')===2;"
        "frameEval('let lexical=3; function changeLexical(){return ++lexical;}');"
        /* contentWindow.eval is the frame's own eval, so this is an
           indirect eval: its let binding lives in that call's lexical
           environment (closures keep it), not the frame's global scope.
           Chromium answers the same. */
        "const lexical=frameEval('changeLexical()')===4"
        "&&frameEval('typeof lexical')==='undefined'"
        "&&bindingFrame.contentWindow.lexical===undefined"
        "&&bindingFrame.contentWindow.eval===frameEval"
        "&&frameEval('eval===window.eval&&eval===globalThis.eval')"
        "&&frameEval('window.eval===parent.frames[0].eval');"
        "frameEval('var longEval=7;'+'\\n'.repeat(70000));"
        "globalThis.pocSummary=refusedFrames===20&&reflected&&preserved"
        "&&detachedNull"
        "&&frameEval('longEval')===7"
        "&&closure&&lexical&&frameEval('this===window')"
        "&&frameEval('(function(){return this===window;})()')"
        "&&frameEval('Function(\"return this===window\")()')"
        "?'FRAME-BINDINGS-OK':'FRAME-BINDINGS-BAD:'+"
        "[refusedFrames,reflected,preserved,closure,lexical,"
        "frameEval('this===window'),frameEval('(function(){return this===window;})()'),"
        "frameEval('Function(\"return this===window\")()')].join(',');"
        "</script></body></html>";
    PocDocument frame_binding_document;
    CHECK(document_parse(&frame_binding_document, &budget, frame_binding_page,
                         strlen(frame_binding_page), 17));
    ScriptResult frame_binding_result;
    CHECK(scripts_run_document_at(&frame_binding_document, &budget, 8 * MIB,
        2000, "https://frame.test/", &frame_binding_result));
    if (strcmp(frame_binding_result.summary, "FRAME-BINDINGS-OK") != 0)
        printf("frame bindings: %s %s\n", frame_binding_result.summary,
               frame_binding_result.error);
    CHECK(strcmp(frame_binding_result.summary, "FRAME-BINDINGS-OK") == 0);
    document_destroy(&frame_binding_document);
    CHECK(budget.current == frame_binding_baseline);

    puts("test: frame code gets direct eval and unresolvable names throw");
    /* An anti-abuse VM evaluated in a child frame builds its handlers with
       eval(source) from inside its own closure; they must see the closure's
       bindings. A name neither the frame nor the page defines is a
       ReferenceError there, absent from `in`, and "undefined" to typeof. */
    const size_t frame_direct_baseline = budget.current;
    const char frame_direct_page[] =
        "<!doctype html><html><body><script>"
        "var pageOnly=7;"
        "const frame=document.createElement('iframe');"
        "document.body.appendChild(frame);const w=frame.contentWindow;"
        "const direct=w.eval('(function(){var secret=41;"
        "return function(e){return eval(e)}(\"secret+1\")})()');"
        "const assigns=w.eval('(function(){var slot=1;eval(\"slot=5\");"
        "eval(\"var made=9\");return slot+made})()');"
        "const shadow=w.eval('(function(){return eval(\"var eval=3;eval\")})()');"
        "const indirect=w.eval('(function(){var hidden=1;"
        "return (0,eval)(\"typeof hidden\")})()');"
        "let missing='none',call='none',store='none';"
        "try{w.eval('(function(){return notDefinedAnywhere})')();}"
        "catch(e){missing=e.name+(e instanceof w.ReferenceError);}"
        "try{w.eval('(function(){notDefinedAnywhere(1)})')();}"
        "catch(e){call=e.name;}"
        "try{w.eval('(function(){notDefinedAnywhere.p=1})')();}"
        "catch(e){store=e.name;}"
        "const inherited=w.eval('pageOnly')===7&&w.eval('typeof navigator')==='object'"
        "&&w.eval('typeof notDefinedAnywhere')==='undefined';"
        "w.eval('pageOnly=8');"
        "const own=pageOnly===7&&w.eval('pageOnly')===8;"
        "globalThis.lateName=3;"
        "const late=w.eval('lateName')===3;"
        "const membership=!('notDefinedAnywhere' in w)&&('pageOnly' in w)"
        "&&('document' in w)&&w.notDefinedAnywhere===undefined;"
        "globalThis.pocSummary=[direct,assigns,shadow,indirect,missing,call,"
        "store,inherited,own,late,membership,typeof w.eval,w.eval('3')].join(',');"
        "</script></body></html>";
    PocDocument frame_direct_document;
    CHECK(document_parse(&frame_direct_document, &budget, frame_direct_page,
                         strlen(frame_direct_page), 17));
    ScriptResult frame_direct_result;
    CHECK(scripts_run_document_at(&frame_direct_document, &budget, 8 * MIB,
        2000, "https://frame.test/", &frame_direct_result));
    CHECK(strcmp(frame_direct_result.summary,
                 "42,14,3,undefined,ReferenceErrortrue,ReferenceError,"
                 "ReferenceError,true,true,true,true,function,3") == 0);
    document_destroy(&frame_direct_document);
    CHECK(budget.current == frame_direct_baseline);

    puts("test: interface members throw for a receiver that is not a platform object");
    /* Web IDL: an operation or attribute called on an object that does not
       implement the interface throws a TypeError. Sign-in security checks
       call prototype members on {} to tell native functions from patched
       ones. Promise-returning operations reject instead, the on* handlers
       of Window and Document answer null without throwing, a
       value iterator's keys/values are Array.prototype's, and nothing a
       page defines is affected, also after a lazy module loads. */
    const size_t receiver_baseline = budget.current;
    const char receiver_page[] =
        "<!doctype html><html><body><p id=p>x</p><script>"
        "const d=(o,k)=>Object.getOwnPropertyDescriptor(o,k),"
        "throwsType=(f)=>{try{f();return false}catch(e){"
        "return e instanceof TypeError}},out=[];"
        "out.push(throwsType(()=>HTMLMediaElement.prototype.canPlayType"
        ".call({},'audio/x-m4a')));"
        "out.push(throwsType(()=>d(Screen.prototype,'width').get.call({})));"
        "out.push(throwsType(()=>Storage.prototype.getItem.call({},'a')));"
        "out.push(throwsType(()=>d(Node.prototype,'parentNode').get"
        ".call({}))&&throwsType(()=>Node.prototype.hasChildNodes.call({})));"
        "out.push(throwsType(()=>Node.prototype.hasChildNodes.call("
        "Node.prototype)));"
        "out.push(throwsType(()=>EventTarget.prototype.addEventListener"
        ".call({},'x',()=>{})));"
        "out.push(throwsType(()=>d(Event.prototype,'cancelBubble').get"
        ".call({})));"
        "out.push(throwsType(()=>d(XMLHttpRequest.prototype,"
        "'readyState').get.call({})));"
        "out.push(throwsType(()=>d(Element.prototype,'tagName').get.call(7)));"
        "out.push(d(Window.prototype,'onload').get.call({})===null);"
        "out.push(d(Document.prototype,'onclick').get.call({})===null);"
        "out.push(NodeList.prototype.values.call([4,5]).next().value===4);"
        "const p=document.getElementById('p');"
        "out.push(d(Node.prototype,'isConnected').get.call(p)===true"
        "&&p.hasChildNodes()&&screen.width>0"
        "&&document.createElement('audio').canPlayType('audio/x-m4a')!==undefined);"
        "out.push(new Proxy(p,{}).tagName==='P');"
        "const bare=addEventListener;bare('x',()=>{});out.push(true);"
        "const promise=Permissions.prototype.query.call({},{name:'x'});"
        "out.push(promise instanceof Promise);"
        "const settled=promise.then(()=>'fulfilled',(e)=>"
        "e instanceof TypeError?'TypeError':'other');"
        "class PageThing{who(){return this.tag||'page'}}"
        "globalThis.PageThing=PageThing;"
        "Element.prototype.pageHelper=function(){return this.tag||'helper'};"
        /* Loads the lazy CSSOM rule and IndexedDB modules. */
        "const sheet=new CSSStyleSheet();sheet.insertRule('a{color:red}');"
        "const rule=sheet.cssRules[0];void indexedDB;"
        "out.push(rule.selectorText==='a'&&throwsType(()=>"
        "d(Object.getPrototypeOf(rule),'selectorText').get.call({})));"
        "out.push(PageThing.prototype.who.call({tag:'plain'})==='plain'"
        "&&Element.prototype.pageHelper.call({tag:'plain'})==='plain');"
        "globalThis.pocSummary=out.map(Number).join('')+':pending';"
        "settled.then((how)=>{globalThis.pocSummary="
        "out.map(Number).join('')+':'+how});"
        "</script></body></html>";
    PocDocument receiver_document;
    CHECK(document_parse(&receiver_document, &budget, receiver_page,
                         strlen(receiver_page), 17));
    ScriptResult receiver_result;
    CHECK(scripts_run_document_at(&receiver_document, &budget, 8 * MIB, 2000,
                                  "https://receiver.test/", &receiver_result));
    if (strcmp(receiver_result.summary, "111111111111111111:TypeError") != 0)
        printf("receiver checks: %s %s\n", receiver_result.summary,
               receiver_result.error);
    CHECK(strcmp(receiver_result.summary,
                 "111111111111111111:TypeError") == 0);
    document_destroy(&receiver_document);
    CHECK(budget.current == receiver_baseline);

    puts("test: a lazy module leaves natives a page put on an interface unmarked");
    /* A page may copy any function onto an interface prototype: an
       ECMAScript builtin, a console method, a bound function. A lazy
       module loading later marks only what it defined itself, so those
       keep accepting every receiver everywhere. A replaced
       Object.defineProperty or Array.prototype.push is not what a module
       defines and pushes with, so the classes the replacements define
       while the modules load stay unmarked too; they go in through the
       test seam, since a page's own replacement does not reach the
       browser's script (the interface snapshot), and "made" shows the
       browser called them. What the modules define is marked: their
       members throw "Illegal invocation" for a plain object. */
    const size_t borrowed_baseline = budget.current;
    const char borrowed_page[] =
        "<!doctype html><html><body><p id=p>x</p><script>"
        "const bound=function(){return this.k}.bind({k:7});"
        "NodeList.prototype.each=Array.prototype.map;"
        "Element.prototype.has=Object.prototype.hasOwnProperty;"
        "Element.prototype.say=console.warn;"
        "Element.prototype.bound=bound;"
        "HTMLElement.prototype.own=function(){return this.tag};"
        "const dp=Object.defineProperty,pu=Array.prototype.push;let made=0;"
        "const mk=()=>{globalThis['PageClass'+made++]=class{m(){return 1}}};"
        "__tilefinchTestBrowserPatch(Object,'defineProperty',"
        "function(o,k,d){mk();return dp(o,k,d)});"
        "__tilefinchTestBrowserPatch(Array.prototype,'push',function(...a){"
        "mk();return Reflect.apply(pu,this,a)});"
        /* Loads the lazy Intl, traversal, CSSOM rule, streams and canvas
           modules. */
        "void Intl.DateTimeFormat;"
        "document.createTreeWalker(document.body);"
        "const sheet=new CSSStyleSheet();sheet.insertRule('a{color:red}');"
        "void sheet.cssRules[0];"
        "new WritableStream();"
        "document.createElement('canvas').getContext('2d');"
        "__tilefinchTestBrowserPatch(Object,'defineProperty',dp);"
        "__tilefinchTestBrowserPatch(Array.prototype,'push',pu);"
        "let marked=0;for(let i=0;i<made;i++){try{"
        "globalThis['PageClass'+i].prototype.m.call({})}catch(e){marked++}}"
        "const ill=(f)=>{try{f();return 'no throw'}catch(e){"
        "return e.message==='Illegal invocation'?'ILL':e.message}};"
        "const ok=(f)=>{try{return f()}catch(e){return 'throw:'+e.message}};"
        "const out=[ok(()=>Array.prototype.map.call([1,2],x=>x*2).join()),"
        "ok(()=>[3].map(x=>x+1).join()),"
        "ok(()=>String(Object.prototype.hasOwnProperty.call({a:1},'a'))),"
        "ok(()=>String(({b:1}).hasOwnProperty('b'))),"
        "ok(()=>(console.warn('borrowed'),'warned')),"
        "ok(()=>String(bound.call({}))),"
        "ok(()=>String(HTMLElement.prototype.own.call({tag:'t'}))),"
        "ok(()=>String(document.getElementById('p').has('id'))),"
        "'made '+(made>0),'marked '+marked,"
        "ill(()=>TreeWalker.prototype.nextNode.call({})),"
        "ill(()=>WritableStream.prototype.getWriter.call({})),"
        "ill(()=>CanvasRenderingContext2D.prototype.fillRect.call({}))];"
        "globalThis.pocSummary=out.join('|');"
        "</script></body></html>";
    PocDocument borrowed_document;
    CHECK(document_parse(&borrowed_document, &budget, borrowed_page,
                         strlen(borrowed_page), 17));
    ScriptResult borrowed_result;
    CHECK(scripts_run_document_at(&borrowed_document, &budget, 8 * MIB, 2000,
                                  "https://borrowed.test/", &borrowed_result));
    static const char borrowed_expected[] =
        "2,4|4|true|true|warned|7|t|false|made true|marked 0|ILL|ILL|ILL";
    if (strcmp(borrowed_result.summary, borrowed_expected) != 0)
        printf("borrowed natives: %s %s\n", borrowed_result.summary,
               borrowed_result.error);
    CHECK(strcmp(borrowed_result.summary, borrowed_expected) == 0);
    document_destroy(&borrowed_document);
    CHECK(budget.current == borrowed_baseline);

    puts("test: a lazy module that loads inside a failed one is marked");
    /* Code that runs while canvas.js loads (its Object.freeze call) loads
       the CSSOM rule module in the same window, then fails the canvas
       load. The rule module loaded all the same, so its members reject a
       plain object. The replacement goes in through the test seam: a
       page's own Object.freeze does not reach the browser's script (the
       interface snapshot). */
    const size_t nested_baseline = budget.current;
    const char nested_page[] =
        "<!doctype html><html><body><script>"
        "const out=[],freeze=Object.freeze;let once=true;"
        "__tilefinchTestBrowserPatch(Object,'freeze',function(o){"
        "if(once){once=false;"
        "const s=new CSSStyleSheet();s.insertRule('a{color:red}');"
        "out.push(typeof s.cssRules[0]);throw new Error('refused')}"
        "return freeze(o)});"
        "try{document.createElement('canvas').getContext('2d');"
        "out.push('canvas loaded')}catch(e){out.push('canvas failed')}"
        "__tilefinchTestBrowserPatch(Object,'freeze',freeze);"
        "try{Object.getOwnPropertyDescriptor(CSSStyleRule.prototype,"
        "'selectorText').get.call({});out.push('unmarked')}"
        "catch(e){out.push(e.message)}"
        "globalThis.pocSummary=out.join('|');"
        "</script></body></html>";
    PocDocument nested_document;
    CHECK(document_parse(&nested_document, &budget, nested_page,
                         strlen(nested_page), 17));
    ScriptResult nested_result;
    CHECK(scripts_run_document_at(&nested_document, &budget, 8 * MIB, 2000,
                                  "https://nested.test/", &nested_result));
    static const char nested_expected[] =
        "object|canvas failed|Illegal invocation";
    if (strcmp(nested_result.summary, nested_expected) != 0)
        printf("nested lazy load: %s %s\n", nested_result.summary,
               nested_result.error);
    CHECK(strcmp(nested_result.summary, nested_expected) == 0);
    document_destroy(&nested_document);
    CHECK(budget.current == nested_baseline);

    puts("test: element scroll operations reject for a wrong receiver");
    /* scrollTo and scrollBy return promises here, rejecting a lone
       non-dictionary argument; for a receiver that is not an element too,
       as a promise-returning operation does (Web IDL), not by throwing. */
    const size_t scroll_baseline = budget.current;
    const char scroll_page[] =
        "<!doctype html><html><body><script>"
        "const how=(f)=>{let p;try{p=f()}catch(e){return Promise.resolve("
        "'threw '+e.name)}return p instanceof Promise?p.then(()=>'fulfilled',"
        "(e)=>'rejected '+e.name):Promise.resolve('no promise')};"
        "globalThis.pocSummary='pending';"
        "Promise.all([how(()=>Element.prototype.scrollTo.call({},5)),"
        "how(()=>Element.prototype.scrollBy.call({},5))]).then((r)=>{"
        "globalThis.pocSummary=r.join('|')});"
        "</script></body></html>";
    PocDocument scroll_document;
    CHECK(document_parse(&scroll_document, &budget, scroll_page,
                         strlen(scroll_page), 17));
    ScriptResult scroll_result;
    CHECK(scripts_run_document_at(&scroll_document, &budget, 8 * MIB, 2000,
                                  "https://scroll.test/", &scroll_result));
    static const char scroll_expected[] =
        "rejected TypeError|rejected TypeError";
    if (strcmp(scroll_result.summary, scroll_expected) != 0)
        printf("scroll receivers: %s %s\n", scroll_result.summary,
               scroll_result.error);
    CHECK(strcmp(scroll_result.summary, scroll_expected) == 0);
    document_destroy(&scroll_document);
    CHECK(budget.current == scroll_baseline);

    puts("test: a native interface member checks its receiver however called");
    /* The interpreter enters a native function directly for o.m(); the
       receiver check applies there as it does to m.call(o). */
    const size_t direct_baseline = budget.current;
    const char direct_page[] =
        "<!doctype html><html><body><p id=p>x</p><script>"
        "const how=(f)=>{try{return typeof f()}catch(e){"
        "return e.name+':'+e.message}};"
        "const get=Document.prototype.getElementById,"
        "find=DocumentFragment.prototype.querySelector,"
        "o={get,find},fragment=document.createDocumentFragment();"
        "fragment.appendChild(document.createElement('b'));"
        "globalThis.pocSummary=[how(()=>o.get('p')),how(()=>get.call(o,'p')),"
        "how(()=>o.find('b')),how(()=>find.call(o,'b')),"
        "how(()=>document.getElementById('p').id),"
        "how(()=>fragment.querySelector('b').localName)].join('|');"
        "</script></body></html>";
    PocDocument direct_document;
    CHECK(document_parse(&direct_document, &budget, direct_page,
                         strlen(direct_page), 17));
    ScriptResult direct_result;
    CHECK(scripts_run_document_at(&direct_document, &budget, 8 * MIB, 2000,
                                  "https://direct.test/", &direct_result));
    static const char direct_expected[] =
        "TypeError:Illegal invocation|TypeError:Illegal invocation|"
        "TypeError:Illegal invocation|TypeError:Illegal invocation|"
        "string|string";
    if (strcmp(direct_result.summary, direct_expected) != 0)
        printf("direct native calls: %s %s\n", direct_result.summary,
               direct_result.error);
    CHECK(strcmp(direct_result.summary, direct_expected) == 0);
    document_destroy(&direct_document);
    CHECK(budget.current == direct_baseline);

    puts("test: interface class strings, option conversion and list types");
    /* Web IDL class strings (every interface names itself to
       Object.prototype.toString), IntersectionObserver's dictionary and
       union conversion, and the list interfaces a few attributes return. */
    const size_t idl_baseline = budget.current;
    const char idl_page[] =
        "<!doctype html><html><body><label for=i>l</label><input id=i>"
        "<video id=v></video><table id=t><tfoot><tr id=f></tr></tfoot>"
        "<tr id=d></tr><thead><tr id=h></tr></thead><tbody><tr id=b></tr>"
        "</tbody></table><script>"
        "const tag=(v)=>Object.prototype.toString.call(v).slice(8,-1),"
        "throwsAs=(type,f)=>{try{f();return false}catch(e){"
        "return e instanceof type}},bad=[],check=(name,ok)=>{"
        "if(!ok)bad.push(name)};"
        "const io=(o)=>new IntersectionObserver(()=>{},o);"
        "check('threshold string',io({threshold:'1.00',trackVisibility:1,"
        "delay:100}).thresholds.join()==='1');"
        "check('threshold list',io({threshold:[0,'0.5']}).thresholds.join()"
        "==='0,0.5');"
        "check('null options',io(null).thresholds.join()==='0');"
        "check('number options',throwsAs(TypeError,()=>io(5)));"
        "check('threshold range',throwsAs(RangeError,()=>io({threshold:2})));"
        "check('threshold nan',throwsAs(TypeError,()=>io({threshold:'x'})));"
        "check('null margin',throwsAs(SyntaxError,()=>io({rootMargin:null})));"
        "for(const [name,value] of ["
        "['MouseEvent',new MouseEvent('click')],"
        "['MouseEvent',document.createEvent('MouseEvents')],"
        "['FocusEvent',new FocusEvent('focus')],"
        "['InputEvent',new InputEvent('input')],"
        "['KeyboardEvent',new KeyboardEvent('keydown')],"
        "['PointerEvent',new PointerEvent('pointerdown')],"
        "['CustomEvent',new CustomEvent('x')],['Event',new Event('x')],"
        "['CSSStyleDeclaration',document.body.style],"
        "['DOMRect',document.body.getBoundingClientRect()],"
        "['DOMRectList',document.body.getClientRects()],"
        "['MediaQueryList',matchMedia('(min-width:1px)')],"
        "['History',history],['VisualViewport',visualViewport],"
        "['Selection',getSelection()],['PerformanceTiming',performance.timing],"
        "['Storage',localStorage],['Range',new Range()],"
        "['DOMImplementation',document.implementation],"
        "['IntersectionObserver',io()],"
        "['AbortSignal',new AbortController().signal],"
        "['CanvasRenderingContext2D',document.createElement('canvas')"
        ".getContext('2d')],"
        "['NodeList',document.getElementById('i').labels],"
        "['HTMLCollection',document.scripts],"
        "['TextTrackList',document.getElementById('v').textTracks],"
        "['HTMLCollection',document.getElementById('t').rows],"
        "['HTMLImageElement',new Image()],['Window',window],"
        "['HTMLDocument',document]])check(name+'='+tag(value),tag(value)===name);"
        "check('globals',[History,Selection,VisualViewport,DOMRectReadOnly,"
        "DOMRectList,PerformanceTiming,TextTrackList].every((c)=>"
        "typeof c==='function'));"
        "check('instances',history instanceof History&&getSelection() "
        "instanceof Selection&&visualViewport instanceof VisualViewport"
        "&&visualViewport instanceof EventTarget"
        "&&new DOMRect(1,2,3,4) instanceof DOMRectReadOnly"
        "&&new DOMRect(1,2,3,4).toJSON().right===4);"
        "check('unconstructible',throwsAs(TypeError,()=>new History())"
        "&&throwsAs(TypeError,()=>new VisualViewport()));"
        "check('labels',document.getElementById('i').labels.length===1"
        "&&document.getElementById('i').labels.item(0).htmlFor==='i');"
        "check('scripts live',(()=>{const list=document.scripts,"
        "before=list.length;document.body.appendChild("
        "document.createElement('script'));return list.length===before+1})());"
        "const rows=document.getElementById('t').rows;"
        "check('rows order',[...rows].map((r)=>r.id).join('')==='hdbf'"
        "&&rows===document.getElementById('t').rows);"
        "document.querySelector('tbody').appendChild("
        "document.createElement('tr')).id='n';"
        "check('rows live',[...rows].map((r)=>r.id).join('')==='hdnbf');"
        "const video=document.getElementById('v');"
        "check('textTracks',video.textTracks.length===0"
        "&&video.textTracks===video.textTracks"
        "&&video.textTracks.getTrackById('a')===null);"
        "check('canPlayType',video.canPlayType('video/mp4')==='maybe'"
        "&&video.canPlayType('video/mp4; codecs=\"avc1.42E01E\"')"
        "==='probably');"
        "check('rect list',(()=>{const list=document.getElementById('i')"
        ".getClientRects();return list.length===[...list].length"
        "&&list.item(9)===null})());"
        "const hidden=(proto)=>!Object.getOwnPropertyNames(proto)"
        ".some((k)=>k[0]==='_');"
        "check('private members',hidden(URL.prototype)"
        "&&hidden(MessagePort.prototype));"
        "const url=new URL('a?x=1#f','https://h.test/b/');"
        "url.searchParams.set('y','2');url.pathname='/c';"
        "check('URL works',url.href==='https://h.test/c?x=1&y=2#f'"
        "&&new URL('../z',url).href==='https://h.test/z');"
        "globalThis.pocSummary=bad.length?'IDL-BAD:'+bad.join('|'):'IDL-OK';"
        "</script></body></html>";
    PocDocument idl_document;
    CHECK(document_parse(&idl_document, &budget, idl_page,
                         strlen(idl_page), 17));
    ScriptResult idl_result;
    CHECK(scripts_run_document_at(&idl_document, &budget, 8 * MIB, 2000,
                                  "https://idl.test/", &idl_result));
    if (strcmp(idl_result.summary, "IDL-OK") != 0)
        printf("interface shapes: %s %s\n", idl_result.summary,
               idl_result.error);
    CHECK(strcmp(idl_result.summary, "IDL-OK") == 0);
    document_destroy(&idl_document);
    CHECK(budget.current == idl_baseline);

    puts("test: WebAssembly memory.buffer aliases linear memory without copies");
    size_t wasm_alias_baseline = budget.current;
    /* (type () -> ()), (type (i32 i32) -> ()); import env.probe: type 0;
       memory 1..2 pages exported as "memory"; poke(addr, val): store8 val at
       addr, call probe, store8 val+1 at addr+1. */
    static const char wasm_alias_page[] =
        "<!doctype html><html><body><script>"
        "const bytes=Uint8Array.from([0,97,115,109,1,0,0,0,"
        "1,9,2,96,0,0,96,2,127,127,0,"
        "2,13,1,3,101,110,118,5,112,114,111,98,101,0,0,"
        "3,2,1,1,5,4,1,1,1,2,"
        "7,17,2,6,109,101,109,111,114,121,2,0,4,112,111,107,101,0,1,"
        "10,26,1,24,0,32,0,32,1,58,0,0,16,0,32,0,65,1,106,32,1,65,1,106,58,0,0,11]);"
        "let seenInImport=-1,seenAt100=-1,bufferInImport=null;"
        "const instance=new WebAssembly.Instance(new WebAssembly.Module(bytes),"
        "{env:{probe(){const live=new Uint8Array(instance.exports.memory.buffer);"
        "seenInImport=live[20];seenAt100=live[100];"
        "bufferInImport=instance.exports.memory.buffer;}}});"
        "const view=new Uint8Array(instance.exports.memory.buffer);"
        "instance.exports.poke(20,5);"
        "const liveInImport=seenInImport===5,"
        "afterCall=view[20]===5&&view[21]===6,"
        "sameBuffer=bufferInImport===instance.exports.memory.buffer;"
        "view[30]=9;instance.exports.poke(31,1);"
        "const jsStoreKept=view[30]===9&&view[31]===1&&view[32]===2;"
        "const before=instance.exports.memory.buffer,"
        "zeroPages=instance.exports.memory.grow(0),"
        "after=instance.exports.memory.buffer;"
        "const zeroGrow=zeroPages===1&&before!==after&&before.byteLength===0"
        "&&after.byteLength===65536&&view.byteLength===0;"
        "const grownPages=instance.exports.memory.grow(1),"
        "big=instance.exports.memory.buffer;"
        "const grew=grownPages===1&&after.byteLength===0"
        "&&big.byteLength===131072&&new Uint8Array(big)[20]===5"
        "&&new Uint8Array(big)[32]===2;"
        "let refused=false;try{instance.exports.memory.grow(1);}"
        "catch(error){refused=error instanceof RangeError;}"
        "instance.exports.poke(100,7);"
        "const afterGrow=new Uint8Array(big)[100]===7&&seenAt100===7;"
        "globalThis.pocSummary=liveInImport&&afterCall&&sameBuffer&&jsStoreKept"
        "&&zeroGrow&&grew&&refused&&afterGrow?'WASM-ALIAS-OK'"
        ":'WASM-ALIAS-FAILED:'+JSON.stringify({liveInImport,afterCall,"
        "sameBuffer,jsStoreKept,zeroGrow,grew,refused,afterGrow,seenInImport,seenAt100});"
        "</script></body></html>";
    PocDocument wasm_alias_document;
    CHECK(document_parse(&wasm_alias_document, &budget,
                         wasm_alias_page, strlen(wasm_alias_page), 17));
    ScriptResult wasm_alias_result;
    CHECK(scripts_run_document_at(
              &wasm_alias_document, &budget, 8 * MIB, 2000,
              "https://wasm-alias.test/", &wasm_alias_result)
          && wasm_alias_result.success
          && strcmp(wasm_alias_result.summary, "WASM-ALIAS-OK") == 0);
    document_destroy(&wasm_alias_document);
    CHECK(budget.current == wasm_alias_baseline);

    /* A WebAssembly.Memory buffer cannot be transferred or detached by
       script: a transfer() would leave an ArrayBuffer over the old linear
       memory that the bridge cannot detach, and on the PSP growth moves
       the memory and frees the old block under it. Every route refuses,
       including another realm's intrinsic and a structured-clone transfer
       list, and the published buffer stays attached; plain buffers still
       transfer. */
    puts("test: WebAssembly memory buffers cannot be transferred");
    size_t wasm_transfer_baseline = budget.current;
    static const char wasm_transfer_page[] =
        "<!doctype html><html><body><script>"
        "const instance=new WebAssembly.Instance(new WebAssembly.Module("
        "Uint8Array.from([0,97,115,109,1,0,0,0,5,4,1,1,1,2,"
        "7,10,1,6,109,101,109,111,114,121,2,0])));"
        "const memory=instance.exports.memory,buffer=memory.buffer;"
        "new Uint8Array(buffer)[7]=42;"
        "const refusal=run=>{try{run();return 'returned'}"
        "catch(error){return error.name}};"
        "const frame=document.body.appendChild(document.createElement('iframe'));"
        "const foreign=frame.contentWindow.ArrayBuffer.prototype;"
        "const refused=[refusal(()=>buffer.transfer()),"
        "refusal(()=>buffer.transferToFixedLength()),"
        "refusal(()=>buffer.transfer(16)),refusal(()=>buffer.transfer(0)),"
        "refusal(()=>foreign.transfer.call(buffer)),"
        "refusal(()=>foreign.transferToFixedLength.call(buffer,8)),"
        "refusal(()=>structuredClone(buffer,{transfer:[buffer]})),"
        "refusal(()=>structuredClone(1,{transfer:[new ArrayBuffer(2),buffer]}))"
        "].join();"
        "const kept=memory.buffer===buffer&&buffer.byteLength===65536"
        "&&new Uint8Array(buffer)[7]===42;"
        "const grown=memory.grow(1)===1&&buffer.byteLength===0"
        "&&memory.buffer.byteLength===131072"
        "&&new Uint8Array(memory.buffer)[7]===42;"
        "const plain=new ArrayBuffer(8),moved=plain.transfer(),"
        "cloned=new ArrayBuffer(4);structuredClone(cloned,{transfer:[cloned]});"
        "const ordinary=plain.byteLength===0&&moved.byteLength===8"
        "&&new ArrayBuffer(8).transferToFixedLength(4).byteLength===4"
        "&&foreign.transfer.call(new ArrayBuffer(4)).byteLength===4"
        "&&cloned.byteLength===0&&ArrayBuffer.prototype.transfer.name==='transfer'"
        "&&ArrayBuffer.prototype.transferToFixedLength.length===0;"
        "const expected='TypeError,TypeError,TypeError,TypeError,TypeError,"
        "TypeError,DataCloneError,DataCloneError';"
        "globalThis.pocSummary=refused===expected&&kept&&grown&&ordinary"
        "?'WASM-TRANSFER-OK':'WASM-TRANSFER-FAILED:'+JSON.stringify("
        "{refused,kept,grown,ordinary});"
        "</script></body></html>";
    PocDocument wasm_transfer_document;
    CHECK(document_parse(&wasm_transfer_document, &budget,
                         wasm_transfer_page, strlen(wasm_transfer_page), 17));
    ScriptResult wasm_transfer_result;
    bool wasm_transfer_ran = scripts_run_document_at(
        &wasm_transfer_document, &budget, 8 * MIB, 2000,
        "https://wasm-transfer.test/", &wasm_transfer_result);
    if (!wasm_transfer_ran
        || strcmp(wasm_transfer_result.summary, "WASM-TRANSFER-OK") != 0) {
        fprintf(stderr, "wasm transfer: ran=%d summary=%s error=%s\n",
                wasm_transfer_ran, wasm_transfer_result.summary,
                wasm_transfer_result.error);
    }
    CHECK(wasm_transfer_ran && wasm_transfer_result.success
          && strcmp(wasm_transfer_result.summary, "WASM-TRANSFER-OK") == 0);
    document_destroy(&wasm_transfer_document);
    CHECK(budget.current == wasm_transfer_baseline);

    puts("test: wasm alias detach accounting and allocation refusal");
    extern bool js_wasm_test_alias_release_accounting(void);
    CHECK(js_wasm_test_alias_release_accounting());
    PocDocument alias_pressure_document;
    const char alias_pressure_page[] = "<!doctype html><html><body></body></html>";
    CHECK(document_parse(&alias_pressure_document, &budget,
                         alias_pressure_page, strlen(alias_pressure_page), 17));
    ScriptResult alias_pressure_result;
    ScriptRuntime *alias_pressure_runtime = script_runtime_create_deferred(
        &alias_pressure_document, &budget, 8 * MIB, 2000,
        "https://memory.test/", NULL, &alias_pressure_result);
    CHECK(alias_pressure_runtime != NULL);
    CHECK(script_runtime_evaluate_diagnostic(alias_pressure_runtime,
        "const aliasOwner=new WebAssembly.Instance(new WebAssembly.Module("
        "Uint8Array.from([0,97,115,109,1,0,0,0,5,4,1,1,0,1,"
        "7,10,1,6,109,101,109,111,114,121,2,0])));"
        "let oldAlias=aliasOwner.exports.memory.buffer;"
        "aliasOwner.exports.memory.grow(0);"
        "oldAlias=aliasOwner.exports.memory.buffer;",
        "<alias-setup>", &alias_pressure_result));
    tilefinch_test_faults()->refuse_next_wasm_alias = true;
    CHECK(script_runtime_evaluate_diagnostic(alias_pressure_runtime,
        "try{aliasOwner.exports.memory.grow(1);}catch(_){}"
        "const safelyDetached=oldAlias.byteLength===0;"
        "aliasOwner.exports.memory.grow(0);"
        "globalThis.pocSummary=safelyDetached&&"
        "aliasOwner.exports.memory.buffer.byteLength===65536"
        "?'ALIAS-PRESSURE-OK':'ALIAS-PRESSURE-BAD';",
        "<alias-pressure>", &alias_pressure_result));
    CHECK(strcmp(alias_pressure_result.summary, "ALIAS-PRESSURE-OK") == 0);
    puts("test: tiny Wasm exports share the VM cooperative cadence");
    CHECK(script_runtime_evaluate_diagnostic(alias_pressure_runtime,
        "const checkpointFn=new WebAssembly.Instance(new WebAssembly.Module("
        "Uint8Array.from([0,97,115,109,1,0,0,0,1,5,1,96,0,1,127,"
        "3,2,1,0,7,5,1,1,102,0,0,10,6,1,4,0,65,42,11]))).exports.f;",
        "<native-checkpoint-setup>", &alias_pressure_result));
    size_t before_native_yields = alias_pressure_result.script_cooperative_yields;
    CHECK(script_runtime_evaluate_diagnostic(alias_pressure_runtime,
        "let checkpointSum=0;for(let i=0;i<100;i++)checkpointSum+=checkpointFn();"
        "globalThis.pocSummary=checkpointSum===4200?'NATIVE-CADENCE-OK':'BAD';",
        "<native-checkpoint-cadence>", &alias_pressure_result));
    size_t native_yields = alias_pressure_result.script_cooperative_yields
        - before_native_yields;
    printf("native checkpoints: 100 tiny exports, %zu cooperative yields\n", native_yields);
    CHECK(strcmp(alias_pressure_result.summary, "NATIVE-CADENCE-OK") == 0
          && native_yields > 0 && native_yields < 100);
    puts("test: WebAssembly instantiation observes the existing task deadline");
    CHECK(script_runtime_evaluate_diagnostic(alias_pressure_runtime,
        "const emptyTaskModule=new WebAssembly.Module("
        "Uint8Array.from([0,97,115,109,1,0,0,0]));",
        "<task-module>", &alias_pressure_result));
    tilefinch_test_faults()->wasm_task_checkpoints = 2;
    CHECK(!script_runtime_evaluate_diagnostic(alias_pressure_runtime,
        "new WebAssembly.Instance(emptyTaskModule);",
        "<task-expired>", &alias_pressure_result));
    CHECK(script_runtime_evaluate_diagnostic(alias_pressure_runtime,
        "new WebAssembly.Instance(emptyTaskModule);"
        "globalThis.pocSummary='TASK-RECOVERED';",
        "<fresh-task>", &alias_pressure_result));
    CHECK(strcmp(alias_pressure_result.summary, "TASK-RECOVERED") == 0);
    script_runtime_destroy(alias_pressure_runtime);
    document_destroy(&alias_pressure_document);
    CHECK(budget.current == wasm_alias_baseline);

    puts("test: exported WebAssembly memory is not charged to the realm heap");
    size_t wasm_large_memory_baseline = budget.current;
    static const char wasm_large_memory_page[] =
        "<!doctype html><html><body><script>"
        "const bytes=Uint8Array.from([0,97,115,109,1,0,0,0,"
        "5,3,1,0,16,7,5,1,1,109,2,0]);"
        "WebAssembly.instantiate(bytes).then(value=>{"
        "const memory=value.instance.exports.m,view=new Uint8Array(memory.buffer);"
        "view[0]=37;view[view.length-1]=91;"
        "globalThis.pocSummary=memory instanceof WebAssembly.Memory"
        "&&view.length===1048576&&view[0]===37&&view[view.length-1]===91"
        "?'WASM-LARGE-MEMORY-OK':'WASM-LARGE-MEMORY-FAILED';"
        "},error=>{globalThis.pocSummary='WASM-LARGE-MEMORY-ERROR:'+error;});"
        "</script></body></html>";
    PocDocument wasm_large_memory_document;
    CHECK(document_parse(&wasm_large_memory_document, &budget,
                         wasm_large_memory_page,
                         strlen(wasm_large_memory_page), 17));
    ScriptResult wasm_large_memory_result;
    /* 3 MiB: the realm must also hold the bootstrap and the lazily
       loaded WebAssembly module; 2 MiB left too little headroom once the
       bootstrap gained the HTML element interfaces (2026-10). */
    CHECK(scripts_run_document_at(
              &wasm_large_memory_document, &budget, 3 * MIB, 2000,
              "https://wasm-large-memory.test/", &wasm_large_memory_result)
          && wasm_large_memory_result.success
          && strcmp(wasm_large_memory_result.summary,
                    "WASM-LARGE-MEMORY-OK") == 0);
    document_destroy(&wasm_large_memory_document);
    CHECK(budget.current == wasm_large_memory_baseline);

    /* The interpreter takes Budget as its modules need it, so a small module
       instantiates with less room than the 4 MiB fixed pool it used to take
       at its first use, and a large one is still bounded by that total. */
    puts("test: a small WebAssembly module takes a small reservation");
    {
        const size_t baseline = budget.current;
        PocDocument small_document;
        const char small_page[] = "<!doctype html><html><body></body></html>";
        CHECK(document_parse(&small_document, &budget, small_page,
                             strlen(small_page), 17));
        ScriptResult small_result;
        ScriptRuntime *small_runtime = script_runtime_create_deferred(
            &small_document, &budget, 8 * MIB, 2000,
            "https://wasm-small.test/", NULL, &small_result);
        CHECK(small_runtime != NULL);
        const size_t limit = budget.limit;
        budget.limit = budget.current + 2 * MIB;
        tilefinch_test_faults()->wasm_runtime_bytes_peak = 0;
        /* load(addr), store(addr, value); memory of 1..2 pages. */
        bool small_ok = script_runtime_evaluate_diagnostic(small_runtime,
            "const smallBytes=Uint8Array.from(["
            "0,97,115,109,1,0,0,0,1,11,2,96,1,127,1,127,96,2,127,127,0,"
            "3,3,2,0,1,5,4,1,1,1,2,7,25,3,6,109,101,109,111,114,121,2,0,"
            "4,108,111,97,100,0,0,5,115,116,111,114,101,0,1,10,19,2,7,0,"
            "32,0,45,0,0,11,9,0,32,0,32,1,58,0,0,11]);"
            "const small=new WebAssembly.Instance("
            "new WebAssembly.Module(smallBytes)).exports;"
            "small.store(10,77);const stored=small.load(10),"
            "grown=small.memory.grow(1),"
            "view=new Uint8Array(small.memory.buffer);"
            "globalThis.pocSummary=stored===77&&grown===1"
            "&&view.length===131072&&view[10]===77&&small.load(10)===77"
            "?'WASM-SMALL-OK':'WASM-SMALL-BAD:'+[stored,grown,view.length];",
            "<wasm-small>", &small_result)
            && strcmp(small_result.summary, "WASM-SMALL-OK") == 0;
        const size_t small_peak = tilefinch_test_faults()->wasm_runtime_bytes_peak;
        budget.limit = limit;
        if (!small_ok || small_peak == 0 || small_peak >= 256u * 1024u)
            printf("wasm small: %s %s peak=%zu\n", small_result.summary,
                   small_result.error, small_peak);
        script_runtime_destroy(small_runtime);
        document_destroy(&small_document);
        CHECK(small_ok);
        CHECK(small_peak > 0 && small_peak < 256u * 1024u);
        CHECK(budget.current == baseline);
    }

    puts("test: a large WebAssembly module grows the reservation and still runs");
    {
        const size_t baseline = budget.current;
        PocDocument large_document;
        const char large_page[] = "<!doctype html><html><body></body></html>";
        CHECK(document_parse(&large_document, &budget, large_page,
                             strlen(large_page), 17));
        ScriptResult large_result;
        ScriptRuntime *large_runtime = script_runtime_create_deferred(
            &large_document, &budget, 8 * MIB, 4000,
            "https://wasm-large.test/", NULL, &large_result);
        CHECK(large_runtime != NULL);
        tilefinch_test_faults()->wasm_runtime_bytes_peak = 0;
        /* 1,024 functions x -> x+40 (forty local.get, i32.const 1, i32.add,
           local.set each; about 290 KiB of code), and a 64 KiB data segment
           in 2 pages of memory. */
        bool large_ok = script_runtime_evaluate_diagnostic(large_runtime,
            "const leb=n=>{const o=[];do{let b=n&127;n>>>=7;if(n)b|=128;"
            "o.push(b)}while(n);return o};"
            "const F=1024,R=40,D=65536,bodyLength=1+R*7+3,"
            "body=new Uint8Array(bodyLength);"
            "for(let i=0;i<R;i++)body.set([32,0,65,1,106,33,0],1+i*7);"
            "body.set([32,0,11],1+R*7);"
            "const code=new Uint8Array(F*(leb(bodyLength).length+bodyLength));"
            "for(let i=0,at=0;i<F;i++){code.set(leb(bodyLength),at);"
            "at+=leb(bodyLength).length;code.set(body,at);at+=bodyLength;}"
            "const codeHead=leb(F),dataHead=[1,0,65,0,11,...leb(D)],"
            "functions=[...leb(F),...new Array(F).fill(0)],"
            "parts=[[0,97,115,109,1,0,0,0,1,6,1,96,1,127,1,127],"
            "[3,...leb(functions.length)],functions,"
            "[5,3,1,0,2,7,9,2,1,102,0,0,1,109,2,0],"
            "[10,...leb(codeHead.length+code.length)],codeHead,code,"
            "[11,...leb(dataHead.length+D)],dataHead,"
            "Uint8Array.from({length:D},(_,i)=>i&255)];"
            "const largeBytes=new Uint8Array(parts.reduce((n,p)=>n+p.length,0));"
            "let at=0;for(const p of parts){largeBytes.set(p,at);at+=p.length;}"
            "const large=new WebAssembly.Instance("
            "new WebAssembly.Module(largeBytes)).exports;"
            "const result=large.f(1234),before=new Uint8Array(large.m.buffer),"
            "kept=before.length===131072&&before[1000]===(1000&255),"
            "grown=large.m.grow(1),after=new Uint8Array(large.m.buffer);"
            "globalThis.pocSummary=largeBytes.length>320000&&result===1274"
            "&&kept&&grown===2&&after.length===196608&&after[65535]===255"
            "?'WASM-LARGE-OK':'WASM-LARGE-BAD:'+[largeBytes.length,result,"
            "kept,grown,after.length];",
            "<wasm-large>", &large_result)
            && strcmp(large_result.summary, "WASM-LARGE-OK") == 0;
        const size_t large_peak = tilefinch_test_faults()->wasm_runtime_bytes_peak;
        if (!large_ok || large_peak < 256u * 1024u || large_peak > 4 * MIB)
            printf("wasm large: %s %s peak=%zu\n", large_result.summary,
                   large_result.error, large_peak);
        script_runtime_destroy(large_runtime);
        document_destroy(&large_document);
        CHECK(large_ok);
        CHECK(large_peak >= 256u * 1024u && large_peak <= 4 * MIB);
        CHECK(budget.current == baseline);
    }

    puts("test: WebAssembly linear memory charges Budget and keeps 64 KiB pages with linker globals");
    {
        const size_t baseline = budget.current;
        PocDocument mem_document;
        const char mem_page[] = "<!doctype html><html><body></body></html>";
        CHECK(document_parse(&mem_document, &budget, mem_page,
                             strlen(mem_page), 19));
        ScriptResult mem_result;
        ScriptRuntime *mem_runtime = script_runtime_create_deferred(
            &mem_document, &budget, 8 * MIB, 4000,
            "https://wasm-mem.test/", NULL, &mem_result);
        CHECK(mem_runtime != NULL);
        const size_t before_wasm = budget.current;
        /* 2..4 pages with __stack_top=16384, __data_end=24576, __heap_base=32768
           and no memory.grow instruction; WAMR must preserve 64 KiB pages and
           charge the full linear memory (and growth) to Budget. */
        bool init_ok = script_runtime_evaluate_diagnostic(mem_runtime,
            "const linkerBytes=Uint8Array.from(["
            "0,97,115,109,1,0,0,0,"
            "5,4,1,1,2,4,"
            "6,22,3,"
            "127,0,65,128,128,1,11,"
            "127,0,65,128,192,1,11,"
            "127,0,65,128,128,2,11,"
            "7,51,4,"
            "6,109,101,109,111,114,121,2,0,"
            "11,95,95,115,116,97,99,107,95,116,111,112,3,0,"
            "10,95,95,100,97,116,97,95,101,110,100,3,1,"
            "11,95,95,104,101,97,112,95,98,97,115,101,3,2]);"
            "globalThis.__memInst=new WebAssembly.Instance("
            "new WebAssembly.Module(linkerBytes));"
            "const b0=new Uint8Array(globalThis.__memInst.exports.memory.buffer);"
            "b0[0]=42;b0[131071]=99;"
            "globalThis.pocSummary=b0.length===131072&&b0[65536]===0"
            "?'WASM-PAGES-INIT-OK':'WASM-PAGES-INIT-BAD:'+b0.length;",
            "<wasm-linker-init>", &mem_result)
            && strcmp(mem_result.summary, "WASM-PAGES-INIT-OK") == 0;
        const size_t after_init = budget.current;
        bool grow_ok = init_ok && script_runtime_evaluate_diagnostic(mem_runtime,
            "const mem=globalThis.__memInst.exports.memory;"
            "const prev=mem.grow(1);"
            "const b1=new Uint8Array(mem.buffer);"
            "globalThis.pocSummary=prev===2&&b1.length===196608"
            "&&b1[0]===42&&b1[131071]===99&&b1[131072]===0&&b1[196607]===0"
            "?'WASM-PAGES-GROW-OK':'WASM-PAGES-GROW-BAD:'+[prev,b1.length,b1[131072]];",
            "<wasm-linker-grow>", &mem_result)
            && strcmp(mem_result.summary, "WASM-PAGES-GROW-OK") == 0;
        const size_t after_grow = budget.current;
        script_runtime_destroy(mem_runtime);
        document_destroy(&mem_document);
        CHECK(init_ok);
        CHECK(after_init >= before_wasm + 128u * 1024u);
        CHECK(grow_ok);
        CHECK(after_grow >= after_init + 60u * 1024u);
        CHECK(budget.current == baseline);
    }

    puts("test: fixed-width WebAssembly SIMD follows the standard binary format");
    size_t wasm_simd_baseline = budget.current;
    static const char wasm_simd_page[] =
        "<!doctype html><html><body><script>"
        "const bytes=Uint8Array.from(["
        "0,97,115,109,1,0,0,0,1,5,1,96,0,1,127,3,2,1,0,"
        "7,8,1,4,115,105,109,100,0,0,10,25,1,23,0,253,12,"
        "1,0,0,0,2,0,0,0,3,0,0,0,4,0,0,0,253,27,2,11]);"
        "WebAssembly.instantiate(bytes).then(value=>{"
        "globalThis.pocSummary=WebAssembly.validate(bytes)"
        "&&value.instance.exports.simd()===3"
        "?'WASM-SIMD-OK':'WASM-SIMD-FAILED';"
        "},error=>{globalThis.pocSummary='WASM-SIMD-ERROR:'+error;});"
        "</script></body></html>";
    PocDocument wasm_simd_document;
    CHECK(document_parse(&wasm_simd_document, &budget,
                         wasm_simd_page, strlen(wasm_simd_page), 17));
    ScriptResult wasm_simd_result;
    CHECK(scripts_run_document_at(
              &wasm_simd_document, &budget, 6 * MIB, 2000,
              "https://wasm-simd.test/", &wasm_simd_result)
          && wasm_simd_result.success
          && strcmp(wasm_simd_result.summary, "WASM-SIMD-OK") == 0);
    document_destroy(&wasm_simd_document);
    CHECK(budget.current == wasm_simd_baseline);

    puts("test: bounded WebAssembly surface follows standard module APIs");
    size_t wasm_surface_baseline = budget.current;
    static const char wasm_surface_page[] =
        "<!doctype html><html><body><script>"
        "const base=Uint8Array.from(["
        "0,97,115,109,1,0,0,0,1,11,2,96,1,127,1,127,96,2,127,127,0,"
        "3,3,2,0,1,5,4,1,1,1,2,7,25,3,6,109,101,109,111,114,121,2,0,"
        "4,108,111,97,100,0,0,5,115,116,111,114,101,0,1,10,19,2,7,0,"
        "32,0,45,0,0,11,9,0,32,0,32,1,58,0,0,11]),"
        "custom=new Uint8Array(base.length+7);custom.set(base);"
        "custom.set([0,5,1,120,1,2,3],base.length);"
        "const module=new WebAssembly.Module(custom),"
        "imports=WebAssembly.Module.imports(module),"
        "exports=WebAssembly.Module.exports(module),"
        "sections=WebAssembly.Module.customSections(module,'x'),"
        "memory=new WebAssembly.Memory({initial:1,maximum:2}),"
        "emptyMemory=new WebAssembly.Memory({initial:0,maximum:1}),"
        "emptyOld=emptyMemory.buffer,emptyPages=emptyMemory.grow(1),"
        "zeroOld=memory.buffer,zeroPages=memory.grow(0),zeroNew=memory.buffer,"
        "old=zeroNew,oldPages=memory.grow(1),"
        "table=new WebAssembly.Table({element:'externref',initial:1,maximum:2}),"
        "global=new WebAssembly.Global({value:'i64',mutable:true},7n);"
        "table.set(0,global);table.grow(1,null);global.value=9n;"
        "const response=new Response(base,{headers:{'Content-Type':'application/wasm'}}),"
        "protectedResponse=new Response(base,{headers:{'Content-Type':'application/wasm'}});"
        "protectedResponse.headers={get(){throw Error('poisoned headers')}};"
        "protectedResponse.ok=false;protectedResponse.arrayBuffer=()=>Promise.reject(Error('poisoned body'));"
        "Promise.all([WebAssembly.compileStreaming(response),"
        "WebAssembly.instantiateStreaming(new Response(base,{headers:{'Content-Type':'application/wasm; charset=binary'}})),"
        "WebAssembly.compileStreaming(new Response(base,{headers:{'Content-Type':'text/plain'}})).then(()=>false,e=>e instanceof TypeError),"
        "WebAssembly.compile(new Uint8Array()).then(()=>false,e=>e instanceof WebAssembly.CompileError),"
        "WebAssembly.compileStreaming({ok:true,headers:{get(){return 'application/wasm';}},arrayBuffer(){return Promise.resolve(base);}}).then(()=>false,e=>e instanceof TypeError),"
        "WebAssembly.compileStreaming(protectedResponse)]).then(values=>{"
        "const section=new Uint8Array(sections[0]),"
        "okay=imports.length===0&&exports.length===3"
        "&&exports[0].name==='memory'&&exports[0].kind==='memory'"
        "&&sections.length===1&&section.join(',')==='1,2,3'"
        "&&emptyPages===0&&emptyOld.byteLength===0"
        "&&emptyMemory.buffer.byteLength===65536"
        "&&zeroPages===1&&zeroOld.byteLength===0&&zeroNew!==zeroOld"
        "&&memory.buffer.byteLength===131072&&old.byteLength===0&&oldPages===1"
        "&&table.length===2&&table.get(0)===global&&global.value===9n"
        "&&values[0] instanceof WebAssembly.Module"
        "&&values[1].instance instanceof WebAssembly.Instance"
        "&&values[2]&&values[3]&&values[4]"
        "&&values[5] instanceof WebAssembly.Module;"
        "globalThis.pocSummary=okay?'WASM-STANDARD-SURFACE-OK':'WASM-STANDARD-SURFACE-FAILED';"
        "},e=>{globalThis.pocSummary='WASM-STANDARD-SURFACE-ERROR:'+e;});"
        "</script></body></html>";
    PocDocument wasm_surface_document;
    CHECK(document_parse(&wasm_surface_document, &budget,
                         wasm_surface_page, strlen(wasm_surface_page), 17));
    ScriptResult wasm_surface_result;
    CHECK(scripts_run_document_at(
              &wasm_surface_document, &budget, 10 * MIB, 3000,
              "https://wasm-surface.test/", &wasm_surface_result)
          && wasm_surface_result.success
          && strcmp(wasm_surface_result.summary,
                    "WASM-STANDARD-SURFACE-OK") == 0);
    document_destroy(&wasm_surface_document);
    CHECK(budget.current == wasm_surface_baseline);

    puts("test: exported WebAssembly globals preserve type and mutability");
    size_t wasm_global_baseline = budget.current;
    static const char wasm_global_page[] =
        "<!doctype html><html><body><script>"
        "const bytes=Uint8Array.from(["
        "0,97,115,109,1,0,0,0,1,5,1,96,0,1,126,3,2,1,0,"
        "6,11,2,127,0,65,7,11,126,1,66,9,11,"
        "7,15,3,1,103,3,0,1,109,3,1,3,103,101,116,0,0,"
        "10,6,1,4,0,35,1,11]);"
        "WebAssembly.instantiate(bytes).then(value=>{"
        "const g=value.instance.exports.g,m=value.instance.exports.m;"
        "let immutable=false;try{g.value=8;}catch(error){immutable=error instanceof TypeError;}"
        "m.value=11n;"
        "globalThis.pocSummary=g instanceof WebAssembly.Global"
        "&&m instanceof WebAssembly.Global&&g.value===7&&immutable"
        "&&m.value===11n&&value.instance.exports.get()===11n"
        "&&!Object.hasOwn(value.instance,'exports')"
        "&&Object.getOwnPropertyDescriptor(WebAssembly.Instance.prototype,'exports').enumerable"
        "&&Object.keys(WebAssembly).sort().join(',')==='compile,compileStreaming,instantiate,instantiateStreaming,validate'"
        "?'WASM-GLOBAL-OK':'WASM-GLOBAL-FAILED';"
        "},error=>{globalThis.pocSummary='WASM-GLOBAL-ERROR:'+error;});"
        "</script></body></html>";
    PocDocument wasm_global_document;
    CHECK(document_parse(&wasm_global_document, &budget,
                         wasm_global_page, strlen(wasm_global_page), 17));
    ScriptResult wasm_global_result;
    CHECK(scripts_run_document_at(
              &wasm_global_document, &budget, 8 * MIB, 2000,
              "https://wasm-global.test/", &wasm_global_result)
          && wasm_global_result.success
          && strcmp(wasm_global_result.summary, "WASM-GLOBAL-OK") == 0);
    document_destroy(&wasm_global_document);
    CHECK(budget.current == wasm_global_baseline);

    puts("test: reentrant WebAssembly import getters retain the native runtime");
    size_t wasm_reentrant_baseline = budget.current;
    static const char wasm_reentrant_page[] =
        "<!doctype html><html><body><script>"
        "const empty=Uint8Array.from([0,97,115,109,1,0,0,0]),"
        "imported=Uint8Array.from([0,97,115,109,1,0,0,0,"
        "1,4,1,96,0,0,2,13,2,1,109,1,97,0,0,1,109,1,98,0,0]),"
        "emptyModule=new WebAssembly.Module(empty);let reads=0;"
        "function reenter(){reads++;WebAssembly.validate(empty);"
        "new WebAssembly.Module(empty);new WebAssembly.Instance(emptyModule);}"
        "const namespace={};for(const name of ['a','b'])"
        "Object.defineProperty(namespace,name,{get(){reenter();return function(){};}});"
        "const imports={get m(){reenter();return namespace;}};"
        "const outer=new WebAssembly.Instance(new WebAssembly.Module(imported),imports);"
        "globalThis.pocSummary=outer instanceof WebAssembly.Instance&&reads===4"
        "?'WASM-REENTRANT-IMPORTS-OK':'WASM-REENTRANT-IMPORTS-FAILED:'+reads;"
        "</script></body></html>";
    PocDocument wasm_reentrant_document;
    CHECK(document_parse(&wasm_reentrant_document, &budget,
                         wasm_reentrant_page,
                         strlen(wasm_reentrant_page), 17));
    ScriptResult wasm_reentrant_result;
    CHECK(scripts_run_document_at(
              &wasm_reentrant_document, &budget, 8 * MIB, 2000,
              "https://wasm-reentrant.test/", &wasm_reentrant_result)
          && wasm_reentrant_result.success
          && strcmp(wasm_reentrant_result.summary,
                    "WASM-REENTRANT-IMPORTS-OK") == 0);
    document_destroy(&wasm_reentrant_document);
    CHECK(budget.current == wasm_reentrant_baseline);

    puts("test: WebAssembly JS API coercions and function metadata match the standard");
    size_t wasm_jsapi_baseline = budget.current;
    static const char wasm_jsapi_page[] =
        "<!doctype html><html><body><script>"
        "const bytes=Uint8Array.from(["
        "0,97,115,109,1,0,0,0,1,6,1,96,2,127,127,0,3,2,1,0,"
        "7,9,2,1,97,0,0,1,98,0,0,10,4,1,2,0,11]),"
        "instance=new WebAssembly.Instance(new WebAssembly.Module(bytes)),"
        "a=instance.exports.a,b=instance.exports.b,"
        "externTable=new WebAssembly.Table({element:'externref',initial:1}),"
        "funcTable=new WebAssembly.Table({element:'anyfunc',initial:1}),"
        "externGlobal=new WebAssembly.Global({value:'externref'}),"
        "funcGlobal=new WebAssembly.Global({value:'anyfunc'}),"
        "funcValueGlobal=new WebAssembly.Global({value:'anyfunc'},a),"
        "called=WebAssembly.CompileError('x',{cause:7}),"
        "built=new WebAssembly.CompileError('y'),"
        "Derived=class extends WebAssembly.CompileError{},derived=new Derived('z'),"
        "wrapped=new WebAssembly.Global({value:'i64'},'18446744073709551617');"
        "const order=[],orderedTableDescriptor={"
        "get element(){order.push('element');return 'externref';},"
        "get initial(){order.push('initial');return 0;},"
        "get maximum(){order.push('maximum');return 1;}},"
        "orderedGlobalDescriptor={"
        "get mutable(){order.push('mutable');return false;},"
        "get value(){order.push('value');return 'i32';}};"
        "new WebAssembly.Table(orderedTableDescriptor);"
        "new WebAssembly.Global(orderedGlobalDescriptor);"
        "funcTable.set(0,a);externTable.grow(1);"
        "let bigintRefused=false,nanRefused=false,funcrefRefused=false,"
        "i64NumberRefused=false,numericBigIntRefused=0,"
        "emptyCompileError=false,reads=0;"
        "new WebAssembly.Memory({get initial(){reads++;return 0;},"
        "get maximum(){reads++;return 1;}});"
        "try{new WebAssembly.Memory({initial:1n});}"
        "catch(error){bigintRefused=error instanceof TypeError;}"
        "try{new WebAssembly.Memory({initial:NaN});}"
        "catch(error){nanRefused=error instanceof TypeError;}"
        "try{new WebAssembly.Table({element:'funcref',initial:0});}"
        "catch(error){funcrefRefused=error instanceof TypeError;}"
        "try{new WebAssembly.Global({value:'i64'},1);}"
        "catch(error){i64NumberRefused=error instanceof TypeError;}"
        "for(const type of ['i32','f32','f64'])try{"
        "new WebAssembly.Global({value:type},1n);}catch(error){"
        "if(error instanceof TypeError)numericBigIntRefused++;}"
        "try{new WebAssembly.Module(new Uint8Array());}"
        "catch(error){emptyCompileError=error instanceof WebAssembly.CompileError;}"
        "const nameDescriptor=Object.getOwnPropertyDescriptor("
        "WebAssembly.CompileError.prototype,'name'),"
        "prototypeDescriptor=Object.getOwnPropertyDescriptor("
        "WebAssembly.CompileError,'prototype');"
        "globalThis.pocSummary=a===b&&a.length===2&&a.name==='0'"
        "&&externTable.get(0)===undefined&&externTable.get(1)===undefined"
        "&&funcTable.get(0)===a&&externGlobal.value===undefined"
        "&&funcGlobal.value===null&&funcValueGlobal.value===a"
        "&&called instanceof WebAssembly.CompileError"
        "&&built instanceof WebAssembly.CompileError"
        "&&derived instanceof Derived&&derived instanceof WebAssembly.CompileError"
        "&&Object.getPrototypeOf(derived)===Derived.prototype"
        "&&called.message==='x'&&called.cause===7"
        "&&!Object.hasOwn(called,'name')&&nameDescriptor"
        "&&!nameDescriptor.enumerable&&WebAssembly.CompileError.length===1"
        "&&prototypeDescriptor&&!prototypeDescriptor.writable"
        "&&wrapped.value===1n&&bigintRefused&&nanRefused&&funcrefRefused"
        "&&i64NumberRefused&&numericBigIntRefused===3"
        "&&emptyCompileError&&reads===2"
        "&&order.join(',')==='element,initial,maximum,mutable,value'"
        "?'WASM-JSAPI-OK':'WASM-JSAPI-FAILED';"
        "</script></body></html>";
    PocDocument wasm_jsapi_document;
    CHECK(document_parse(&wasm_jsapi_document, &budget,
                         wasm_jsapi_page, strlen(wasm_jsapi_page), 17));
    ScriptResult wasm_jsapi_result;
    CHECK(scripts_run_document_at(
              &wasm_jsapi_document, &budget, 8 * MIB, 2000,
              "https://wasm-jsapi.test/", &wasm_jsapi_result)
          && wasm_jsapi_result.success
          && strcmp(wasm_jsapi_result.summary, "WASM-JSAPI-OK") == 0);
    document_destroy(&wasm_jsapi_document);
    CHECK(budget.current == wasm_jsapi_baseline);

    puts("test: WebAssembly descriptor and Module-overload timing follow WPT");
    size_t wasm_wpt_baseline = budget.current;
    static const char wasm_wpt_page[] =
        "<!doctype html><html><body><script>"
        "const descriptorOrder=[],memoryDescriptor=function(){};"
        "Object.defineProperties(memoryDescriptor,{"
        "address:{get(){descriptorOrder.push('ma');return {toString(){descriptorOrder.push('mas');return 'i32';}};}},"
        "initial:{get(){descriptorOrder.push('mi');return {valueOf(){descriptorOrder.push('miv');return 0;}};}},"
        "maximum:{get(){descriptorOrder.push('mm');return {valueOf(){descriptorOrder.push('mmv');return 1;}};}},"
        "shared:{get(){descriptorOrder.push('ms');return false;}}});"
        "new WebAssembly.Memory(memoryDescriptor);"
        "const tableDescriptor=function(){};Object.defineProperties(tableDescriptor,{"
        "element:{get(){descriptorOrder.push('te');return {toString(){descriptorOrder.push('tes');return 'externref';}};}},"
        "address:{get(){descriptorOrder.push('ta');return {toString(){descriptorOrder.push('tas');return 'i32';}};}},"
        "initial:{get(){descriptorOrder.push('ti');return {valueOf(){descriptorOrder.push('tiv');return 0;}};}},"
        "maximum:{get(){descriptorOrder.push('tm');return {valueOf(){descriptorOrder.push('tmv');return 1;}};}}});"
        "new WebAssembly.Table(tableDescriptor);"
        "const globalDescriptor=function(){};globalDescriptor.value='i32';"
        "const global=new WebAssembly.Global(globalDescriptor);"
        "let i64ObjectRefused=false,numberObjectRefused=false,symbolsRefused=0,addressRefused=0,tableUndefinedRefused=0;"
        "try{new WebAssembly.Global({value:'i64'},{valueOf(){return 1;}});}catch(error){i64ObjectRefused=error instanceof TypeError;}"
        "try{new WebAssembly.Global({value:'i32'},{valueOf(){return 1n;}});}catch(error){numberObjectRefused=error instanceof TypeError;}"
        "try{new WebAssembly.CompileError(Symbol());}catch(error){if(error instanceof TypeError)symbolsRefused++;}"
        "try{new WebAssembly.Table({element:Symbol(),initial:0});}catch(error){if(error instanceof TypeError)symbolsRefused++;}"
        "try{new WebAssembly.Global({value:Symbol()});}catch(error){if(error instanceof TypeError)symbolsRefused++;}"
        "const bytes=Uint8Array.from([0,97,115,109,1,0,0,0,1,7,1,96,2,127,127,1,127,2,11,1,3,101,110,118,3,97,100,100,0,0,3,2,1,0,7,8,1,4,99,97,108,108,0,1,10,10,1,8,0,32,0,32,1,16,0,11]),"
        "module=new WebAssembly.Module(bytes),moduleOrder=[],byteOrder=[],"
        "moduleImports={get env(){moduleOrder.push('env');return {get add(){moduleOrder.push('add');return (a,b)=>a+b;}};}},"
        "byteImports={get env(){byteOrder.push('env');return {get add(){byteOrder.push('add');return (a,b)=>a+b;}};}};"
        "const modulePromise=WebAssembly.instantiate(module,moduleImports),"
        "moduleWasSynchronous=moduleOrder.join(',')==='env,add',"
        "bytePromise=WebAssembly.instantiate(bytes,byteImports),"
        "bytesStayedDeferred=byteOrder.length===0;"
        "try{WebAssembly.Module.customSections(module,Symbol());}catch(error){if(error instanceof TypeError)symbolsRefused++;}"
        "try{new WebAssembly.Memory({address:'i64',initial:0n});}catch(error){if(error instanceof TypeError)addressRefused++;}"
        "try{new WebAssembly.Table({element:'anyfunc',address:'i64',initial:0n});}catch(error){if(error instanceof TypeError)addressRefused++;}"
        "try{new WebAssembly.Table({element:'anyfunc',initial:0},undefined);}catch(error){if(error instanceof TypeError)tableUndefinedRefused++;}"
        "const optionalTable=new WebAssembly.Table({element:'anyfunc',initial:1});"
        "try{optionalTable.set(0,undefined);}catch(error){if(error instanceof TypeError)tableUndefinedRefused++;}"
        "try{optionalTable.grow(0,undefined);}catch(error){if(error instanceof TypeError)tableUndefinedRefused++;}"
        "optionalTable.set(0);const omittedTableValue=optionalTable.get(0);"
        "Promise.all([modulePromise,bytePromise]).then(values=>{"
        "const okay=Object.getPrototypeOf(WebAssembly)===Object.prototype"
        "&&typeof WebAssembly.hasOwnProperty==='function'"
        "&&descriptorOrder.join(',')==='ma,mas,mi,miv,mm,mmv,ms,te,tes,ta,tas,ti,tiv,tm,tmv'"
        "&&global.value===0&&i64ObjectRefused&&numberObjectRefused&&symbolsRefused===4"
        "&&addressRefused===2&&tableUndefinedRefused===3&&omittedTableValue===null"
        "&&moduleWasSynchronous&&bytesStayedDeferred"
        "&&byteOrder.join(',')==='env,add'"
        "&&values[0].exports.call(19,23)===42"
        "&&values[1].instance.exports.call(20,22)===42;"
        "globalThis.pocSummary=okay?'WASM-WPT-ORDER-OK':'WASM-WPT-ORDER-FAILED';"
        "},error=>{globalThis.pocSummary='WASM-WPT-ORDER-ERROR:'+error;});"
        "</script></body></html>";
    PocDocument wasm_wpt_document;
    CHECK(document_parse(&wasm_wpt_document, &budget,
                         wasm_wpt_page, strlen(wasm_wpt_page), 17));
    ScriptResult wasm_wpt_result;
    CHECK(scripts_run_document_at(
              &wasm_wpt_document, &budget, 10 * MIB, 3000,
              "https://wasm-wpt.test/", &wasm_wpt_result)
          && wasm_wpt_result.success
          && strcmp(wasm_wpt_result.summary, "WASM-WPT-ORDER-OK") == 0);
    document_destroy(&wasm_wpt_document);
    CHECK(budget.current == wasm_wpt_baseline);

    puts("test: unsupported native WebAssembly tables fail explicitly");
    size_t wasm_table_export_baseline = budget.current;
    static const char wasm_table_export_page[] =
        "<!doctype html><html><body><script>"
        "const bytes=Uint8Array.from([0,97,115,109,1,0,0,0,"
        "4,5,1,112,1,1,1,7,5,1,1,116,1,0]),"
        "module=new WebAssembly.Module(bytes),"
        "shape=WebAssembly.Module.exports(module);"
        "WebAssembly.instantiate(module).then(()=>{"
        "globalThis.pocSummary='WASM-TABLE-UNEXPECTED';"
        "},error=>{globalThis.pocSummary=shape.length===1"
        "&&shape[0].name==='t'&&shape[0].kind==='table'"
        "&&error instanceof WebAssembly.LinkError"
        "?'WASM-TABLE-BOUNDED':'WASM-TABLE-WRONG-ERROR';});"
        "</script></body></html>";
    PocDocument wasm_table_export_document;
    CHECK(document_parse(&wasm_table_export_document, &budget,
                         wasm_table_export_page,
                         strlen(wasm_table_export_page), 17));
    ScriptResult wasm_table_export_result;
    CHECK(scripts_run_document_at(
              &wasm_table_export_document, &budget, 8 * MIB, 2000,
              "https://wasm-table-export.test/",
              &wasm_table_export_result)
          && wasm_table_export_result.success
          && strcmp(wasm_table_export_result.summary,
                    "WASM-TABLE-BOUNDED") == 0);
    document_destroy(&wasm_table_export_document);
    CHECK(budget.current == wasm_table_export_baseline);

    puts("test: asynchronous WebAssembly APIs snapshot BufferSource bytes");
    size_t wasm_snapshot_baseline = budget.current;
    static const char wasm_snapshot_page[] =
        "<!doctype html><html><body><script>"
        "const original=Uint8Array.from([0,97,115,109,1,0,0,0]),"
        "compileBytes=original.slice(),instantiateBytes=original.slice();"
        "const compiled=WebAssembly.compile(compileBytes),"
        "instantiated=WebAssembly.instantiate(instantiateBytes);"
        "compileBytes.fill(0);instantiateBytes.fill(0);"
        "Promise.all([compiled,instantiated]).then(values=>{"
        "globalThis.pocSummary=values[0] instanceof WebAssembly.Module"
        "&&values[1].module instanceof WebAssembly.Module"
        "&&values[1].instance instanceof WebAssembly.Instance"
        "?'WASM-SNAPSHOT-OK':'WASM-SNAPSHOT-BAD';"
        "},e=>{globalThis.pocSummary='WASM-SNAPSHOT-ERROR:'+e;});"
        "</script></body></html>";
    PocDocument wasm_snapshot_document;
    CHECK(document_parse(&wasm_snapshot_document, &budget,
                         wasm_snapshot_page, strlen(wasm_snapshot_page), 17));
    ScriptResult wasm_snapshot_result;
    CHECK(scripts_run_document_at(
              &wasm_snapshot_document, &budget, 10 * MIB, 3000,
              "https://wasm-snapshot.test/", &wasm_snapshot_result)
          && wasm_snapshot_result.success
          && strcmp(wasm_snapshot_result.summary,
                    "WASM-SNAPSHOT-OK") == 0);
    document_destroy(&wasm_snapshot_document);
    CHECK(budget.current == wasm_snapshot_baseline);

    puts("test: WebAssembly i64 and bounded multi-value results are preserved");
    size_t wasm_values_baseline = budget.current;
    static const char wasm_values_page[] =
        "<!doctype html><html><body><script>"
        "const i64=Uint8Array.from([0,97,115,109,1,0,0,0,1,6,1,96,1,126,1,126,3,2,1,0,7,6,1,2,105,100,0,0,10,6,1,4,0,32,0,11]),"
        "multi=Uint8Array.from([0,97,115,109,1,0,0,0,1,6,1,96,0,2,127,126,3,2,1,0,7,6,1,2,109,118,0,0,10,8,1,6,0,65,7,66,9,11]),"
        "trap=Uint8Array.from([0,97,115,109,1,0,0,0,1,4,1,96,0,0,3,2,1,0,7,8,1,4,98,111,111,109,0,0,10,5,1,3,0,0,11]);"
        "Promise.all([WebAssembly.instantiate(i64),WebAssembly.instantiate(multi),WebAssembly.instantiate(trap)]).then(values=>{"
        "const pair=values[1].instance.exports.mv();"
        "let trapped=false;try{values[2].instance.exports.boom();}catch(e){trapped=e instanceof WebAssembly.RuntimeError;}"
        "globalThis.pocSummary=values[0].instance.exports.id(922337203685477580n)===922337203685477580n"
        "&&Array.isArray(pair)&&pair[0]===7&&pair[1]===9n&&trapped?'WASM-VALUES-OK':'WASM-VALUES-FAILED';"
        "},e=>{globalThis.pocSummary='WASM-VALUES-ERROR:'+e;});"
        "</script></body></html>";
    PocDocument wasm_values_document;
    CHECK(document_parse(&wasm_values_document, &budget,
                         wasm_values_page, strlen(wasm_values_page), 17));
    ScriptResult wasm_values_result;
    CHECK(scripts_run_document_at(
              &wasm_values_document, &budget, 8 * MIB, 2000,
              "https://wasm-values.test/", &wasm_values_result)
          && wasm_values_result.success
          && strcmp(wasm_values_result.summary, "WASM-VALUES-OK") == 0);
    document_destroy(&wasm_values_document);
    CHECK(budget.current == wasm_values_baseline);

    puts("test: bounded WebAssembly function imports preserve JavaScript behavior");
    size_t wasm_import_baseline = budget.current;
    static const char wasm_import_page[] =
        "<!doctype html><html><body><script>"
        "const bytes=Uint8Array.from([0,97,115,109,1,0,0,0,1,7,1,96,2,127,127,1,127,2,11,1,3,101,110,118,3,97,100,100,0,0,3,2,1,0,7,8,1,4,99,97,108,108,0,1,10,10,1,8,0,32,0,32,1,16,0,11]),"
        "module=new WebAssembly.Module(bytes),descriptors=WebAssembly.Module.imports(module),"
        "sentinel=new Error('sentinel');let shouldThrow=false;"
        "const good=new WebAssembly.Instance(module,{env:{add:(a,b)=>{if(shouldThrow)throw sentinel;return a+b;}}}),"
        "other=new WebAssembly.Instance(module,{env:{add:(a,b)=>a*b}}),"
        "sum=good.exports.call(19,23),product=other.exports.call(6,7);shouldThrow=true;"
        "let propagated=false;"
        "try{good.exports.call(1,2);}"
        "catch(e){propagated=e===sentinel;}"
        "const getterError=new Error('getter'),hostile={};"
        "Object.defineProperty(hostile,'env',{get(){throw getterError;}});"
        "let getterPropagated=false,missingLinked=false;"
        "try{new WebAssembly.Instance(module,hostile);}catch(e){getterPropagated=e===getterError;}"
        "try{new WebAssembly.Instance(module,{});}catch(e){missingLinked=e instanceof WebAssembly.LinkError;}"
        "globalThis.pocSummary=descriptors.length===1"
        "&&descriptors[0].module==='env'&&descriptors[0].name==='add'"
        "&&descriptors[0].kind==='function'&&sum===42&&product===42"
        "&&propagated&&getterPropagated&&missingLinked?'WASM-IMPORT-OK':'WASM-IMPORT-FAILED';"
        "</script></body></html>";
    PocDocument wasm_import_document;
    CHECK(document_parse(&wasm_import_document, &budget,
                         wasm_import_page, strlen(wasm_import_page), 17));
    ScriptResult wasm_import_result;
    CHECK(scripts_run_document_at(
              &wasm_import_document, &budget, 10 * MIB, 2000,
              "https://wasm-import.test/", &wasm_import_result)
          && wasm_import_result.success
          && strcmp(wasm_import_result.summary, "WASM-IMPORT-OK") == 0);
    document_destroy(&wasm_import_document);
    CHECK(budget.current == wasm_import_baseline);

    puts("test: WebAssembly instruction metering bounds hostile loops");
    size_t wasm_meter_baseline = budget.current;
    static const char wasm_meter_page[] =
        "<!doctype html><html><body><script>"
        "const loop=Uint8Array.from([0,97,115,109,1,0,0,0,"
        "1,4,1,96,0,0,3,2,1,0,7,8,1,4,108,111,111,112,0,0,"
        "10,9,1,7,0,3,64,12,0,11,11]);"
        "const startLoop=Uint8Array.from([0,97,115,109,1,0,0,0,"
        "1,4,1,96,0,0,3,2,1,0,8,1,0,"
        "10,9,1,7,0,3,64,12,0,11,11]);"
        "let startBounded=false;try{new WebAssembly.Instance("
        "new WebAssembly.Module(startLoop));}catch(error){"
        "startBounded=error instanceof WebAssembly.RuntimeError;}"
        "WebAssembly.instantiate(loop).then(value=>{"
        "let bounded=false;try{value.instance.exports.loop();}"
        "catch(error){bounded=error instanceof WebAssembly.RuntimeError;}"
        "globalThis.pocSummary=bounded&&startBounded&&1+1===2"
        "?'WASM-METER-OK':'WASM-METER-FAILED';"
        "},error=>{globalThis.pocSummary='WASM-METER-ERROR:'+error;});"
        "</script></body></html>";
    PocDocument wasm_meter_document;
    CHECK(document_parse(&wasm_meter_document, &budget,
                         wasm_meter_page, strlen(wasm_meter_page), 17));
    ScriptResult wasm_meter_result;
    /* The bound under test is the instruction meter: two loops of 50M
       instructions each, 0.5-1.3 s of wall time apiece at load averages of
       160-180. The 3 s script watchdog, a backstop here, is checked when
       each call returns, so a host stall long enough to stretch the two
       loops past it ends the script as an interrupt rather than the
       RuntimeError the page checks for. A counting clock (1 us per read)
       makes the watchdog a count of clock reads, which the metered loops do
       not make; a meter that stopped trapping would still never return. */
    TestCountingClock wasm_meter_clock = {.step_ns = UINT64_C(1000)};
    TilefinchPlatformServices wasm_meter_services = {
        .context = &wasm_meter_clock,
        .wall_time_ns = test_counting_clock_wall_ns,
        .monotonic_time_ns = test_counting_clock_ns
    };
    tilefinch_platform_set_services(&wasm_meter_services);
    bool wasm_meter_ran = scripts_run_document_at(
        &wasm_meter_document, &budget, 8 * MIB, 3000,
        "https://wasm-meter.test/", &wasm_meter_result);
    tilefinch_platform_set_services(NULL);
    if (!wasm_meter_ran || !wasm_meter_result.success
        || strcmp(wasm_meter_result.summary, "WASM-METER-OK") != 0)
        fprintf(stderr, "wasm meter ran=%d summary=%s error=%s\n",
                wasm_meter_ran, wasm_meter_result.summary,
                wasm_meter_result.error);
    CHECK(wasm_meter_ran && wasm_meter_result.success
          && strcmp(wasm_meter_result.summary, "WASM-METER-OK") == 0);
    document_destroy(&wasm_meter_document);
    CHECK(budget.current == wasm_meter_baseline);

    puts("test: WebAssembly start-function traps use RuntimeError");
    size_t wasm_start_trap_baseline = budget.current;
    static const char wasm_start_trap_page[] =
        "<!doctype html><html><body><script>"
        "const bytes=Uint8Array.from([0,97,115,109,1,0,0,0,"
        "1,4,1,96,0,0,3,2,1,0,8,1,0,10,5,1,3,0,0,11]);"
        "const imported=Uint8Array.from([0,97,115,109,1,0,0,0,"
        "1,4,1,96,0,0,2,7,1,1,109,1,102,0,0,8,1,0]),sentinel={};"
        "let trapped=false,importCalled=0,importPropagated=false;try{new WebAssembly.Instance("
        "new WebAssembly.Module(bytes));}catch(error){"
        "trapped=error instanceof WebAssembly.RuntimeError;}"
        "new WebAssembly.Instance(new WebAssembly.Module(imported),"
        "{m:{f(){importCalled++;}}});try{new WebAssembly.Instance("
        "new WebAssembly.Module(imported),{m:{f(){throw sentinel;}}});}"
        "catch(error){importPropagated=error===sentinel;}"
        "globalThis.pocSummary=trapped&&importCalled===1&&importPropagated"
        "?'WASM-START-TRAP-OK':'WASM-START-TRAP-BAD';"
        "</script></body></html>";
    PocDocument wasm_start_trap_document;
    CHECK(document_parse(&wasm_start_trap_document, &budget,
                         wasm_start_trap_page,
                         strlen(wasm_start_trap_page), 17));
    ScriptResult wasm_start_trap_result;
    CHECK(scripts_run_document_at(
              &wasm_start_trap_document, &budget, 8 * MIB, 2000,
              "https://wasm-start-trap.test/", &wasm_start_trap_result)
          && wasm_start_trap_result.success
          && strcmp(wasm_start_trap_result.summary,
                    "WASM-START-TRAP-OK") == 0);
    document_destroy(&wasm_start_trap_document);
    CHECK(budget.current == wasm_start_trap_baseline);

    puts("test: WebAssembly traps clear and toolchain helpers stay explicit");
    size_t wasm_trap_recovery_baseline = budget.current;
    static const char wasm_trap_recovery_page[] =
        "<!doctype html><html><body><script>"
        "const recovery=Uint8Array.from([0,97,115,109,1,0,0,0,"
        "1,5,1,96,0,1,127,3,3,2,0,0,7,13,2,4,116,114,97,112,"
        "0,0,2,111,107,0,1,10,10,2,3,0,0,11,4,0,65,42,11]),"
        "ctors=Uint8Array.from([0,97,115,109,1,0,0,0,"
        "1,4,1,96,0,0,3,2,1,0,7,21,1,17,95,95,119,97,115,109,"
        "95,99,97,108,108,95,99,116,111,114,115,0,0,"
        "10,5,1,3,0,0,11]);"
        "const instance=new WebAssembly.Instance(new WebAssembly.Module(recovery));"
        "let trapped=false;try{instance.exports.trap();}catch(error){"
        "trapped=error instanceof WebAssembly.RuntimeError;}"
        "const helperInstance=new WebAssembly.Instance(new WebAssembly.Module(ctors));"
        "let helperExplicit=false;try{helperInstance.exports.__wasm_call_ctors();}"
        "catch(error){helperExplicit=error instanceof WebAssembly.RuntimeError;}"
        "globalThis.pocSummary=trapped&&instance.exports.ok()===42&&helperExplicit"
        "?'WASM-TRAP-RECOVERY-OK':'WASM-TRAP-RECOVERY-BAD';"
        "</script></body></html>";
    PocDocument wasm_trap_recovery_document;
    CHECK(document_parse(&wasm_trap_recovery_document, &budget,
                         wasm_trap_recovery_page,
                         strlen(wasm_trap_recovery_page), 17));
    ScriptResult wasm_trap_recovery_result;
    CHECK(scripts_run_document_at(
              &wasm_trap_recovery_document, &budget, 8 * MIB, 3000,
              "https://wasm-trap-recovery.test/",
              &wasm_trap_recovery_result)
          && wasm_trap_recovery_result.success
          && strcmp(wasm_trap_recovery_result.summary,
                    "WASM-TRAP-RECOVERY-OK") == 0);
    document_destroy(&wasm_trap_recovery_document);
    CHECK(budget.current == wasm_trap_recovery_baseline);

    puts("test: failed Worker creation restores quota and termination stops jobs");
    const size_t worker_lifecycle_baseline = budget.current;
    PocDocument worker_lifecycle_document;
    CHECK(document_parse(&worker_lifecycle_document, &budget,
                         alias_pressure_page, strlen(alias_pressure_page), 17));
    ScriptResult worker_lifecycle_result;
    ScriptRuntime *worker_lifecycle_runtime = script_runtime_create_deferred(
        &worker_lifecycle_document, &budget, 10 * MIB, 2000,
        "https://worker.test/", NULL, &worker_lifecycle_result);
    CHECK(worker_lifecycle_runtime != NULL);
    CHECK(script_runtime_evaluate_diagnostic(worker_lifecycle_runtime,
        "globalThis.workerReadyCalls=0;globalThis.workerLateCalls=0;"
        "const workerSource=URL.createObjectURL(new Blob(["
        "'postMessage(\"ready\");'"
        "+'setTimeout(()=>postMessage(\"late\"),10);'"
        "],{type:'text/javascript'}));void Worker;",
        "<worker-lifecycle-setup>", &worker_lifecycle_result));
    tilefinch_test_faults()->refuse_next_worker_realm = true;
    CHECK(script_runtime_evaluate_diagnostic(worker_lifecycle_runtime,
        "let refused=false;try{new Worker(workerSource);}catch(_){refused=true;}"
        "const workerA=new Worker(workerSource),workerB=new Worker(workerSource);"
        "const receive=(worker,event)=>{if(event.data==='ready'){workerReadyCalls++;"
        "worker.terminate()}else workerLateCalls++};"
        "workerA.onmessage=event=>receive(workerA,event);"
        "workerB.onmessage=event=>receive(workerB,event);"
        "globalThis.pocSummary=refused?'WORKER-QUOTA-OK':'WORKER-QUOTA-BAD';",
        "<worker-lifecycle-create>", &worker_lifecycle_result));
    CHECK(strcmp(worker_lifecycle_result.summary, "WORKER-QUOTA-OK") == 0);
    for (size_t turn = 0; turn < 8; turn++)
        CHECK(script_runtime_advance(worker_lifecycle_runtime, turn, 8,
                                     &worker_lifecycle_result));
    CHECK(script_runtime_evaluate_diagnostic(worker_lifecycle_runtime,
        "globalThis.pocSummary=workerReadyCalls===2&&workerLateCalls===0?"
        "'WORKER-STOP-OK':'WORKER-STOP-BAD:'+workerReadyCalls+':'"
        "+workerLateCalls;",
        "<worker-lifecycle-check>", &worker_lifecycle_result));
    CHECK(strcmp(worker_lifecycle_result.summary, "WORKER-STOP-OK") == 0);
    CHECK(script_runtime_evaluate_diagnostic(worker_lifecycle_runtime,
        "const cleanupResourceURL=URL.createObjectURL(new Blob(['complete']));"
        "const cleanupURL=URL.createObjectURL(new Blob(["
        "'let listeners=0;const signal=new AbortController().signal,'"
        "+'add=signal.addEventListener.bind(signal),remove=signal.removeEventListener.bind(signal);'"
        "+'signal.addEventListener=(...args)=>{listeners++;return add(...args)};'"
        "+'signal.removeEventListener=(...args)=>{listeners--;return remove(...args)};'"
        "+'fetch(\"'+cleanupResourceURL+'\",{signal}).then(()=>postMessage(listeners));'"
        "],{type:'text/javascript'}));"
        "const cleanupWorker=new Worker(cleanupURL);"
        "cleanupWorker.onmessage=e=>{globalThis.pocSummary=e.data===0?"
        "'WORKER-FETCH-CLEAN':'WORKER-FETCH-LEAK';cleanupWorker.terminate();"
        "URL.revokeObjectURL(cleanupResourceURL);};",
        "<worker-fetch-cleanup>", &worker_lifecycle_result));
    for (size_t turn = 0; turn < 12; turn++)
        CHECK(script_runtime_advance(worker_lifecycle_runtime, turn, 8,
                                     &worker_lifecycle_result));
    CHECK(strcmp(worker_lifecycle_result.summary, "WORKER-FETCH-CLEAN") == 0);
    script_runtime_destroy(worker_lifecycle_runtime);
    document_destroy(&worker_lifecycle_document);
    CHECK(budget.current == worker_lifecycle_baseline);

    puts("test: bounded Worker scope can compile and execute WebAssembly");
    size_t wasm_worker_baseline = budget.current;
    static const char wasm_worker_page[] =
        "<!doctype html><html><body></body></html>";
    static const char wasm_worker_source[] =
        "(()=>{const source=`const bytes=Uint8Array.from(["
        "0,97,115,109,1,0,0,0,1,5,1,96,0,1,127,3,2,1,0,"
        "7,10,1,6,97,110,115,119,101,114,0,0,10,6,1,4,0,65,42,11]);"
        "WebAssembly.instantiate(bytes).then(value=>postMessage("
        "value.instance.exports.answer()),error=>postMessage(String(error)));"
        "onmessage=event=>postMessage(event.data instanceof WebAssembly.Module)`,"
        "url=URL.createObjectURL(new Blob([source])),worker=new Worker(url);"
        "module=new WebAssembly.Module(Uint8Array.from(["
        "0,97,115,109,1,0,0,0])),cloned=structuredClone(module);let phase=0;"
        "worker.onmessage=event=>{if(phase++===0&&event.data===42){"
        "worker.postMessage(module);return;}globalThis.pocSummary="
        "event.data===true&&cloned instanceof WebAssembly.Module&&cloned!==module"
        "?'WASM-WORKER-OK':'WASM-WORKER-BAD:'+event.data;"
        "worker.terminate();URL.revokeObjectURL(url);};})()";
    PocDocument wasm_worker_document;
    CHECK(document_parse(&wasm_worker_document, &budget,
                         wasm_worker_page, strlen(wasm_worker_page), 17));
    ScriptResult wasm_worker_result;
    ScriptRuntime *wasm_worker_runtime = script_runtime_create_deferred(
        &wasm_worker_document, &budget, 10 * MIB, 3000,
        "https://wasm-worker.test/", NULL, &wasm_worker_result);
    CHECK(wasm_worker_runtime != NULL
          && script_runtime_evaluate_diagnostic(
              wasm_worker_runtime, wasm_worker_source,
              "<wasm-worker>", &wasm_worker_result));
    for (size_t turn = 0; turn < 12; turn++) {
        CHECK(script_runtime_advance(
            wasm_worker_runtime, turn, 8, &wasm_worker_result));
    }
    CHECK(wasm_worker_result.success
          && strcmp(wasm_worker_result.summary, "WASM-WORKER-OK") == 0);
    script_runtime_destroy(wasm_worker_runtime);
    document_destroy(&wasm_worker_document);
    CHECK(budget.current == wasm_worker_baseline);

    puts("test: deterministic Date constructor, function, and Intl defaults");
    size_t deterministic_date_baseline = budget.current;
    static const char deterministic_date_page[] =
        "<!doctype html><html><body><script>"
        "const origin=1700000000042,before=Date.now(),constructed=new Date(),"
        "called=Date(0),parsed=Date.parse(called),"
        "formatter=new Intl.DateTimeFormat('en-US',{timeZone:'UTC'}),"
        "implicit=formatter.format(),explicitDate=new Date(Date.now()),"
        "explicit=formatter.format(explicitDate),parts=formatter.formatToParts(constructed),"
        "numberText=new Intl.NumberFormat('en-US').format(1234.5),"
        "percentText=new Intl.NumberFormat('en-US',{style:'percent'}).format(.25),"
        "currencyText=new Intl.NumberFormat('en-US',{style:'currency',currency:'USD'}).format(1234.5),"
        "pluralText=new Intl.PluralRules('en-US').select(1)+'/'"
        "+new Intl.PluralRules('en-US').select(2)+'/'"
        "+new Intl.PluralRules('en-US',{type:'ordinal'}).select(2),"
        "prototypeDescriptor=Object.getOwnPropertyDescriptor(Date,'prototype'),"
        "nowDescriptor=Object.getOwnPropertyDescriptor(Date,'now'),"
        "nameDescriptor=Object.getOwnPropertyDescriptor(Date,'name'),"
        "lengthDescriptor=Object.getOwnPropertyDescriptor(Date,'length');"
        "class ReplayDateSubclass extends Date{}const subclass=new ReplayDateSubclass;"
        "function AlternateDate(){}AlternateDate.prototype={alternate:true};"
        "const reflected=Reflect.construct(Date,[],AlternateDate),"
        "times=[before,constructed.getTime(),subclass.getTime(),"
        "Date.prototype.getTime.call(reflected),explicitDate.getTime()];"
        "const deterministic=times[0]===origin&&times[1]===origin+1"
        "&&times[2]===origin+5&&times[3]===origin+6"
        "&&times[4]===origin+4&&Math.abs(parsed-before)<1000;"
        "const descriptors=Date.name==='Date'&&Date.length===7"
        "&&!prototypeDescriptor.writable&&!prototypeDescriptor.enumerable"
        "&&!prototypeDescriptor.configurable&&nowDescriptor.writable"
        "&&!nowDescriptor.enumerable&&nowDescriptor.configurable"
        "&&!nameDescriptor.writable&&!nameDescriptor.enumerable"
        "&&nameDescriptor.configurable&&!lengthDescriptor.writable"
        "&&!lengthDescriptor.enumerable&&lengthDescriptor.configurable;"
        "const semantics=typeof called==='string'&&new Date(123).getTime()===123"
        "&&constructed instanceof Date&&subclass instanceof Date"
        "&&subclass instanceof ReplayDateSubclass"
        "&&Object.getPrototypeOf(reflected)===AlternateDate.prototype"
        "&&reflected.alternate===true"
        "&&Date.prototype.constructor===Date"
        "&&Object.getPrototypeOf(Date)===Function.prototype"
        "&&Object.prototype.toString.call(constructed)==='[object Date]'"
        "&&Date.UTC(1970,0,1)===0&&Date.parse('1970-01-01T00:00:00.000Z')===0"
        "&&called==='Tue Nov 14 2023 22:13:20 GMT+0000 (Coordinated Universal Time)'"
        "&&constructed.toString()===called&&constructed.getTimezoneOffset()===0"
        "&&constructed.getHours()===22&&constructed.toLocaleDateString()==='11/14/2023'"
        "&&implicit===explicit&&implicit==='11/14/2023'"
        "&&parts.map(part=>part.type+':'+part.value).join(',')"
        "==='month:11,literal:/,day:14,literal:/,year:2023'"
        "&&new Intl.DateTimeFormat('en-US',{year:'numeric',month:'2-digit',"
        "day:'2-digit',hour:'2-digit',minute:'2-digit',second:'2-digit',"
        "hour12:false,timeZone:'UTC'}).format(new Date(0))"
        "==='01/01/1970, 00:00:00'"
        "&&new Intl.DateTimeFormat('en-US',{weekday:'long',timeZone:'UTC'})"
        ".formatToParts(new Date(0)).some(p=>p.type==='weekday'&&p.value==='Thursday')"
        "&&formatter.resolvedOptions().locale==='en-US'"
        "&&formatter.resolvedOptions().timeZone==='UTC'"
        "&&numberText==='1,234.5'&&percentText==='25%'"
        "&&currencyText==='$1,234.50'&&pluralText==='one/other/two'"
        "&&new Intl.Locale('en_US').toString()==='en-US'"
        "&&Intl.getCanonicalLocales(['en_US'])[0]==='en-US'"
        "&&new Intl.Collator('en-US',{sensitivity:'base'}).compare('A','a')===0"
        "&&new Intl.RelativeTimeFormat('en-US',{numeric:'auto'}).format(-1,'day')==='yesterday'"
        "&&new Intl.RelativeTimeFormat('en',{style:'narrow'}).format(-5,'minute')==='5m ago'"
        "&&new Intl.RelativeTimeFormat('en',{style:'short'}).format(3,'hour')==='in 3 hr.'"
        "&&new Intl.RelativeTimeFormat('en').formatToParts(-5,'minute')"
        ".map(p=>p.type+p.value).join('|')==='integer5|literal minutes ago'"
        "&&new Intl.ListFormat('en-US').format(['a','b'])==='a and b'"
        "&&new Intl.DisplayNames('en-US',{type:'region'}).of('US')==='United States';"
        "const sources=Function.prototype.toString.call(Date).includes('[native code]')"
        "&&Function.prototype.toString.call(Date.now).includes('[native code]')"
        "&&Date.now.name==='now'&&Date.now.length===0;"
        "globalThis.pocSummary=deterministic&&descriptors&&semantics&&sources"
        "?'DATE-REPLAY-OK':'DATE-REPLAY-FAILED:'+JSON.stringify({"
        "times,called,parsed,implicit,explicit,deterministic,descriptors,semantics,"
        "sources,dateSource:Function.prototype.toString.call(Date),"
        "nowSource:Function.prototype.toString.call(Date.now)});"
        "</script></body></html>";
    PocDocument deterministic_date_document;
    CHECK(document_parse(
        &deterministic_date_document, &budget, deterministic_date_page,
        strlen(deterministic_date_page), 17));
    ScriptResult deterministic_date_result;
    script_runtime_configure_deterministic_replay(true, 42);
    bool deterministic_date_ok = scripts_run_document_at(
        &deterministic_date_document, &budget, 4u * MIB, 1000,
        "https://date-replay.test/", &deterministic_date_result);
    script_runtime_configure_deterministic_replay(false, 0);
    if (!deterministic_date_ok
        || strcmp(deterministic_date_result.summary,
                  "DATE-REPLAY-OK") != 0) {
        fprintf(stderr, "deterministic Date probe ok=%d summary=%s error=%s\n",
                deterministic_date_ok, deterministic_date_result.summary,
                deterministic_date_result.error);
    }
    CHECK(deterministic_date_ok && deterministic_date_result.success
          && deterministic_date_result.date_now_calls >= 7
          && strcmp(deterministic_date_result.summary,
                    "DATE-REPLAY-OK") == 0);
    document_destroy(&deterministic_date_document);
    CHECK(budget.current == deterministic_date_baseline);

    puts("test: document referrer and performance origin keep native provenance");
    size_t document_provenance_baseline = budget.current;
    static const char document_provenance_page[] =
        "<!doctype html><html><body></body></html>";
    PocDocument document_provenance_document;
    CHECK(document_parse(
        &document_provenance_document, &budget, document_provenance_page,
        sizeof(document_provenance_page) - 1, 17));
    ViewportContext document_provenance_viewport;
    CHECK(viewport_context_init(
        &document_provenance_viewport, 480, 272, 480, 272));
    ScriptRuntimeOptions document_provenance_options = {
        .viewport = document_provenance_viewport,
        .defer_document_scripts = true,
        .document_scope = SCRIPT_DOCUMENT_SCOPE_TOP_LEVEL,
        .document_referrer = "https://source.test/path?q=1",
        .navigation_started_us =
            tilefinch_platform_monotonic_time_us() - UINT64_C(250000)
    };
    ScriptResult document_provenance_result = {0};
    tilefinch_test_faults()->runtime_performance_origin_backdate_ms = 250;
    ScriptRuntime *document_provenance_runtime =
        script_runtime_create_configured(
            &document_provenance_document, &budget, 4u * MIB, 1000,
            "https://destination.test/", &document_provenance_options,
            &document_provenance_result);
    static const char document_provenance_source[] =
        "(()=>{const referrer=document.referrer,descriptor="
        "Object.getOwnPropertyDescriptor(Document.prototype,'referrer');"
        "document.referrer='https://author.test/';const skew=Math.abs("
        "Date.now()-(performance.timeOrigin+performance.now()));"
        "pocSummary=referrer==='https://source.test/path?q=1'"
        "&&document.referrer===referrer&&!Object.hasOwn(document,'referrer')"
        "&&new Document().referrer===''&&!!descriptor"
        "&&typeof descriptor.get==='function'&&!('value' in descriptor)"
        "&&Number.isFinite(performance.timeOrigin)&&performance.now()>=250"
        "&&skew<50"
        "?'DOCUMENT-PROVENANCE-OK':'DOCUMENT-PROVENANCE-FAILED:'+skew})()";
    CHECK(document_provenance_runtime != NULL
          && tilefinch_test_faults()
                 ->runtime_performance_origin_backdate_ms == 0
          && script_runtime_evaluate_diagnostic(
              document_provenance_runtime, document_provenance_source,
              "<document-provenance>", &document_provenance_result)
          && document_provenance_result.success
          && strcmp(document_provenance_result.summary,
                    "DOCUMENT-PROVENANCE-OK") == 0);
    ScriptNavigationTiming document_navigation_headers_timing = {
        .response_start_us = 180000,
        .response_status = 200,
        .next_hop_protocol = "h2",
        .content_type = "text/html"
    };
    static const char document_navigation_headers_source[] =
        "(()=>{const entry=performance.getEntriesByType('navigation')[0];"
        "pocSummary=entry.responseStart===180&&entry.responseEnd===0"
        "&&entry.finalResponseHeadersStart===180&&entry.transferSize===300"
        "&&entry.encodedBodySize===0&&entry.decodedBodySize===0"
        "&&entry.responseStatus===200&&entry.nextHopProtocol==='h2'"
        "&&entry.contentType==='text/html'?'NAVIGATION-HEADERS-OK':"
        "'NAVIGATION-HEADERS-FAILED:'+JSON.stringify(entry.toJSON())})()";
    CHECK(script_runtime_record_navigation_timing(
              document_provenance_runtime,
              &document_navigation_headers_timing)
          && script_runtime_evaluate_diagnostic(
              document_provenance_runtime,
              document_navigation_headers_source,
              "<document-navigation-headers>",
              &document_provenance_result)
          && document_provenance_result.success
          && strcmp(document_provenance_result.summary,
                    "NAVIGATION-HEADERS-OK") == 0);
    /* A streamed document's realm exists once its headers arrive, before
       its body: the hop's connection phases are already known then (its
       first byte 70 ms after the hop started), and the completed response
       below places them at the same times. */
    ScriptNavigationTiming document_navigation_measured_headers_timing = {
        .measured = true,
        .response_start_us = 180000,
        .name_lookup_us = 5000,
        .connect_us = 12000,
        .appconnect_us = 25000,
        .first_byte_us = 70000,
        .total_us = 72000,
        .response_status = 200,
        .next_hop_protocol = "h2",
        .content_type = "text/html"
    };
    static const char document_navigation_measured_headers_source[] =
        "(()=>{const entry=performance.getEntriesByType('navigation')[0],"
        "t=performance.timing,o=performance.timeOrigin;"
        "pocSummary=entry.fetchStart===0&&entry.domainLookupStart===110"
        "&&entry.domainLookupEnd===115&&entry.connectStart===115"
        "&&entry.secureConnectionStart===122&&entry.connectEnd===135"
        "&&entry.requestStart===135&&entry.responseStart===180"
        "&&entry.finalResponseHeadersStart===180&&entry.responseEnd===0"
        "&&t.domainLookupStart===o+110&&t.domainLookupEnd===o+115"
        "&&t.secureConnectionStart===o+122&&t.connectEnd===o+135"
        "&&t.requestStart===o+135&&t.responseStart===o+180"
        "&&t.responseEnd===0&&t.domLoading>=o+180"
        "?'NAVIGATION-MEASURED-HEADERS-OK':"
        "'NAVIGATION-MEASURED-HEADERS-FAILED:'+JSON.stringify(entry.toJSON())"
        "+JSON.stringify(t)})()";
    CHECK(script_runtime_record_navigation_timing(
              document_provenance_runtime,
              &document_navigation_measured_headers_timing)
          && script_runtime_evaluate_diagnostic(
              document_provenance_runtime,
              document_navigation_measured_headers_source,
              "<document-navigation-measured-headers>",
              &document_provenance_result)
          && document_provenance_result.success
          && strcmp(document_provenance_result.summary,
                    "NAVIGATION-MEASURED-HEADERS-OK") == 0);
    ScriptNavigationTiming document_navigation_timing = {
        .measured = true,
        .response_complete = true,
        .encoded_body_bytes_measured = true,
        .response_start_us = 180000,
        .response_end_us = 220000,
        .name_lookup_us = 5000,
        .connect_us = 12000,
        .appconnect_us = 25000,
        .first_byte_us = 70000,
        .total_us = 110000,
        .encoded_body_bytes = 700,
        .decoded_body_bytes = 1234,
        .response_status = 200,
        .next_hop_protocol = "h2",
        .content_type = "text/html"
    };
    static const char document_navigation_source[] =
        "(()=>{const entries=performance.getEntriesByType('navigation'),"
        "entry=entries[0],json=entry&&entry.toJSON();"
        "pocSummary=entries.length===1&&entry.startTime===0"
        "&&entry.fetchStart===0&&entry.domainLookupStart===110"
        "&&entry.domainLookupEnd===115&&entry.connectStart===115"
        "&&entry.secureConnectionStart===122&&entry.connectEnd===135"
        "&&entry.requestStart===135&&entry.responseStart===180"
        "&&entry.finalResponseHeadersStart===180&&entry.responseEnd===220"
        "&&entry.transferSize===1000&&entry.encodedBodySize===700"
        "&&entry.decodedBodySize===1234&&entry.responseStatus===200"
        "&&entry.nextHopProtocol==='h2'&&entry.contentType==='text/html'"
        "&&performance.timing.navigationStart===performance.timeOrigin"
        "&&performance.timing.domainLookupStart==="
        "performance.timeOrigin+110"
        "&&performance.timing.connectEnd===performance.timeOrigin+135"
        "&&performance.timing.responseStart===performance.timeOrigin+180"
        "&&performance.timing.responseEnd===performance.timeOrigin+220"
        "&&performance.timing.secureConnectionStart"
        "===performance.timeOrigin+122"
        "&&json.responseEnd===220&&Object.keys(entry).length===0"
        "?'NAVIGATION-TIMING-OK':'NAVIGATION-TIMING-FAILED:'"
        "+JSON.stringify(json)})()";
    CHECK(script_runtime_record_navigation_timing(
              document_provenance_runtime, &document_navigation_timing)
          && script_runtime_evaluate_diagnostic(
              document_provenance_runtime, document_navigation_source,
              "<document-navigation-timing>", &document_provenance_result)
          && document_provenance_result.success
          && strcmp(document_provenance_result.summary,
                    "NAVIGATION-TIMING-OK") == 0);
    ScriptResourceTiming document_resource_timing = {
        .measured = true,
        .timing_allowed = true,
        .next_hop_protocol = 3,
        .name_lookup_us = 5000,
        .connect_us = 12000,
        .appconnect_us = 25000,
        .first_byte_us = 70000,
        .total_us = 110000,
        .encoded_body_bytes = UINT32_C(3355443200),
        .decoded_body_bytes = 1234,
        .response_status = 200,
        .content_type = "image/png"
    };
    static const char document_resource_source[] =
        "(()=>{const entry=performance.getEntriesByName("
        "'https://destination.test/img','resource')[0];"
        "const near=(n,m)=>Math.abs(n-m)<.01;"
        "pocSummary=entry&&entry.initiatorType==='img'"
        "&&near(entry.domainLookupEnd-entry.domainLookupStart,5)"
        "&&near(entry.connectStart-entry.domainLookupEnd,0)"
        "&&near(entry.secureConnectionStart-entry.domainLookupStart,12)"
        "&&near(entry.connectEnd-entry.domainLookupStart,25)"
        "&&near(entry.responseStart-entry.domainLookupStart,70)"
        "&&near(entry.duration,110)&&entry.responseStatus===200"
        "&&entry.encodedBodySize===3355443200&&entry.decodedBodySize===1234"
        "&&entry.nextHopProtocol==='h2'&&entry.contentType==='image/png'"
        "?'RESOURCE-TIMING-OK':'RESOURCE-TIMING-FAILED:'"
        "+JSON.stringify(entry&&entry.toJSON())})()";
    CHECK(script_runtime_record_resource_timing_details(
              document_provenance_runtime, "https://destination.test/img",
              "img", &document_resource_timing)
          && script_runtime_evaluate_diagnostic(
              document_provenance_runtime, document_resource_source,
              "<document-resource-timing>", &document_provenance_result)
          && document_provenance_result.success
          && strcmp(document_provenance_result.summary,
                    "RESOURCE-TIMING-OK") == 0);
    script_runtime_destroy(document_provenance_runtime);
    document_destroy(&document_provenance_document);
    CHECK(budget.current == document_provenance_baseline);

    puts("test: deterministic clock tick, timer, rAF, and timeline vector");
    size_t deterministic_tick_baseline = budget.current;
    static const char deterministic_tick_page[] =
        "<!doctype html><html><body></body></html>";
    static const char deterministic_tick_source[] =
        "(()=>{const values=[performance.timeOrigin,Date.now(),performance.now()];"
        "setTimeout(()=>values.push(Date.now(),performance.now()),10);"
        "requestAnimationFrame(timestamp=>{values.push(timestamp,Date.now(),"
        "performance.now(),document.timeline.currentTime);"
        "globalThis.pocSummary=values.join(',');});})()";
    PocDocument deterministic_tick_document;
    CHECK(document_parse(
        &deterministic_tick_document, &budget, deterministic_tick_page,
        strlen(deterministic_tick_page), 17));
    ViewportContext deterministic_tick_viewport;
    CHECK(viewport_context_init(
        &deterministic_tick_viewport, 480, 272, 480, 272));
    ScriptRuntimeOptions deterministic_tick_options = {
        .viewport = deterministic_tick_viewport,
        .defer_document_scripts = true,
        .document_scope = SCRIPT_DOCUMENT_SCOPE_TOP_LEVEL
    };
    ScriptResult deterministic_tick_result;
    script_runtime_configure_deterministic_replay(true, 42);
    ScriptRuntime *deterministic_tick_runtime =
        script_runtime_create_configured(
            &deterministic_tick_document, &budget, 4u * MIB, 1000,
            "https://clock-vector.test/", &deterministic_tick_options,
            &deterministic_tick_result);
    CHECK(deterministic_tick_runtime != NULL
          && script_runtime_evaluate_diagnostic(
              deterministic_tick_runtime, deterministic_tick_source,
              "<deterministic-clock-vector>", &deterministic_tick_result)
          && script_runtime_advance(
              deterministic_tick_runtime, 16, 8,
              &deterministic_tick_result));
    static const char deterministic_tick_expected[] =
        "1700000000042,1700000000042,0,1700000000059,17,18,"
        "1700000000060,18,19";
    if (strcmp(deterministic_tick_result.summary,
               deterministic_tick_expected) != 0) {
        fprintf(stderr, "deterministic tick vector summary=%s error=%s\n",
                deterministic_tick_result.summary,
                deterministic_tick_result.error);
    }
    CHECK(deterministic_tick_result.success
          && deterministic_tick_result.timer_callbacks_run == 2
          && strcmp(deterministic_tick_result.summary,
                    deterministic_tick_expected) == 0);

    static const char deterministic_task_order_source[] =
        "(()=>{const order=[];setTimeout(()=>{order.push('t1');"
        "Promise.resolve().then(()=>order.push('m1'));},0);"
        "setTimeout(()=>{order.push('t2');Promise.resolve().then("
        "()=>{order.push('m2');globalThis.pocSummary=order.join(',');});},0);})()";
    CHECK(script_runtime_evaluate_diagnostic(
              deterministic_tick_runtime,
              deterministic_task_order_source,
              "<deterministic-task-order>", &deterministic_tick_result)
          && script_runtime_advance(
              deterministic_tick_runtime, 0, 2,
              &deterministic_tick_result)
          && strcmp(deterministic_tick_result.summary,
                    "t1,m1,t2,m2") == 0);

    static const char timer_this_source[] =
        "(()=>{const expected=globalThis;setTimeout(function(first,second){"
        "'use strict';globalThis.pocSummary=this===expected&&first===17"
        "&&second==='ok'?'TIMER-THIS-OK':'TIMER-THIS-FAILED';},0,17,'ok');})()";
    CHECK(script_runtime_evaluate_diagnostic(
              deterministic_tick_runtime, timer_this_source,
              "<timer-this-value>", &deterministic_tick_result)
          && script_runtime_advance(
              deterministic_tick_runtime, 0, 2,
              &deterministic_tick_result)
          && strcmp(deterministic_tick_result.summary,
                    "TIMER-THIS-OK") == 0);

    static const char timer_nesting_source[] =
        "(()=>{const timeoutTimes=[],intervalTimes=[],mixedTimes=[],"
        "base=__tilefinchNow;const stamp=()=>__tilefinchNow-base;"
        "const timeoutStep=()=>{timeoutTimes.push(stamp());"
        "if(timeoutTimes.length<8)setTimeout(timeoutStep,0)};"
        "let interval=setInterval(()=>{intervalTimes.push(stamp());"
        "if(intervalTimes.length===8)clearInterval(interval)},0);"
        "const mixedStep=useInterval=>{mixedTimes.push(stamp());"
        "if(mixedTimes.length===8)return;if(useInterval){let id=setInterval("
        "()=>{clearInterval(id);mixedStep(false)},0)}else setTimeout("
        "()=>mixedStep(true),0)};setTimeout(timeoutStep,0);setTimeout("
        "()=>mixedStep(true),0);__tilefinchPumpTimers(0,64);"
        "const first=[timeoutTimes.length,intervalTimes.length,mixedTimes.length];"
        "__tilefinchPumpTimers(3,64);const second=[timeoutTimes.length,"
        "intervalTimes.length,mixedTimes.length];__tilefinchPumpTimers(1,64);"
        "const third=[timeoutTimes.length,intervalTimes.length,mixedTimes.length];"
        "__tilefinchPumpTimers(4,64);pocSummary=[first,second,third,"
        "timeoutTimes,intervalTimes,mixedTimes].map(value=>value.join(','))"
        ".join('|')})()";
    CHECK(script_runtime_evaluate_diagnostic(
              deterministic_tick_runtime, timer_nesting_source,
              "<timer-nesting>", &deterministic_tick_result));
    if (strcmp(deterministic_tick_result.summary,
               "6,6,6|6,6,6|7,7,7|0,0,0,0,0,0,4,8|"
               "0,0,0,0,0,0,4,8|0,0,0,0,0,0,4,8") != 0) {
        fprintf(stderr, "timer nesting summary=%s error=%s\n",
                deterministic_tick_result.summary,
                deterministic_tick_result.error);
    }
    CHECK(strcmp(deterministic_tick_result.summary,
                 "6,6,6|6,6,6|7,7,7|0,0,0,0,0,0,4,8|"
                 "0,0,0,0,0,0,4,8|0,0,0,0,0,0,4,8") == 0);

    static const char deterministic_raf_surface_source[] =
        "(()=>{let immediate=false,cancelled=false,observed=false;"
        "try{requestAnimationFrame(null)}catch(error){immediate=error instanceof TypeError;}"
        "const cancelledId=requestAnimationFrame(()=>cancelled=true);"
        "cancelAnimationFrame(cancelledId);const timeline=document.timeline,"
        "documentDescriptor=Object.getOwnPropertyDescriptor(Document.prototype,'timeline'),"
        "timeDescriptor=Object.getOwnPropertyDescriptor(timeline,'currentTime'),"
        "rafDescriptor=Object.getOwnPropertyDescriptor(globalThis,'requestAnimationFrame'),"
        "current=timeline.currentTime,observer=new PerformanceObserver(()=>observed=true);"
        "observer.observe({entryTypes:['mark','resource']});const mark=performance.mark("
        "'hidden',{startTime:4,detail:'detail'}),measure=performance.measure("
        "'span','hidden');performance.clearMarks('hidden');let missing='';"
        "try{performance.measure('missing','hidden')}catch(error){missing=error.name}"
        "performance.clearMeasures();"
        "requestAnimationFrame(timestamp=>{globalThis.pocSummary=immediate&&!cancelled"
        "&&!observed&&typeof timestamp==='number'&&timestamp>=current"
        "&&timeline===document.timeline&&typeof documentDescriptor.get==='function'"
        "&&documentDescriptor.set===undefined&&documentDescriptor.enumerable"
        "&&documentDescriptor.configurable&&typeof timeDescriptor.get==='function'"
        "&&timeDescriptor.set===undefined&&timeDescriptor.enumerable"
        "&&timeDescriptor.configurable&&rafDescriptor.writable"
        "&&rafDescriptor.enumerable&&rafDescriptor.configurable"
        "&&mark.name==='hidden'&&mark.entryType==='mark'&&mark.startTime===4"
        "&&mark.detail==='detail'&&measure.name==='span'"
        "&&measure.entryType==='measure'&&measure.startTime===4"
        "&&measure.duration>=0&&missing==='SyntaxError'"
        "&&performance.getEntries().length===0"
        "&&performance.getEntriesByName('hidden').length===0"
        "&&performance.getEntriesByType('mark').length===0"
        "&&PerformanceObserver.supportedEntryTypes.length===0"
        "&&observer.takeRecords().length===0?'RAF-REPLAY-OK':'RAF-REPLAY-FAILED';});})()";
    CHECK(script_runtime_evaluate_diagnostic(
              deterministic_tick_runtime,
              deterministic_raf_surface_source,
              "<deterministic-raf-surface>", &deterministic_tick_result)
          && script_runtime_advance(
              deterministic_tick_runtime, 16, 4,
              &deterministic_tick_result)
          && deterministic_tick_result.timer_callbacks_run == 6
          && strcmp(deterministic_tick_result.summary,
                    "RAF-REPLAY-OK") == 0);
    ScriptDeterministicReplayDiagnostics deterministic_diagnostics;
    if (script_runtime_deterministic_replay_diagnostics(
            deterministic_tick_runtime, &deterministic_diagnostics)
        && (deterministic_diagnostics.wall_elapsed_ms != 35
            || deterministic_diagnostics.monotonic_elapsed_ms != 38
            || deterministic_diagnostics.wall_observations != 3
            || deterministic_diagnostics.monotonic_observations != 6
            || deterministic_diagnostics.monotonic_samples != 2)) {
        fprintf(stderr,
                "deterministic clock diagnostics host=%llu wall=%llu mono=%llu "
                "wall-obs=%llu mono-obs=%llu samples=%llu sources="
                "%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu\n",
                (unsigned long long) deterministic_diagnostics.host_elapsed_ms,
                (unsigned long long) deterministic_diagnostics.wall_elapsed_ms,
                (unsigned long long) deterministic_diagnostics.monotonic_elapsed_ms,
                (unsigned long long) deterministic_diagnostics.wall_observations,
                (unsigned long long) deterministic_diagnostics.monotonic_observations,
                (unsigned long long) deterministic_diagnostics.monotonic_samples,
                (unsigned long long) deterministic_diagnostics.sources.date_now,
                (unsigned long long) deterministic_diagnostics.sources.date_function,
                (unsigned long long) deterministic_diagnostics.sources.date_constructor,
                (unsigned long long) deterministic_diagnostics.sources.performance_now,
                (unsigned long long) deterministic_diagnostics.sources.performance_mark,
                (unsigned long long) deterministic_diagnostics.sources.performance_measure,
                (unsigned long long) deterministic_diagnostics.sources.animation_timeline,
                (unsigned long long) deterministic_diagnostics.sources
                    .idle_deadline_time_remaining,
                (unsigned long long) deterministic_diagnostics.sources.animation_frame,
                (unsigned long long) deterministic_diagnostics.sources.event_timestamp,
                (unsigned long long) deterministic_diagnostics.sources
                    .intersection_observer,
                (unsigned long long) deterministic_diagnostics.sources.idle_callback_start);
    }
    CHECK(script_runtime_deterministic_replay_diagnostics(
              deterministic_tick_runtime, &deterministic_diagnostics)
          && deterministic_diagnostics.seed == 42
          && deterministic_diagnostics.clock_origin_ms
                 == UINT64_C(1700000000042)
          && deterministic_diagnostics.host_elapsed_ms == 32
          && deterministic_diagnostics.wall_elapsed_ms == 35
          && deterministic_diagnostics.monotonic_elapsed_ms == 38
          && deterministic_diagnostics.wall_observations == 3
          && deterministic_diagnostics.monotonic_observations == 6
          && deterministic_diagnostics.monotonic_samples == 2
          && deterministic_diagnostics.sources.date_now == 3
          && deterministic_diagnostics.sources.date_function == 0
          && deterministic_diagnostics.sources.date_constructor == 0
          && deterministic_diagnostics.sources.performance_now == 3
          && deterministic_diagnostics.sources.performance_mark == 0
          && deterministic_diagnostics.sources.performance_measure == 1
          && deterministic_diagnostics.sources.animation_timeline == 2
          && deterministic_diagnostics.sources
                 .idle_deadline_time_remaining == 0
          && deterministic_diagnostics.sources.animation_frame == 2
          && deterministic_diagnostics.sources.event_timestamp == 0
          && deterministic_diagnostics.sources.intersection_observer == 0
          && deterministic_diagnostics.sources.idle_callback_start == 0);

    static const char bounded_animation_source[] =
        "(()=>{const box=document.createElement('div');"
        "document.body.appendChild(box);"
        "box.style.width='10px';"
        "box.style.transitionProperty='width';"
        "box.style.transitionDuration='32ms';"
        "box.style.width='30px';"
        "const transitionTarget=box.style.width==='30px';"
        "let transitionIntermediate=false;"
        "requestAnimationFrame(()=>requestAnimationFrame(()=>{"
        "const width=(box.getAttribute('style').match("
        "/width\\s*:\\s*([^;]+)/)||[])[1]||'';"
        "transitionIntermediate=width!=='10px'&&width!=='30px'&&!!width;}));"
        "const animation=box.animate([{opacity:'0'},{opacity:'1'}],"
        "{duration:32,iterations:1});"
        "const batchedFrames=__tilefinchRootCensus.timers===2;"
        "const initial=animation.playState==='running'"
        "&&animation.currentTime===0;"
        "animation.finished.then(()=>{globalThis.pocSummary="
        "transitionTarget&&transitionIntermediate&&batchedFrames&&initial"
        "&&animation.playState==='finished'"
        "&&box.style.opacity===''?'BOUNDED-ANIMATION-OK':"
        "'BOUNDED-ANIMATION-FAILED:'+"
        "[transitionTarget,transitionIntermediate,batchedFrames,initial,"
        "animation.playState,box.style.opacity,"
        "getComputedStyle(box).width].join(',');});})()";
    CHECK(script_runtime_evaluate_diagnostic(
              deterministic_tick_runtime, bounded_animation_source,
              "<bounded-animation>", &deterministic_tick_result)
          && script_runtime_advance(
              deterministic_tick_runtime, 16, 16,
              &deterministic_tick_result)
          && script_runtime_advance(
              deterministic_tick_runtime, 16, 16,
              &deterministic_tick_result)
          && script_runtime_advance(
              deterministic_tick_runtime, 16, 16,
              &deterministic_tick_result));
    if (strcmp(deterministic_tick_result.summary,
               "BOUNDED-ANIMATION-OK") != 0) {
        fprintf(stderr, "bounded animation summary=%s error=%s\n",
                deterministic_tick_result.summary,
                deterministic_tick_result.error);
    }
    CHECK(deterministic_tick_result.success
          && strcmp(deterministic_tick_result.summary,
                    "BOUNDED-ANIMATION-OK") == 0);
    static const char late_animation_frame_source[] =
        "(()=>{globalThis.pocSummary='RAF-LATE-PENDING';let first=0;"
        "requestAnimationFrame(timestamp=>{first=timestamp;"
        "requestAnimationFrame(next=>{globalThis.pocSummary="
        "next-first===50?'RAF-LATE-OK':'RAF-LATE-FAILED:'+(next-first);});});})()";
    CHECK(script_runtime_evaluate_diagnostic(
              deterministic_tick_runtime, late_animation_frame_source,
              "<late-animation-frame>", &deterministic_tick_result)
          && script_runtime_advance(
              deterministic_tick_runtime, 50, 16,
              &deterministic_tick_result)
          && strcmp(deterministic_tick_result.summary,
                    "RAF-LATE-PENDING") == 0
          && script_runtime_advance(
              deterministic_tick_runtime, 50, 16,
              &deterministic_tick_result)
          && strcmp(deterministic_tick_result.summary,
                    "RAF-LATE-OK") == 0);
    script_runtime_destroy(deterministic_tick_runtime);

    puts("test: timer deadlines use registration-time monotonic clock");
    size_t registration_clock_baseline = budget.current;
    ScriptResult registration_clock_result;
    script_runtime_configure_deterministic_replay(false, 0);
    script_runtime_configure_timer_clock(SCRIPT_TIMERS_WALL);
    /* Wall-clock timers sample the platform monotonic clock. With the real
       clock a loaded host could stall 20 ms between the registering turn
       and the next advance, and the timer then fires for the right reason
       at the wrong time. A counting clock (100 us per read) keeps the
       spins below, and every gap between them, a function of the code. */
    TestCountingClock registration_clock = {
        .now_ns = UINT64_C(5000000000), .step_ns = UINT64_C(100000)
    };
    TilefinchPlatformServices registration_clock_services = {
        .context = &registration_clock,
        .wall_time_ns = test_counting_clock_wall_ns,
        .monotonic_time_ns = test_counting_clock_ns
    };
    tilefinch_platform_set_services(&registration_clock_services);
    ScriptRuntime *registration_clock_runtime =
        script_runtime_create_configured(
            &deterministic_tick_document, &budget, 4u * MIB, 1000,
            "https://timer-registration.test/", &deterministic_tick_options,
            &registration_clock_result);
    static const char registration_clock_source[] =
        "globalThis.pocSummary='pending';"
        "{const until=performance.now()+30;while(performance.now()<until){}}"
        "setTimeout(()=>globalThis.pocSummary='fired',20)";
    static const char registration_clock_wait[] =
        "{const until=performance.now()+25;while(performance.now()<until){}}";
    CHECK(registration_clock_runtime != NULL
          && script_runtime_advance(
              registration_clock_runtime, 1, 4,
              &registration_clock_result));
    uint64_t registration_turn_started_ns =
        tilefinch_platform_monotonic_time_ns();
    CHECK(script_runtime_evaluate_diagnostic(
              registration_clock_runtime, registration_clock_source,
              "<timer-registration>", &registration_clock_result));
    uint64_t registration_turn_ended_ns =
        tilefinch_platform_monotonic_time_ns();
    uint64_t registration_turn_elapsed_ns =
        registration_turn_ended_ns >= registration_turn_started_ns
            ? registration_turn_ended_ns - registration_turn_started_ns : 0;
    unsigned registration_turn_elapsed_ms = (unsigned) (
        (registration_turn_elapsed_ns + UINT64_C(999999))
        / UINT64_C(1000000));
    /* A start-to-start owner clock includes the preceding callback. The
       sampled timer clock must not add those same milliseconds again and fire
       a timer only a turn after it was registered. */
    CHECK(registration_turn_elapsed_ms >= 25
          && script_runtime_advance(
              registration_clock_runtime, registration_turn_elapsed_ms, 4,
              &registration_clock_result)
          && strcmp(registration_clock_result.summary, "pending") == 0
          && script_runtime_evaluate_diagnostic(
              registration_clock_runtime, registration_clock_wait,
              "<timer-registration-wait>", &registration_clock_result)
          && script_runtime_advance(
              registration_clock_runtime, 1, 4,
              &registration_clock_result)
          && strcmp(registration_clock_result.summary, "fired") == 0);
    script_runtime_destroy(registration_clock_runtime);
    tilefinch_platform_set_services(NULL);
    CHECK(budget.current == registration_clock_baseline);
    script_runtime_configure_timer_clock(SCRIPT_TIMERS_ELAPSED);
    puts("test: live frame timestamps share the performance clock despite capped ticks");
    tilefinch_platform_set_services(&registration_clock_services);
    registration_clock_runtime = script_runtime_create_configured(
        &deterministic_tick_document, &budget, 4u * MIB, 1000,
        "https://frame-clock.test/", &deterministic_tick_options,
        &registration_clock_result);
    registration_clock.now_ns += UINT64_C(3000000000);
    CHECK(registration_clock_runtime != NULL
          && script_runtime_evaluate_diagnostic(
              registration_clock_runtime,
              "const start=performance.now();let first;"
              "requestAnimationFrame(t=>{first=t;performance.now()});"
              "requestAnimationFrame(t=>{globalThis.pocSummary="
              "t===first&&t>=start&&t<=performance.now()?'aligned':'drift'});",
              "<frame-clock>", &registration_clock_result)
          && script_runtime_advance(
              registration_clock_runtime, 20, 8, &registration_clock_result)
          && strcmp(registration_clock_result.summary, "aligned") == 0);
    script_runtime_destroy(registration_clock_runtime);
    tilefinch_platform_set_services(NULL);
    CHECK(budget.current == registration_clock_baseline);
    script_runtime_configure_deterministic_replay(true, 42);

    puts("test: motion-free class changes reuse a negative inline hint");
    ScriptResult motion_free_result;
    ScriptRuntime *motion_free_runtime = script_runtime_create_configured(
        &deterministic_tick_document, &budget, 4u * MIB, 1000,
        "https://motion-free.test/", &deterministic_tick_options,
        &motion_free_result);
    static const char motion_free_source[] =
        "(()=>{const box=document.createElement('div');"
        "document.body.appendChild(box);"
        "const before=__tilefinchRootCensus.motionInlineHintScans;"
        "for(let i=0;i<32;i++)box.className='state-'+i;"
        "const scans=__tilefinchRootCensus.motionInlineHintScans-before;"
        "globalThis.pocSummary=scans===1?'MOTION-NEGATIVE-CACHED':"
        "'MOTION-NEGATIVE-SCANS:'+scans})()";
    CHECK(motion_free_runtime != NULL
          && script_runtime_evaluate_diagnostic(
              motion_free_runtime, motion_free_source,
              "<motion-negative-cache>", &motion_free_result)
          && motion_free_result.success
          && strcmp(motion_free_result.summary,
                    "MOTION-NEGATIVE-CACHED") == 0);
    script_runtime_destroy(motion_free_runtime);

    puts("test: the inline motion scan reruns only when what it reads changes");
    ScriptResult motion_scope_result;
    ScriptRuntime *motion_scope_runtime = script_runtime_create_configured(
        &deterministic_tick_document, &budget, 4u * MIB, 1000,
        "https://motion-scope.test/", &deterministic_tick_options,
        &motion_scope_result);
    static const char motion_scope_source[] =
        "(()=>{const census=__tilefinchRootCensus,scans=()=>census.motionInlineHintScans;"
        "const box=document.createElement('div'),inner=document.createElement('i');"
        "document.body.appendChild(box);box.appendChild(inner);box.className='a';"
        "const settled=scans();"
        /* Style changes below the lists read: nested inline style, nested
           <style>, and a shadow tree. */
        "for(let i=0;i<8;i++)inner.setAttribute('style','color:red');"
        "const nested=document.createElement('style');inner.appendChild(nested);"
        "nested.textContent='i{color:blue}';"
        "box.className='b';box.className='c';"
        "const nestedScans=scans()-settled;"
        /* A listed child's inline style does change it, once per generation. */
        "box.setAttribute('style','color:green');box.className='d';"
        "const listedStyle=scans()-settled-nestedScans;"
        /* So does a change of the list itself, and of <head>'s. */
        "const added=document.createElement('p');document.body.appendChild(added);"
        "box.className='e';box.className='f';"
        "const listChange=scans()-settled-nestedScans-listedStyle;"
        "box.remove();added.remove();"
        "globalThis.pocSummary=nestedScans===0&&listedStyle===1&&listChange===1"
        "?'MOTION-SCAN-SCOPED':'MOTION-SCAN:'+nestedScans+'/'+listedStyle+'/'+listChange})()";
    CHECK(motion_scope_runtime != NULL
          && script_runtime_evaluate_diagnostic(
              motion_scope_runtime, motion_scope_source,
              "<motion-scan-scope>", &motion_scope_result)
          && motion_scope_result.success
          && strcmp(motion_scope_result.summary, "MOTION-SCAN-SCOPED") == 0);
    script_runtime_destroy(motion_scope_runtime);

    puts("test: native motion hint rules out ordinary CSS but defers ambiguous prefixes");
    ScriptResult motion_hint_result;
    ScriptRuntime *motion_hint_runtime = script_runtime_create_configured(
        &deterministic_tick_document, &budget, 4u * MIB, 1000,
        "https://motion-hint.test/", &deterministic_tick_options,
        &motion_hint_result);
    static const char motion_hint_source[] =
        "(()=>{const style=document.createElement('style'), root=document.createElement('div');"
        "root.appendChild(style);"
        "const hint=()=>__tilefinchInlineMotionHint(root.__handle,0);"
        "style.textContent='p{color:red}';const ordinary=hint()===false;"
        "style.textContent='@-WEBKIT-Keyframes x{}';const keyframes=hint()===undefined;"
        "style.textContent='x{anim';style.appendChild(document.createTextNode('ation:x}'));"
        "const split=hint()===undefined;style.textContent='';"
        "const child=document.createElement('p');root.appendChild(child);"
        "child.setAttribute('style','ANIMATION-NAME:x');"
        "globalThis.pocSummary=ordinary&&keyframes&&split&&hint()===undefined"
        "?'INLINE-MOTION-HINT-OK':'INLINE-MOTION-HINT-BAD'})()";
    CHECK(motion_hint_runtime != NULL
          && script_runtime_evaluate_diagnostic(
              motion_hint_runtime, motion_hint_source,
              "<inline-motion-hint>", &motion_hint_result)
          && strcmp(motion_hint_result.summary, "INLINE-MOTION-HINT-OK") == 0);
    script_runtime_destroy(motion_hint_runtime);

    puts("test: shadow-tree ancestry stays correct through the native walks");
    ScriptResult shadow_walk_result;
    ScriptRuntime *shadow_walk_runtime = script_runtime_create_configured(
        &deterministic_tick_document, &budget, 4u * MIB, 1000,
        "https://shadow-walk.test/", &deterministic_tick_options,
        &shadow_walk_result);
    static const char shadow_walk_source[] =
        "(()=>{const host=document.createElement('div');document.body.appendChild(host);"
        "const root=host.attachShadow({mode:'open'}),a=document.createElement('section'),"
        "b=document.createElement('b');root.appendChild(a);a.appendChild(b);"
        "const light=document.createElement('span');host.appendChild(light);"
        "const detached=document.createElement('div'),child=document.createElement('i');"
        "detached.appendChild(child);"
        "let cycle='';try{b.appendChild(a)}catch(e){cycle=e.name}"
        "let selfRoot='';try{root.appendChild(root)}catch(e){selfRoot=e.name}"
        "const checks=[b.getRootNode()===root,b.getRootNode({composed:true})===document,"
        "root.getRootNode()===root,light.getRootNode()===document,"
        "child.getRootNode()===detached,detached.parentNode===null,"
        "root.parentNode===null,a.parentNode===root,b.parentElement===a,"
        "a.parentElement===null,host.contains(b)===false,root.contains(b)===true,"
        "a.contains(b)===true,b.contains(a)===false,document.contains(b)===false,"
        "b.isConnected===true,cycle==='HierarchyRequestError',"
        "selfRoot==='HierarchyRequestError'];"
        "const inner=document.createElement('div'),innerRoot=inner.attachShadow({mode:'open'}),"
        "deep=document.createElement('u');innerRoot.appendChild(deep);b.appendChild(inner);"
        "checks.push(deep.getRootNode()===innerRoot,"
        "deep.getRootNode({composed:true})===document,inner.getRootNode()===root);"
        "const walker=document.createTreeWalker(a,NodeFilter.SHOW_ELEMENT),seen=[];"
        "for(let n=walker.nextNode();n;n=walker.nextNode())seen.push(n.localName);"
        "checks.push(seen.join()==='b,div',walker.currentNode===inner,walker.nextNode()===null,"
        "walker.currentNode===inner);host.remove();"
        "globalThis.pocSummary=checks.every(Boolean)?'SHADOW-WALK-OK':"
        "'SHADOW-WALK:'+checks.map(Number).join('')})()";
    CHECK(shadow_walk_runtime != NULL
          && script_runtime_evaluate_diagnostic(
              shadow_walk_runtime, shadow_walk_source,
              "<shadow-walk>", &shadow_walk_result)
          && shadow_walk_result.success
          && strcmp(shadow_walk_result.summary, "SHADOW-WALK-OK") == 0);
    script_runtime_destroy(shadow_walk_runtime);

    puts("test: insertion's native lanes keep validation, reactions and wrappers");
    ScriptResult insert_lane_result;
    ScriptRuntime *insert_lane_runtime = script_runtime_create_configured(
        &deterministic_tick_document, &budget, 4u * MIB, 1000,
        "https://insert-lane.test/", &deterministic_tick_options,
        &insert_lane_result);
    static const char insert_lane_source[] =
        "(()=>{const body=document.body,box=document.createElement('div'),"
        "ref=document.createElement('p'),other=document.createElement('p'),"
        "el=document.createElement('i'),fails=[];body.appendChild(box);box.appendChild(ref);"
        "const name=(fn)=>{try{fn();return ''}catch(e){return e.name}},"
        "check=(label,ok)=>{if(!ok)fails.push(label)};"
        /* A page's object naming a real handle is not that node. */
        "check('spoof node',name(()=>box.appendChild({__handle:el.__handle}))==='TypeError');"
        "check('spoof ref',name(()=>box.insertBefore(el,{__handle:ref.__handle}))==='TypeError');"
        "check('spoof parent',!box.contains(el));"
        "const outer=document.createElement('div'),inner=document.createElement('div');"
        "outer.appendChild(inner);"
        "check('self',name(()=>outer.appendChild(outer))==='HierarchyRequestError');"
        "check('cycle',name(()=>inner.appendChild(outer))==='HierarchyRequestError');"
        "check('foreign ref',name(()=>box.insertBefore(el,other))==='NotFoundError');"
        "check('text parent',name(()=>document.createTextNode('x').appendChild(el))"
        "==='HierarchyRequestError');"
        "check('document parent',name(()=>document.appendChild(el))==='HierarchyRequestError');"
        "check('no parent moved',el.parentNode===null&&outer.parentNode===null);"
        /* A fragment before a reference child: one record, script after the
           whole batch, custom elements connected. */
        "let connected=0,upgrades=0,seenByScript='';"
        "globalThis.__laneScript=()=>{seenByScript=!!document.getElementById('lane-after')?'all':'early'};"
        "class LaneItem extends HTMLElement{constructor(){super();upgrades++}"
        "connectedCallback(){connected++}}"
        "customElements.define('lane-item',LaneItem);"
        "const fragment=document.createDocumentFragment(),script=document.createElement('script'),"
        "item=document.createElement('lane-item'),after=document.createElement('b');"
        "script.textContent='__laneScript()';after.id='lane-after';"
        "fragment.append(script,item,after);"
        "const observer=new MutationObserver(()=>{});observer.observe(box,{childList:true});"
        "box.insertBefore(fragment,ref);"
        "const records=observer.takeRecords();"
        "check('order',[...box.children].map(n=>n.localName).join()==='script,lane-item,b,p');"
        "check('emptied',fragment.childNodes.length===0);"
        "check('record',records.length===1&&records[0].addedNodes.length===3"
        "&&records[0].nextSibling===ref&&records[0].previousSibling===null);"
        "check('connected',connected===1&&upgrades===1);"
        "check('script',seenByScript==='all');"
        /* Reactions run once the whole fragment is in, so one taking the
           reference child away cannot fail the insertion it follows. */
        "class LaneThief extends HTMLElement{connectedCallback(){ref.remove()}}"
        "customElements.define('lane-thief',LaneThief);"
        "const stolen=document.createDocumentFragment();"
        "stolen.append(document.createElement('lane-thief'),document.createElement('u'));"
        "check('stolen ref',name(()=>box.insertBefore(stolen,ref))==='');"
        "check('stolen result',!ref.parentNode&&box.lastChild.localName==='u'"
        "&&box.lastChild.previousSibling.localName==='lane-thief');"
        "observer.takeRecords();box.appendChild(document.createElement('s'));"
        "check('notified after',observer.takeRecords().length===1);observer.disconnect();"
        /* Wrappers from the native path look as they always did. */
        "const plain=document.createElement('section'),"
        "held=Object.getOwnPropertyDescriptor(plain,'__handle');"
        "check('handle',held&&!held.writable&&!held.enumerable&&!held.configurable);"
        "plain.classList.add('x');check('classList',plain.className==='x');"
        "let heard=0;plain.addEventListener('ping',()=>heard++);plain.dispatchEvent(new Event('ping'));"
        "check('listener',heard===1);"
        "const svg=document.createElementNS('http://www.w3.org/2000/svg','svg');"
        "check('svg',svg.namespaceURI==='http://www.w3.org/2000/svg'&&plain.namespaceURI"
        "==='http://www.w3.org/1999/xhtml');"
        "const parsed=document.createElement('div');"
        "parsed.innerHTML='<lane-item></lane-item><span>t</span>';"
        "check('parsed custom',parsed.firstChild instanceof LaneItem&&upgrades===2);"
        "check('parsed plain',parsed.lastChild instanceof HTMLSpanElement"
        "&&parsed.lastChild.firstChild.data==='t'"
        "&&Object.keys(parsed.lastChild).length===0);"
        /* The walk template instantiation does: the document as root, the
           current node set into a fragment. */
        "const tree=document.createElement('template');"
        "tree.innerHTML='<a><!--c-->x</a><em></em>';"
        "const copy=document.importNode(tree.content,true),"
        "walker=document.createTreeWalker(document,129),walked=[];walker.currentNode=copy;"
        "for(let n=walker.nextNode();n;n=walker.nextNode())walked.push(n.nodeName);"
        "check('walk',walked.join()==='A,#comment,EM'&&walker.currentNode===copy.lastChild);"
        "walker.currentNode=document;"
        "check('walk from document',walker.nextNode()===document.documentElement);"
        "box.remove();"
        "globalThis.pocSummary=fails.length?'INSERT-LANE:'+fails.join():'INSERT-LANE-OK'})()";
    CHECK(insert_lane_runtime != NULL
          && script_runtime_evaluate_diagnostic(
              insert_lane_runtime, insert_lane_source,
              "<insert-lane>", &insert_lane_result)
          && insert_lane_result.success
          && strcmp(insert_lane_result.summary, "INSERT-LANE-OK") == 0);
    script_runtime_destroy(insert_lane_runtime);

    puts("test: external stylesheet motion uses the bounded host scheduler");
    size_t external_motion_baseline = budget.current;
    static const char external_motion_page[] =
        "<!doctype html><body><a id=fade>Account</a></body>";
    static const char external_motion_css[] =
        "@keyframes reveal{from{opacity:0}to{opacity:1}}"
        "#fade{opacity:0;animation:reveal .2s ease-in;"
        "animation-fill-mode:forwards}"
        "/* Large sheets contain nonsemantic whitespace; the compact parsed"
        " representation must retain keyframes too.                         "
        "                                                                "
        "                                                                */";
    PocDocument external_motion_document = {0};
    Stylesheet external_motion_sheet = {0};
    CHECK(document_parse(&external_motion_document, &budget,
              external_motion_page, sizeof(external_motion_page) - 1u, 17)
          && stylesheet_build(&external_motion_sheet, &budget,
                               &external_motion_document, 480));
    unsigned char *external_motion_ir = NULL;
    size_t external_motion_ir_length = 0;
    CHECK(stylesheet_add_css_from_context_capture_ir(
        &external_motion_sheet, external_motion_css,
        sizeof(external_motion_css) - 1u, "https://motion.test/external.css",
        NULL, NULL, &external_motion_ir, &external_motion_ir_length));
    for (unsigned lane = 0; lane < 2; lane++) {
        if (lane == 1) {
            stylesheet_destroy(&external_motion_sheet);
            CHECK(stylesheet_build(&external_motion_sheet, &budget,
                                   &external_motion_document, 480));
            CHECK(external_motion_ir != NULL
                  && stylesheet_add_parsed_ir_from_context(
                      &external_motion_sheet, external_motion_ir,
                      external_motion_ir_length,
                      "https://motion.test/external.css", NULL, NULL, NULL)
                      == STYLE_PARSED_IR_APPLIED);
        }
        ScriptResult external_motion_result = {0};
        ScriptRuntime *external_motion_runtime = script_runtime_create_configured(
            &external_motion_document, &budget, 4u * MIB, 1000,
            "https://motion.test/", &deterministic_tick_options,
            &external_motion_result);
        CHECK(external_motion_runtime != NULL);
        script_runtime_set_stylesheet(external_motion_runtime,
                                       &external_motion_sheet);
        CHECK(script_runtime_evaluate_diagnostic(external_motion_runtime,
            "document.getElementById('fade').removeAttribute('style');"
            "__tilefinchMaybeStartMotion();pocSummary='pending'",
            "<external-motion>", &external_motion_result));
        for (size_t tick = 0; tick < 20; tick++)
            CHECK(script_runtime_advance(external_motion_runtime, 16, 16,
                                          &external_motion_result));
        CHECK(script_runtime_evaluate_diagnostic(external_motion_runtime,
            "pocSummary=Number(getComputedStyle(document.getElementById('fade'))"
            ".opacity)>.99 && typeof __tilefinchMotionSourceBridge==='undefined'"
            " && typeof __tilefinchStylesheetMotionSource==='undefined'"
            "?'EXTERNAL-MOTION-OK':'EXTERNAL-MOTION-MISSING'",
            "<external-motion-result>", &external_motion_result)
            && strcmp(external_motion_result.summary, "EXTERNAL-MOTION-OK") == 0);
        script_runtime_destroy(external_motion_runtime);
    }
    Stylesheet refused_motion_sheet = {0};
    CHECK(stylesheet_build(&refused_motion_sheet, &budget,
                           &external_motion_document, 480));
    static const char refused_motion_css[] =
        "@keyframes optional{from{opacity:0}to{opacity:1}}";
    budget_inject_failure_after(&budget, 0u);
    bool refused_motion_kept_styling = stylesheet_add_css(
        &refused_motion_sheet, refused_motion_css,
        sizeof(refused_motion_css) - 1u);
    budget_clear_failure_injection(&budget);
    CHECK(refused_motion_kept_styling
          && refused_motion_sheet.motion_css == NULL
          && refused_motion_sheet.motion_css_bounded_out);
    CHECK(stylesheet_add_css(&refused_motion_sheet,
        "#fade{color:#123456}", sizeof("#fade{color:#123456}") - 1u));
    stylesheet_destroy(&refused_motion_sheet);
    /* A rule whose animation declarations overflow the per-rule bound is
       left out of the source, which must then say it is incomplete. */
    Stylesheet overflow_motion_sheet = {0};
    CHECK(stylesheet_build(&overflow_motion_sheet, &budget,
                           &external_motion_document, 480));
    char overflow_motion_css[6000];
    int overflow_motion_used = snprintf(overflow_motion_css,
        sizeof(overflow_motion_css), "#fade{animation-name:");
    while (overflow_motion_used < 5000)
        overflow_motion_used += snprintf(
            overflow_motion_css + overflow_motion_used,
            sizeof(overflow_motion_css) - (size_t) overflow_motion_used,
            "long-motion-name-%d,", overflow_motion_used);
    overflow_motion_used += snprintf(
        overflow_motion_css + overflow_motion_used,
        sizeof(overflow_motion_css) - (size_t) overflow_motion_used,
        "last;animation-duration:1s}");
    CHECK(stylesheet_add_css(&overflow_motion_sheet, overflow_motion_css,
                             (size_t) overflow_motion_used)
          && overflow_motion_sheet.motion_css_bounded_out);
    stylesheet_destroy(&overflow_motion_sheet);
    puts("test: bounded native motion source falls back to inline styles");
    Stylesheet bounded_motion_sheet = {0};
    CHECK(stylesheet_build(&bounded_motion_sheet, &budget,
                           &external_motion_document, 480));
    CHECK(stylesheet_add_css(&bounded_motion_sheet,
        "@keyframes absent{from{opacity:0}to{opacity:1}}"
        "#missing{animation:absent .2s}",
        sizeof("@keyframes absent{from{opacity:0}to{opacity:1}}"
               "#missing{animation:absent .2s}") - 1u));
    CHECK(bounded_motion_sheet.motion_css != NULL);
    bounded_motion_sheet.motion_css_bounded_out = true;
    ScriptResult bounded_motion_result = {0};
    ScriptRuntime *bounded_motion_runtime = script_runtime_create_configured(
        &external_motion_document, &budget, 4u * MIB, 1000,
        "https://motion.test/", &deterministic_tick_options,
        &bounded_motion_result);
    CHECK(bounded_motion_runtime != NULL);
    script_runtime_set_stylesheet(bounded_motion_runtime,
                                  &bounded_motion_sheet);
    CHECK(script_runtime_evaluate_diagnostic(bounded_motion_runtime,
        "const style=document.createElement('style');"
        "style.textContent='@keyframes local{from{opacity:0}to{opacity:1}}'"
        "+'#fade{animation:local .2s}';"
        "document.head.appendChild(style);"
        "__tilefinchMaybeStartMotion();pocSummary='pending'",
        "<bounded-motion>", &bounded_motion_result));
    CHECK(script_runtime_evaluate_diagnostic(bounded_motion_runtime,
        "pocSummary=__tilefinchRootCensus.motionRules>0"
        "&&__tilefinchRootCensus.motionElements>0"
        "?'BOUNDED-MOTION-OK':'BOUNDED-MOTION-MISSING'",
        "<bounded-motion-result>", &bounded_motion_result)
        && strcmp(bounded_motion_result.summary, "BOUNDED-MOTION-OK") == 0);
    script_runtime_destroy(bounded_motion_runtime);
    stylesheet_destroy(&bounded_motion_sheet);
    budget_free(&budget, external_motion_ir);
    stylesheet_destroy(&external_motion_sheet);
    document_destroy(&external_motion_document);
    CHECK(budget.current == external_motion_baseline);

    puts("test: motion discovery does not wrap unrelated native nodes");
    size_t motion_wrapper_page_capacity = 40u * 1024u;
    char *motion_wrapper_page = malloc(motion_wrapper_page_capacity);
    CHECK(motion_wrapper_page != NULL);
    size_t motion_wrapper_page_length = 0;
    if (motion_wrapper_page != NULL) {
        int written = snprintf(
            motion_wrapper_page, motion_wrapper_page_capacity,
            "<!doctype html><html><head><style>"
            "@keyframes absent{from{opacity:.1}to{opacity:.2}}"
            ".motion-target{animation:absent 1s linear}"
            "</style></head><body>");
        CHECK(written > 0 && (size_t) written < motion_wrapper_page_capacity);
        motion_wrapper_page_length = written > 0 ? (size_t) written : 0;
        for (size_t node = 0; node < 384u; node++) {
            static const char ordinary[] = "<div></div>";
            CHECK(motion_wrapper_page_length + sizeof(ordinary)
                  < motion_wrapper_page_capacity);
            memcpy(motion_wrapper_page + motion_wrapper_page_length,
                   ordinary, sizeof(ordinary) - 1u);
            motion_wrapper_page_length += sizeof(ordinary) - 1u;
        }
        for (size_t node = 0; node < 128u; node++) {
            static const char styled[] = "<div style='color:red'></div>";
            CHECK(motion_wrapper_page_length + sizeof(styled)
                  < motion_wrapper_page_capacity);
            memcpy(motion_wrapper_page + motion_wrapper_page_length,
                   styled, sizeof(styled) - 1u);
            motion_wrapper_page_length += sizeof(styled) - 1u;
        }
        static const char close_page[] = "</body></html>";
        memcpy(motion_wrapper_page + motion_wrapper_page_length,
               close_page, sizeof(close_page));
        motion_wrapper_page_length += sizeof(close_page) - 1u;
    }
    PocDocument motion_wrapper_document = {0};
    CHECK(motion_wrapper_page != NULL
          && document_parse(
              &motion_wrapper_document, &budget, motion_wrapper_page,
              motion_wrapper_page_length, 37));
    ScriptResult motion_wrapper_result = {0};
    ScriptRuntime *motion_wrapper_runtime = script_runtime_create_configured(
        &motion_wrapper_document, &budget, 4u * MIB, 1000,
        "https://motion-wrapper.test/", &deterministic_tick_options,
        &motion_wrapper_result);
    bool motion_wrapper_started = motion_wrapper_runtime != NULL
        && script_runtime_evaluate_diagnostic(
            motion_wrapper_runtime,
            "document.body.className='motion-scan-trigger';"
            "pocSummary='pending'",
            "<motion-wrapper-start>", &motion_wrapper_result)
        && script_runtime_advance(
            motion_wrapper_runtime, 16, 16, &motion_wrapper_result);
    if (!motion_wrapper_started) {
        fprintf(stderr, "motion wrapper setup summary=%s error=%s\n",
                motion_wrapper_result.summary, motion_wrapper_result.error);
    }
    CHECK(motion_wrapper_started);
    if (motion_wrapper_result.root_node_wrappers > 16u) {
        fprintf(stderr, "motion discovery retained %zu unrelated wrappers\n",
                motion_wrapper_result.root_node_wrappers);
    }
    CHECK(motion_wrapper_result.root_node_wrappers <= 16u);
    script_runtime_destroy(motion_wrapper_runtime);
    document_destroy(&motion_wrapper_document);
    free(motion_wrapper_page);

    puts("test: motion candidate ceiling still applies later CSS overrides");
    size_t motion_override_capacity = 32u * 1024u;
    char *motion_override_page = malloc(motion_override_capacity);
    CHECK(motion_override_page != NULL);
    size_t motion_override_length = 0;
    if (motion_override_page != NULL) {
        int written = snprintf(
            motion_override_page, motion_override_capacity,
            "<!doctype html><html><head><style>"
            "@keyframes base{from{opacity:.1}to{opacity:.2}}"
            "@keyframes override{from{opacity:.3}to{opacity:.4}}"
            "@keyframes below{from{opacity:.5}to{opacity:.6}}"
            ".all{animation:base 1s linear}"
            "#last{animation:override 1s linear}"
            "#last2{animation:below 1s linear}"
            "</style></head><body>");
        CHECK(written > 0 && (size_t) written < motion_override_capacity);
        motion_override_length = written > 0 ? (size_t) written : 0;
        for (size_t node = 0; node < 128u; node++) {
            char element[96];
            int element_length = snprintf(
                element, sizeof(element),
                node == 127u ? "<div class=all id=last></div>"
                             : "<div class=all></div>");
            CHECK(element_length > 0
                  && motion_override_length + (size_t) element_length
                         < motion_override_capacity);
            memcpy(motion_override_page + motion_override_length,
                   element, (size_t) element_length);
            motion_override_length += (size_t) element_length;
        }
        static const char close_page[] = "</body></html>";
        memcpy(motion_override_page + motion_override_length,
               close_page, sizeof(close_page));
        motion_override_length += sizeof(close_page) - 1u;
    }
    PocDocument motion_override_document = {0};
    CHECK(motion_override_page != NULL
          && document_parse(
              &motion_override_document, &budget, motion_override_page,
              motion_override_length, 37));
    ScriptResult motion_override_result = {0};
    ScriptRuntime *motion_override_runtime = script_runtime_create_configured(
        &motion_override_document, &budget, 5u * MIB, 1000,
        "https://motion-override.test/", &deterministic_tick_options,
        &motion_override_result);
    CHECK(motion_override_runtime != NULL
          && script_runtime_evaluate_diagnostic(
              motion_override_runtime,
              "document.body.className='motion-scan-trigger';"
              "pocSummary='pending'",
              "<motion-override-start>", &motion_override_result)
          && test_motion_settle(motion_override_runtime, &motion_override_result)
          && script_runtime_evaluate_diagnostic(
              motion_override_runtime,
              "pocSummary=Number(document.getElementById('last').style.opacity)"
              "===0.4?'MOTION-OVERRIDE-OK':'MOTION-OVERRIDE-BAD:'+"
              "document.getElementById('last').style.opacity",
              "<motion-override-check>", &motion_override_result));
    if (strcmp(motion_override_result.summary, "MOTION-OVERRIDE-OK") != 0) {
        fprintf(stderr, "motion override summary=%s error=%s\n",
                motion_override_result.summary, motion_override_result.error);
    }
    CHECK(strcmp(motion_override_result.summary, "MOTION-OVERRIDE-OK") == 0);
    puts("test: motion CSS override remains correct below candidate ceiling");
    bool motion_override_below_started = script_runtime_evaluate_diagnostic(
              motion_override_runtime,
              "const first=document.querySelector('.all');"
              "first.parentNode.removeChild(first);"
              "document.getElementById('last').style.removeProperty('opacity');"
              "document.getElementById('last').id='last2';"
              "document.body.className='motion-scan-below';"
              "pocSummary='pending'",
              "<motion-override-below-start>", &motion_override_result);
    bool motion_override_below_advanced = motion_override_below_started
          && test_motion_settle(motion_override_runtime, &motion_override_result);
    bool motion_override_below_checked = motion_override_below_advanced
          && script_runtime_evaluate_diagnostic(
              motion_override_runtime,
              "pocSummary=Number(document.getElementById('last2').style.opacity)"
              "===0.6?'MOTION-OVERRIDE-BELOW-OK':'MOTION-OVERRIDE-BELOW-BAD'",
              "<motion-override-below-check>", &motion_override_result);
    if (!motion_override_below_started || !motion_override_below_advanced
        || !motion_override_below_checked
        || strcmp(motion_override_result.summary,
                  "MOTION-OVERRIDE-BELOW-OK") != 0) {
        fprintf(stderr,
                "motion below start=%d advance=%d check=%d summary=%s error=%s\n",
                motion_override_below_started,
                motion_override_below_advanced,
                motion_override_below_checked,
                motion_override_result.summary, motion_override_result.error);
    }
    CHECK(motion_override_below_started && motion_override_below_advanced
          && motion_override_below_checked
          && strcmp(motion_override_result.summary,
                    "MOTION-OVERRIDE-BELOW-OK") == 0);
    script_runtime_destroy(motion_override_runtime);
    document_destroy(&motion_override_document);
    free(motion_override_page);

    puts("test: motion candidate ceiling still applies inline overrides");
    char *motion_inline_override_page = malloc(motion_override_capacity);
    CHECK(motion_inline_override_page != NULL);
    size_t motion_inline_override_length = 0;
    if (motion_inline_override_page != NULL) {
        int written = snprintf(
            motion_inline_override_page, motion_override_capacity,
            "<!doctype html><html><head><style>"
            "@keyframes base{from{opacity:.1}to{opacity:.2}}"
            "@keyframes override{from{opacity:.3}to{opacity:.4}}"
            "@keyframes below{from{opacity:.5}to{opacity:.6}}"
            ".all{animation:base 1s linear}"
            "</style></head><body>");
        CHECK(written > 0 && (size_t) written < motion_override_capacity);
        motion_inline_override_length = written > 0 ? (size_t) written : 0;
        for (size_t node = 0; node < 128u; node++) {
            char element[128];
            int element_length = snprintf(
                element, sizeof(element),
                node == 127u
                    ? "<div class=all id=last style='animation:override 1s linear'></div>"
                    : "<div class=all></div>");
            CHECK(element_length > 0
                  && motion_inline_override_length + (size_t) element_length
                         < motion_override_capacity);
            memcpy(motion_inline_override_page + motion_inline_override_length,
                   element, (size_t) element_length);
            motion_inline_override_length += (size_t) element_length;
        }
        static const char close_page[] = "</body></html>";
        memcpy(motion_inline_override_page + motion_inline_override_length,
               close_page, sizeof(close_page));
        motion_inline_override_length += sizeof(close_page) - 1u;
    }
    PocDocument motion_inline_override_document = {0};
    CHECK(motion_inline_override_page != NULL
          && document_parse(
              &motion_inline_override_document, &budget,
              motion_inline_override_page, motion_inline_override_length, 37));
    ScriptResult motion_inline_override_result = {0};
    ScriptRuntime *motion_inline_override_runtime =
        script_runtime_create_configured(
            &motion_inline_override_document, &budget, 5u * MIB, 1000,
            "https://motion-inline-override.test/",
            &deterministic_tick_options, &motion_inline_override_result);
    CHECK(motion_inline_override_runtime != NULL
          && script_runtime_evaluate_diagnostic(
              motion_inline_override_runtime,
              "document.body.className='motion-scan-trigger';"
              "pocSummary='pending'",
              "<motion-inline-override-start>",
              &motion_inline_override_result)
          && test_motion_settle(motion_inline_override_runtime, &motion_inline_override_result)
          && script_runtime_evaluate_diagnostic(
              motion_inline_override_runtime,
              "pocSummary=Number(document.getElementById('last').style.opacity)"
              "===0.4?'MOTION-INLINE-OVERRIDE-OK':"
              "'MOTION-INLINE-OVERRIDE-BAD:'+document.getElementById('last')"
              ".style.opacity",
              "<motion-inline-override-check>",
              &motion_inline_override_result));
    if (strcmp(motion_inline_override_result.summary,
               "MOTION-INLINE-OVERRIDE-OK") != 0) {
        fprintf(stderr, "motion inline override summary=%s error=%s\n",
                motion_inline_override_result.summary,
                motion_inline_override_result.error);
    }
    CHECK(strcmp(motion_inline_override_result.summary,
                 "MOTION-INLINE-OVERRIDE-OK") == 0);
    puts("test: motion inline override remains correct below candidate ceiling");
    CHECK(script_runtime_evaluate_diagnostic(
              motion_inline_override_runtime,
              "document.querySelector('.all').remove();"
              "document.getElementById('last').style.removeProperty('opacity');"
              "document.getElementById('last').style.animation='below 1s linear';"
              "document.body.className='motion-inline-scan-below';"
              "pocSummary='pending'",
              "<motion-inline-override-below-start>",
              &motion_inline_override_result)
          && test_motion_settle(motion_inline_override_runtime, &motion_inline_override_result)
          && script_runtime_evaluate_diagnostic(
              motion_inline_override_runtime,
              "pocSummary=Number(document.getElementById('last').style.opacity)"
              "===0.6?'MOTION-INLINE-OVERRIDE-BELOW-OK':"
              "'MOTION-INLINE-OVERRIDE-BELOW-BAD'",
              "<motion-inline-override-below-check>",
              &motion_inline_override_result)
          && strcmp(motion_inline_override_result.summary,
                    "MOTION-INLINE-OVERRIDE-BELOW-OK") == 0);
    script_runtime_destroy(motion_inline_override_runtime);
    document_destroy(&motion_inline_override_document);
    free(motion_inline_override_page);

    puts("test: reduced-motion mode resolves one static stylesheet state");
    ScriptResult stylesheet_animation_result;
    ScriptRuntimeOptions stylesheet_animation_options =
        deterministic_tick_options;
    stylesheet_animation_options.defer_document_scripts = false;
    ScriptRuntime *stylesheet_animation_runtime =
        script_runtime_create_configured(
            &deterministic_tick_document, &budget, 4u * MIB, 1000,
            "https://motion.test/", &stylesheet_animation_options,
            &stylesheet_animation_result);
    CHECK(stylesheet_animation_runtime != NULL
          && stylesheet_animation_result.bootstrap_lazy_module_loads == 0);
    static const char stylesheet_animation_source[] =
        "(()=>{const style=document.createElement('style'),"
        "box=document.createElement('div');"
        "style.textContent='.unrelated{color:red;margin:2px}'.repeat(32)"
        "+'@keyframes pulse{from{opacity:0;transform:translateY(800px)}'"
        "+'to{opacity:1;transform:translateY(20px)}}.motion-probe{'"
        "+'AnImAtIoN:pulse 32ms linear;animation-timeline:scroll()}';"
        "box.className='motion-probe';"
        "box.setAttribute('style','color:blue;margin:1px');"
        "document.head.appendChild(style);document.body.appendChild(box);"
        "queueMicrotask(()=>{globalThis.pocSummary="
        "matchMedia('(prefers-reduced-motion:reduce)').matches"
        "&&__tilefinchRootCensus.motionScans===1&&box.style.opacity==='1'"
        "&&__tilefinchRootCensus.motionDeclarationParses<=8"
        "&&box.style.transform==='none'"
        "?'STYLESHEET-MOTION-STATIC':'STYLESHEET-MOTION-BAD:'+"
        "[__tilefinchRootCensus.motionScans,box.style.opacity,"
        "box.style.transform].join(',')});"
        "globalThis.pocSummary='STYLESHEET-MOTION-PENDING';})()";
    CHECK(stylesheet_animation_runtime != NULL
          && script_runtime_evaluate_diagnostic(
              stylesheet_animation_runtime, stylesheet_animation_source,
              "<stylesheet-animation>", &stylesheet_animation_result));
    for (size_t tick = 0; tick < 2
                          && strcmp(stylesheet_animation_result.summary,
                                    "STYLESHEET-MOTION-STATIC") != 0;
         tick++) {
        CHECK(script_runtime_advance(
            stylesheet_animation_runtime, 16, 16,
            &stylesheet_animation_result));
    }
    if (strcmp(stylesheet_animation_result.summary,
               "STYLESHEET-MOTION-STATIC") != 0) {
        fprintf(stderr, "stylesheet animation summary=%s error=%s\n",
                stylesheet_animation_result.summary,
                stylesheet_animation_result.error);
    }
    CHECK(stylesheet_animation_result.success
          && strcmp(stylesheet_animation_result.summary,
                    "STYLESHEET-MOTION-STATIC") == 0
          && stylesheet_animation_result.bootstrap_lazy_module_loads == 1
          && stylesheet_animation_result.bootstrap_lazy_module_failures == 0);

    puts("test: a reduced-motion exit still exposes the page underneath");
    CHECK(script_runtime_evaluate_diagnostic(
        stylesheet_animation_runtime,
        "(()=>{const style=document.createElement('style');"
        "style.textContent='@keyframes closeoverlay{from{opacity:1}50%{opacity:0}'"
        "+'to{opacity:0;height:0;bottom:unset;z-index:-1}}'"
        "+'@keyframes partialend{from{opacity:1}50%{opacity:0}}'"
        "+'@keyframes partialstart{50%{opacity:0}to{opacity:1}}'"
        "+'.closing{animation:closeoverlay .5s linear forwards}'"
        "+'.replacement{animation:missing .5s linear forwards}'"
        "+'.looping{animation:closeoverlay .5s linear infinite}'"
        "+'.longhand{animation:closeoverlay .5s;animation-fill-mode:both}'"
        "+'@keyframes halfvisible{from{opacity:1}50%{opacity:1}to{opacity:0}}'"
        "+'.fraction{animation:halfvisible .5s linear 0.5 forwards}'"
        "+'.zero{animation:closeoverlay .5s linear both;animation-iteration-count:0}'"
        "+'.implicitEnd{animation:partialend .5s linear forwards}'"
        "+'.implicitStart{animation:partialstart .5s linear reverse forwards}';"
        "globalThis.exitSheet=style;"
        "document.head.appendChild(style);globalThis.overlay=document.createElement('div');"
        "overlay.style.height='40px';overlay.className='closing';"
        "globalThis.looping=document.createElement('div');looping.className='looping';"
        "globalThis.longhand=document.createElement('div');longhand.className='longhand';"
        "globalThis.fraction=document.createElement('div');fraction.className='fraction';"
        "globalThis.zero=document.createElement('div');zero.className='zero';"
        "globalThis.implicitEnd=document.createElement('div');"
        "globalThis.implicitStart=document.createElement('div');"
        "implicitEnd.className='implicitEnd';implicitEnd.style.opacity='0.8';"
        "implicitStart.className='implicitStart';implicitStart.style.opacity='0.7';"
        "document.body.append(overlay,looping,longhand,implicitEnd,implicitStart,fraction,zero);"
        "__tilefinchMaybeStartMotion();pocSummary='EXIT-PENDING'})()",
        "<motion-exit>", &stylesheet_animation_result));
    CHECK(test_motion_settle(stylesheet_animation_runtime, &stylesheet_animation_result));
    CHECK(script_runtime_evaluate_diagnostic(
        stylesheet_animation_runtime,
        "pocSummary=[overlay.style.opacity,parseFloat(overlay.style.height),overlay.style.bottom,"
        "overlay.style.zIndex,looping.style.opacity,looping.style.height,longhand.style.opacity,"
        "implicitEnd.style.opacity,implicitStart.style.opacity,"
        "fraction.style.opacity,zero.style.opacity].join('|')",
        "<motion-exit-styles>", &stylesheet_animation_result));
    bool implicit_endpoints_preserved = strcmp(stylesheet_animation_result.summary,
        "0|0|unset|-1|1||0|0.8|0.7|1|1") == 0;
    if (!implicit_endpoints_preserved)
        fprintf(stderr, "motion endpoints: %s\n", stylesheet_animation_result.summary);
    CHECK(script_runtime_evaluate_diagnostic(stylesheet_animation_runtime,
        "overlay.className='replacement';pocSummary='RESTORE-PENDING'",
        "<motion-exit-remove>", &stylesheet_animation_result));
    CHECK(test_motion_settle(stylesheet_animation_runtime, &stylesheet_animation_result));
    CHECK(script_runtime_evaluate_diagnostic(stylesheet_animation_runtime,
        "pocSummary=[overlay.style.opacity,overlay.style.height,overlay.style.bottom,"
        "overlay.style.zIndex].join('|');overlay.className='closing'",
        "<motion-exit-restore>", &stylesheet_animation_result));
    bool unresolved_restored =
        strcmp(stylesheet_animation_result.summary, "|40px||") == 0;
    if (!unresolved_restored)
        fprintf(stderr, "motion replacement: %s\n", stylesheet_animation_result.summary);
    CHECK(test_motion_settle(stylesheet_animation_runtime, &stylesheet_animation_result));
    CHECK(script_runtime_evaluate_diagnostic(
        stylesheet_animation_runtime,
        "pocSummary=overlay.style.opacity;"
        "exitSheet.textContent='.closing{animation:closeoverlay .5s linear forwards}'",
        "<motion-drop-keyframes>", &stylesheet_animation_result));
    CHECK(strcmp(stylesheet_animation_result.summary, "0") == 0);
    CHECK(test_motion_settle(stylesheet_animation_runtime, &stylesheet_animation_result));
    CHECK(script_runtime_evaluate_diagnostic(
        stylesheet_animation_runtime,
        "pocSummary=[overlay.style.opacity,overlay.style.height,overlay.style.zIndex].join('|');"
        "overlay.remove();looping.remove();longhand.remove();"
        "implicitEnd.remove();implicitStart.remove();fraction.remove();zero.remove();exitSheet.remove()",
        "<motion-drop-keyframes-restore>", &stylesheet_animation_result));
    CHECK(strcmp(stylesheet_animation_result.summary, "|40px|") == 0);
    CHECK(implicit_endpoints_preserved && unresolved_restored);

    puts("test: reduced-motion CSS animations retain lifecycle events");
    static const char stylesheet_animation_lifecycle_source[] =
        "(()=>{const style=document.createElement('style'),"
        "box=document.createElement('div'),events=[];"
        "style.textContent='@keyframes eventpulse{from{opacity:.5}'"
        "+'to{opacity:1}}.event-probe{animation:eventpulse 32ms linear '"
        "+'16ms 2}';box.className='event-probe';"
        "box.addEventListener('animationstart',event=>events.push('start:'"
        "+event.animationName));box.addEventListener('animationiteration',"
        "event=>events.push('iteration:'+event.elapsedTime));"
        "box.addEventListener('animationend',event=>{events.push('end:'"
        "+event.elapsedTime);globalThis.pocSummary=events.join(',')});"
        "document.head.appendChild(style);document.body.appendChild(box);"
        "__tilefinchMaybeStartMotion();globalThis.pocSummary='EVENTS-PENDING'"
        "})()";
    CHECK(script_runtime_evaluate_diagnostic(
              stylesheet_animation_runtime,
              stylesheet_animation_lifecycle_source,
              "<stylesheet-animation-lifecycle>",
              &stylesheet_animation_result));
    for (size_t tick = 0; tick < 8
                          && strcmp(stylesheet_animation_result.summary,
                                    "start:eventpulse,iteration:0.032,end:0.064")
                                 != 0;
         tick++) {
        CHECK(script_runtime_advance(
            stylesheet_animation_runtime, 16, 16,
            &stylesheet_animation_result));
    }
    if (strcmp(stylesheet_animation_result.summary,
               "start:eventpulse,iteration:0.032,end:0.064") != 0) {
        fprintf(stderr, "stylesheet animation lifecycle summary=%s error=%s\n",
                stylesheet_animation_result.summary,
                stylesheet_animation_result.error);
    }
    CHECK(stylesheet_animation_result.success
          && strcmp(stylesheet_animation_result.summary,
                    "start:eventpulse,iteration:0.032,end:0.064") == 0);

    puts("test: closed shadow CSS animations retain lifecycle events");
    static const char shadow_animation_lifecycle_source[] =
        "(()=>{const host=document.createElement('div'),"
        "root=host.attachShadow({mode:'closed'}),"
        "style=document.createElement('style'),box=document.createElement('div');"
        "style.textContent='@keyframes shadowpulse{from{opacity:.5}'"
        "+'to{opacity:1}}.shadow-probe{animation:shadowpulse 32ms linear}';"
        "box.className='shadow-probe';box.addEventListener('animationstart',"
        "()=>{globalThis.pocSummary='SHADOW-START'});"
        "box.addEventListener('animationend',event=>{globalThis.pocSummary="
        "'SHADOW-END:'+event.animationName;host.remove()});root.appendChild(style);"
        "root.appendChild(box);document.body.appendChild(host);"
        "__tilefinchMaybeStartMotion();globalThis.pocSummary='SHADOW-PENDING'"
        "})()";
    CHECK(script_runtime_evaluate_diagnostic(
              stylesheet_animation_runtime,
              shadow_animation_lifecycle_source,
              "<shadow-animation-lifecycle>",
              &stylesheet_animation_result));
    for (size_t tick = 0; tick < 6
                          && strcmp(stylesheet_animation_result.summary,
                                    "SHADOW-END:shadowpulse") != 0;
         tick++) {
        CHECK(script_runtime_advance(
            stylesheet_animation_runtime, 16, 16,
            &stylesheet_animation_result));
    }
    if (strcmp(stylesheet_animation_result.summary,
               "SHADOW-END:shadowpulse") != 0) {
        fprintf(stderr, "shadow animation lifecycle summary=%s error=%s\n",
                stylesheet_animation_result.summary,
                stylesheet_animation_result.error);
    }
    CHECK(stylesheet_animation_result.success
          && strcmp(stylesheet_animation_result.summary,
                    "SHADOW-END:shadowpulse") == 0);

    puts("test: bounded native text prefixes preserve textContent semantics");
    static const char bounded_text_prefix_source[] =
        "(()=>{const style=document.createElement('style');"
        "style.append(document.createTextNode('\\u00e9a'),"
        "document.createTextNode('bc'));document.head.appendChild(style);"
        "const complete=style.textContent,prefix="
        "__tilefinchGetTextPrefix(style.__handle,3,4096),"
        "oneNode=__tilefinchGetTextPrefix(style.__handle,16,2),"
        "allNodes=__tilefinchGetTextPrefix(style.__handle,16,3),"
        "box=document.createElement('div');"
        "box.setAttribute('style','\\u00e9abc');"
        "document.body.appendChild(box);"
        "const attr=__tilefinchGetStyleAttributePrefix(box.__handle,3);"
        "const astral=document.createElement('style');"
        "astral.textContent='\\u{1f600}X';"
        "const short=__tilefinchGetTextPrefix(astral.__handle,3,16),"
        "whole=__tilefinchGetTextPrefix(astral.__handle,4,16),"
        "empty=__tilefinchGetTextPrefix(astral.__handle,0,16);"
        "globalThis.pocSummary=complete==='\\u00e9abc'"
        "&&prefix.text==='\\u00e9a'&&prefix.nodes===2&&prefix.bytes===3"
        "&&oneNode.text==='\\u00e9a'&&oneNode.nodes===2&&oneNode.bytes===3"
        "&&allNodes.text==='\\u00e9abc'&&allNodes.nodes===3&&allNodes.bytes===5"
        "&&attr==='\\u00e9a'&&box.getAttribute('style')==='\\u00e9abc'"
        "&&short.text===''&&short.bytes===0"
        "&&whole.text==='\\u{1f600}'&&whole.bytes===4"
        "&&empty.text===''&&empty.bytes===0&&empty.nodes===0"
        "?'BOUNDED-TEXT-PREFIX-OK':'BOUNDED-TEXT-PREFIX-BAD:'"
        "+[complete,prefix.text,prefix.nodes,oneNode.text,oneNode.nodes,"
        "allNodes.text,allNodes.nodes,attr].join('|')})()";
    CHECK(script_runtime_evaluate_diagnostic(
              stylesheet_animation_runtime, bounded_text_prefix_source,
              "<bounded-text-prefix>", &stylesheet_animation_result)
          && stylesheet_animation_result.success
          && strcmp(stylesheet_animation_result.summary,
                    "BOUNDED-TEXT-PREFIX-OK") == 0);

    puts("test: bounded text prefix charges textless descendants");
    static const char bounded_textless_start_source[] =
        "globalThis.__boundedTextless=document.createElement('style');"
        "__boundedTextless.appendChild(document.createTextNode('x'));"
        "document.head.appendChild(__boundedTextless)";
    static const char bounded_textless_finish_source[] =
        "(()=>{const prefix=__tilefinchGetTextPrefix("
        "__boundedTextless.__handle,16,128);"
        "globalThis.pocSummary=prefix.text==='x'"
        "&&prefix.nodes===128?'BOUNDED-TEXTLESS-NODES-OK':"
        "'BOUNDED-TEXTLESS-NODES-BAD:'+"
        "[prefix.text,prefix.nodes].join('|')})()";
    CHECK(script_runtime_evaluate_diagnostic(
        stylesheet_animation_runtime, bounded_textless_start_source,
        "<bounded-textless-start>", &stylesheet_animation_result));
    lxb_dom_node_t *textless_style = NULL;
    lxb_dom_node_t *textless_root = lxb_dom_interface_node(
        deterministic_tick_document.html);
    lxb_dom_node_t *textless_at = textless_root;
    for (size_t visited = 0; textless_at != NULL && visited < 512; visited++) {
        size_t name_length = 0;
        const char *name = document_element_name(textless_at, &name_length);
        if (name != NULL && name_length == 5
            && strncasecmp(name, "style", 5) == 0) {
            textless_style = textless_at;
        }
        if (textless_at->first_child != NULL) {
            textless_at = textless_at->first_child;
            continue;
        }
        while (textless_at != NULL && textless_at != textless_root
               && textless_at->next == NULL) {
            textless_at = textless_at->parent;
        }
        textless_at = textless_at == NULL || textless_at == textless_root
            ? NULL : textless_at->next;
    }
    CHECK(textless_style != NULL);
    BudgetAllocationOwner textless_owner = document_allocation_owner_enter(
        &deterministic_tick_document);
    for (size_t child = 0; child < 128 && textless_style != NULL; child++) {
        static const lxb_char_t tag[] = "i";
        lxb_dom_element_t *empty = lxb_dom_document_create_element(
            &deterministic_tick_document.html->dom_document,
            tag, sizeof(tag) - 1u, NULL);
        CHECK(empty != NULL
              && lxb_dom_node_append_child(
                     textless_style, lxb_dom_interface_node(empty))
                     == LXB_DOM_EXCEPTION_OK);
    }
    document_allocation_owner_leave(
        &deterministic_tick_document, textless_owner);
    bool bounded_textless_ok = script_runtime_evaluate_diagnostic(
        stylesheet_animation_runtime, bounded_textless_finish_source,
        "<bounded-textless-prefix>", &stylesheet_animation_result);
    if (!bounded_textless_ok
        || strcmp(stylesheet_animation_result.summary,
                  "BOUNDED-TEXTLESS-NODES-OK") != 0) {
        fprintf(stderr, "bounded textless summary=%s error=%s\n",
                stylesheet_animation_result.summary,
                stylesheet_animation_result.error);
    }
    CHECK(bounded_textless_ok
          && stylesheet_animation_result.success
          && strcmp(stylesheet_animation_result.summary,
                    "BOUNDED-TEXTLESS-NODES-OK") == 0);

    puts("test: motion saturation reveals final authored state");
    static const char saturated_animation_source[] =
        "(()=>{const animations=[];let last=null;"
        "for(let i=0;i<40;i++){const box=document.createElement('div');"
        "box.style.opacity='0';document.body.appendChild(box);last=box;"
        "animations.push(box.animate([{opacity:'0'},{opacity:'1'}],"
        "{duration:1000,fill:'forwards'}));}"
        /* No stylesheet is attached here, so computed style reads the
           page's own declaration: check the drawn one. */
        "const drawn=/opacity: ?1/.test(last.getAttribute('style'));"
        "globalThis.pocSummary=drawn"
        "&&animations[39].playState==='finished'"
        "?'MOTION-SATURATION-REVEALS-FINAL'"
        ":'MOTION-SATURATION-HID-CONTENT:'"
        "+[last.getAttribute('style'),"
        "animations[39].playState].join(',');"
        "for(const animation of animations)animation.cancel();})()";
    CHECK(script_runtime_evaluate_diagnostic(
              stylesheet_animation_runtime, saturated_animation_source,
              "<saturated-animation>", &stylesheet_animation_result));
    if (strcmp(stylesheet_animation_result.summary,
               "MOTION-SATURATION-REVEALS-FINAL") != 0) {
        fprintf(stderr, "saturated animation summary=%s error=%s\n",
                stylesheet_animation_result.summary,
                stylesheet_animation_result.error);
    }
    CHECK(stylesheet_animation_result.success
          && strcmp(stylesheet_animation_result.summary,
                    "MOTION-SATURATION-REVEALS-FINAL") == 0);
    script_runtime_destroy(stylesheet_animation_runtime);

    puts("test: oversized style motion scans retain only a bounded prefix");
    size_t oversized_motion_baseline = budget.current;
    size_t oversized_motion_budget_limit = budget.limit;
    CHECK(budget.limit <= SIZE_MAX - 8u * MIB);
    budget.limit += 8u * MIB;
    static const char oversized_motion_page[] =
        "<!doctype html><html><head><style></style></head><body>"
        "<div id=oversized-motion class=oversized-motion>VISIBLE</div>"
        "</body></html>";
    static const char oversized_motion_css_prefix[] =
        "@keyframes huge{from{opacity:0}to{opacity:1}}"
        ".oversized-motion{animation:huge 1s linear}/*";
    const size_t oversized_motion_padding = 5u * MIB;
    PocDocument oversized_motion_document = {0};
    CHECK(document_parse(
        &oversized_motion_document, &budget, oversized_motion_page,
        sizeof(oversized_motion_page) - 1u, 17));
    ScriptResult oversized_motion_result = {0};
    ScriptRuntimeOptions oversized_motion_options =
        deterministic_tick_options;
    oversized_motion_options.defer_document_scripts = false;
    ScriptRuntime *oversized_motion_runtime =
        script_runtime_create_configured(
            &oversized_motion_document, &budget, 6u * MIB, 5000,
            "https://oversized-motion.test/", &oversized_motion_options,
            &oversized_motion_result);
    CHECK(oversized_motion_runtime != NULL);
    if (oversized_motion_runtime != NULL) {
        lxb_dom_node_t *root = lxb_dom_interface_node(
            oversized_motion_document.html);
        lxb_dom_node_t *style_node = NULL;
        lxb_dom_node_t *at = root;
        for (size_t visited = 0; at != NULL && visited < 64; visited++) {
            size_t name_length = 0;
            const char *name = document_element_name(at, &name_length);
            if (name != NULL && name_length == 5
                && strncasecmp(name, "style", 5) == 0) {
                style_node = at;
                break;
            }
            if (at->first_child != NULL) {
                at = at->first_child;
                continue;
            }
            while (at != NULL && at != root && at->next == NULL) {
                at = at->parent;
            }
            at = at == NULL || at == root ? NULL : at->next;
        }
        const size_t oversized_motion_text_length =
            sizeof(oversized_motion_css_prefix) - 1u
            + oversized_motion_padding + 2u;
        char *oversized_motion_text = malloc(
            oversized_motion_text_length);
        CHECK(style_node != NULL && oversized_motion_text != NULL);
        if (style_node != NULL && oversized_motion_text != NULL) {
            memcpy(oversized_motion_text, oversized_motion_css_prefix,
                   sizeof(oversized_motion_css_prefix) - 1u);
            memset(oversized_motion_text
                       + sizeof(oversized_motion_css_prefix) - 1u,
                   ' ', oversized_motion_padding);
            oversized_motion_text[oversized_motion_text_length - 2u] = '*';
            oversized_motion_text[oversized_motion_text_length - 1u] = '/';
            BudgetAllocationOwner previous = document_allocation_owner_enter(
                &oversized_motion_document);
            lxb_dom_text_t *padding = lxb_dom_document_create_text_node(
                &oversized_motion_document.html->dom_document,
                (const lxb_char_t *) oversized_motion_text,
                oversized_motion_text_length);
            bool appended = padding != NULL
                && lxb_dom_node_append_child(
                       style_node, lxb_dom_interface_node(padding))
                       == LXB_DOM_EXCEPTION_OK;
            document_allocation_owner_leave(
                &oversized_motion_document, previous);
            CHECK(appended);
            if (padding != NULL && !appended) {
                lxb_dom_node_destroy_deep(lxb_dom_interface_node(padding));
            }
            free(oversized_motion_text);
        }
        size_t remaining = script_runtime_heap_remaining(
            oversized_motion_runtime);
        size_t rejections = script_runtime_heap_rejections(
            oversized_motion_runtime);
        /* The old style.textContent path needed one allocation larger than
           the entire remaining JS heap. */
        if (!(remaining < oversized_motion_padding
              && remaining > 384u * 1024u)) {
            fprintf(stderr,
                    "oversized motion pre-scan remaining=%zu padding=%zu\n",
                    remaining, oversized_motion_padding);
        }
        CHECK(remaining < oversized_motion_padding
              && remaining > 384u * 1024u);
        static const char oversized_motion_start[] =
            "(()=>{const style=document.querySelector('style'),"
            "prefix=__tilefinchGetTextPrefix(style.__handle,262144,4096);"
            "globalThis.pocSummary=prefix.text.startsWith('@keyframes huge')"
            "&&prefix.text.length===262144&&prefix.nodes===2"
            "?'OVERSIZED-MOTION-PENDING':"
            "'OVERSIZED-MOTION-PREFIX-BAD:'+"
            "[prefix.text.length,prefix.nodes].join(',');"
            "document.body.setAttribute('style','color:black');"
            "__tilefinchMaybeStartMotion();})()";
        bool oversized_motion_started = script_runtime_evaluate_diagnostic(
            oversized_motion_runtime, oversized_motion_start,
            "<oversized-motion-start>", &oversized_motion_result);
        if (!oversized_motion_started) {
            fprintf(stderr,
                    "oversized motion start failed summary=%s error=%s "
                    "remaining=%zu rejects=%zu budget=%zu/%zu\n",
                    oversized_motion_result.summary,
                    oversized_motion_result.error, remaining,
                    script_runtime_heap_rejections(
                        oversized_motion_runtime),
                    budget.current, budget.limit);
        }
        CHECK(oversized_motion_started);
        for (size_t tick = 0; tick < 4; tick++) {
            CHECK(script_runtime_advance(
                oversized_motion_runtime, 16, 16,
                &oversized_motion_result));
        }
        static const char oversized_motion_initial_check[] =
            "(()=>{const box=document.getElementById('oversized-motion');"
            "globalThis.pocSummary=__tilefinchRootCensus.motionScans>=1"
            "&&box.style.opacity==='1'?'OVERSIZED-MOTION-INITIAL-OK':"
            "'OVERSIZED-MOTION-INITIAL-BAD:'+"
            "[__tilefinchRootCensus.motionScans,box.style.opacity].join(',');"
            "box.className='oversized-motion changed'})()";
        CHECK(script_runtime_evaluate_diagnostic(
            oversized_motion_runtime, oversized_motion_initial_check,
            "<oversized-motion-initial-check>", &oversized_motion_result));
        for (size_t tick = 0; tick < 4; tick++) {
            CHECK(script_runtime_advance(
                oversized_motion_runtime, 16, 16,
                &oversized_motion_result));
        }
        static const char oversized_motion_mutation_check[] =
            "globalThis.pocSummary="
            "__tilefinchRootCensus.motionScans>=2"
            "?'OVERSIZED-MOTION-MUTATION-OK':"
            "'OVERSIZED-MOTION-MUTATION-BAD:'+"
            "__tilefinchRootCensus.motionScans";
        CHECK(script_runtime_evaluate_diagnostic(
            oversized_motion_runtime, oversized_motion_mutation_check,
            "<oversized-motion-mutation-check>",
            &oversized_motion_result));
        if (strcmp(oversized_motion_result.summary,
                   "OVERSIZED-MOTION-MUTATION-OK") != 0) {
            fprintf(stderr,
                    "oversized motion summary=%s error=%s remaining=%zu "
                    "rejects=%zu\n",
                    oversized_motion_result.summary,
                    oversized_motion_result.error, remaining,
                    script_runtime_heap_rejections(
                        oversized_motion_runtime));
        }
        CHECK(oversized_motion_result.success
              && strcmp(oversized_motion_result.summary,
                        "OVERSIZED-MOTION-MUTATION-OK") == 0
              && script_runtime_heap_rejections(
                     oversized_motion_runtime) == rejections);
        script_runtime_destroy(oversized_motion_runtime);
    }
    document_destroy(&oversized_motion_document);
    budget.limit = oversized_motion_budget_limit;
    CHECK(budget.current == oversized_motion_baseline);

    puts("test: oversized inline motion styles use the native byte prefix");
    size_t oversized_inline_baseline = budget.current;
    size_t oversized_inline_budget_limit = budget.limit;
    CHECK(budget.limit <= SIZE_MAX - 8u * MIB);
    budget.limit += 8u * MIB;
    static const char oversized_inline_page[] =
        "<!doctype html><html><head></head><body>"
        "<div id=oversized-inline>VISIBLE</div></body></html>";
    static const char oversized_inline_prefix[] =
        "animation:huge 1s linear;--nonascii:\xc3\xa9;";
    PocDocument oversized_inline_document = {0};
    CHECK(document_parse(
        &oversized_inline_document, &budget, oversized_inline_page,
        sizeof(oversized_inline_page) - 1u, 17));
    ScriptResult oversized_inline_result = {0};
    ScriptRuntimeOptions oversized_inline_options = deterministic_tick_options;
    oversized_inline_options.defer_document_scripts = false;
    ScriptRuntime *oversized_inline_runtime = script_runtime_create_configured(
        &oversized_inline_document, &budget, 6u * MIB, 5000,
        "https://oversized-inline.test/", &oversized_inline_options,
        &oversized_inline_result);
    CHECK(oversized_inline_runtime != NULL);
    if (oversized_inline_runtime != NULL) {
        const size_t inline_padding = 5u * MIB;
        const size_t inline_length = sizeof(oversized_inline_prefix) - 1u
            + inline_padding;
        char *inline_value = malloc(inline_length);
        lxb_dom_node_t *body = document_body_node(&oversized_inline_document);
        lxb_dom_node_t *inline_node = body != NULL ? body->first_child : NULL;
        CHECK(inline_value != NULL && inline_node != NULL);
        if (inline_value != NULL && inline_node != NULL) {
            memcpy(inline_value, oversized_inline_prefix,
                   sizeof(oversized_inline_prefix) - 1u);
            memset(inline_value + sizeof(oversized_inline_prefix) - 1u,
                   ' ', inline_padding);
            BudgetAllocationOwner previous = document_allocation_owner_enter(
                &oversized_inline_document);
            lxb_dom_attr_t *attribute = lxb_dom_element_set_attribute(
                lxb_dom_interface_element(inline_node),
                (const lxb_char_t *) "style", 5,
                (const lxb_char_t *) inline_value, inline_length);
            document_allocation_owner_leave(
                &oversized_inline_document, previous);
            CHECK(attribute != NULL);
            free(inline_value);
        }
        size_t remaining = script_runtime_heap_remaining(
            oversized_inline_runtime);
        size_t rejections = script_runtime_heap_rejections(
            oversized_inline_runtime);
        CHECK(remaining < inline_padding && remaining > 384u * 1024u);
        static const char oversized_inline_start[] =
            "(()=>{const box=document.getElementById('oversized-inline'),"
            "prefix=__tilefinchGetStyleAttributePrefix(box.__handle,38),"
            "utf8=new TextEncoder().encode(prefix);"
            "globalThis.pocSummary=prefix.startsWith('animation:huge')"
            "&&utf8.length===38&&prefix.endsWith('\\u00e9')"
            "?'OVERSIZED-INLINE-PENDING':'OVERSIZED-INLINE-PREFIX-BAD:'"
            "+[prefix,utf8.length].join('|');"
            "document.body.setAttribute('style','color:black');"
            "__tilefinchMaybeStartMotion();})()";
        bool oversized_inline_started = script_runtime_evaluate_diagnostic(
            oversized_inline_runtime, oversized_inline_start,
            "<oversized-inline-start>", &oversized_inline_result);
        if (!oversized_inline_started || !oversized_inline_result.success)
            fprintf(stderr, "oversized inline start interrupted=%u watchdog-ms=%lu error=%s\n",
                oversized_inline_result.interrupted,
                oversized_inline_result.watchdog_elapsed_ms,
                oversized_inline_result.error);
        CHECK(oversized_inline_started
              && oversized_inline_result.success
              && strcmp(oversized_inline_result.summary,
                        "OVERSIZED-INLINE-PENDING") == 0);
        for (size_t tick = 0; tick < 4; tick++) {
            CHECK(script_runtime_advance(
                oversized_inline_runtime, 16, 16,
                &oversized_inline_result));
        }
        static const char oversized_inline_check[] =
            "globalThis.pocSummary=__tilefinchRootCensus.motionScans>=1"
            "?'OVERSIZED-INLINE-OK':'OVERSIZED-INLINE-BAD:'"
            "+__tilefinchRootCensus.motionScans";
        CHECK(script_runtime_evaluate_diagnostic(
            oversized_inline_runtime, oversized_inline_check,
            "<oversized-inline-check>", &oversized_inline_result)
              && oversized_inline_result.success
              && strcmp(oversized_inline_result.summary,
                        "OVERSIZED-INLINE-OK") == 0
              && script_runtime_heap_rejections(
                     oversized_inline_runtime) == rejections);
        script_runtime_destroy(oversized_inline_runtime);
    }
    document_destroy(&oversized_inline_document);
    budget.limit = oversized_inline_budget_limit;
    CHECK(budget.current == oversized_inline_baseline);

    puts("test: deterministic clock source domains and stable callback samples");
    static const char deterministic_clock_sources_source[] =
        "(()=>{const origin=1700000000042,dateNow=Date.now(),"
        "dateFunction=Date(),dateConstructor=new Date().getTime(),"
        "performanceNow=performance.now(),automaticMark=performance.mark('auto'),"
        "explicitMark=performance.mark('explicit',{startTime:1}),"
        "implicitMeasure=performance.measure('implicit','explicit'),"
        "timeline=document.timeline.currentTime,event=new Event('probe'),"
        "eventTime=event.timeStamp,state={completed:0,io:false,idle:false,raf:[]};"
        "const synchronous=dateNow===origin&&typeof dateFunction==='string'"
        "&&dateConstructor===origin+2&&performanceNow===0"
        "&&automaticMark.startTime===1&&explicitMark.startTime===1"
        "&&implicitMeasure.startTime===1&&implicitMeasure.duration===1"
        "&&timeline===3&&eventTime===4&&event.timeStamp===eventTime"
        "&&performance.timing.navigationStart===performance.timeOrigin"
        "&&performance.navigation.type===0"
        "&&performance.navigation.redirectCount===0;"
        "const finish=()=>{if(state.completed===3)globalThis.pocSummary="
        "synchronous&&state.io&&state.idle&&state.raf.length===2"
        "&&state.raf[0]===22&&state.raf[1]===state.raf[0]"
        "?'CLOCK-SOURCES-OK':'CLOCK-SOURCES-FAILED:'+JSON.stringify(state);};"
        "const observer=new IntersectionObserver(entries=>{state.io="
        "entries.length===2&&entries[0].time===4"
        "&&entries[1].time===entries[0].time;observer.disconnect();"
        "state.completed++;finish();});observer.observe(document.body);"
        "observer.observe(document.documentElement);"
        "requestIdleCallback(deadline=>{const first=deadline.timeRemaining(),"
        "second=deadline.timeRemaining();state.idle=!deadline.didTimeout"
        "&&first===8&&second===7;state.completed++;finish();});"
        "const frame=timestamp=>{state.raf.push(timestamp);if(state.raf.length===2){"
        "state.completed++;finish();}};requestAnimationFrame(frame);"
        "requestAnimationFrame(frame);globalThis.pocSummary='CLOCK-SOURCES-PENDING';})()";
    ScriptResult deterministic_clock_sources_result;
    ScriptRuntime *deterministic_clock_sources_runtime =
        script_runtime_create_configured(
            &deterministic_tick_document, &budget, 4u * MIB, 1000,
            "https://clock-sources.test/", &deterministic_tick_options,
            &deterministic_clock_sources_result);
    CHECK(deterministic_clock_sources_runtime != NULL
          && script_runtime_evaluate_diagnostic(
              deterministic_clock_sources_runtime,
              deterministic_clock_sources_source,
              "<deterministic-clock-sources>",
              &deterministic_clock_sources_result)
          && script_runtime_advance(
              deterministic_clock_sources_runtime, 16, 8,
              &deterministic_clock_sources_result));
    if (strcmp(deterministic_clock_sources_result.summary,
               "CLOCK-SOURCES-OK") != 0) {
        fprintf(stderr, "deterministic clock sources summary=%s error=%s\n",
                deterministic_clock_sources_result.summary,
                deterministic_clock_sources_result.error);
    }
    ScriptDeterministicReplayDiagnostics source_diagnostics;
    CHECK(deterministic_clock_sources_result.success
          && strcmp(deterministic_clock_sources_result.summary,
                    "CLOCK-SOURCES-OK") == 0
          && script_runtime_deterministic_replay_diagnostics(
              deterministic_clock_sources_runtime, &source_diagnostics)
          && source_diagnostics.seed == 42
          && source_diagnostics.clock_origin_ms
                 == UINT64_C(1700000000042)
          && source_diagnostics.host_elapsed_ms == 16
          && source_diagnostics.wall_elapsed_ms == 19
          && source_diagnostics.monotonic_elapsed_ms == 22
          && source_diagnostics.wall_observations == 3
          && source_diagnostics.monotonic_observations == 6
          && source_diagnostics.monotonic_samples == 4
          && source_diagnostics.wall_elapsed_ms
                 == source_diagnostics.host_elapsed_ms
                    + source_diagnostics.wall_observations
          && source_diagnostics.monotonic_elapsed_ms
                 == source_diagnostics.host_elapsed_ms
                    + source_diagnostics.monotonic_observations
          && source_diagnostics.sources.date_now == 1
          && source_diagnostics.sources.date_function == 1
          && source_diagnostics.sources.date_constructor == 1
          && source_diagnostics.sources.performance_now == 1
          && source_diagnostics.sources.performance_mark == 1
          && source_diagnostics.sources.performance_measure == 1
          && source_diagnostics.sources.animation_timeline == 1
          && source_diagnostics.sources
                 .idle_deadline_time_remaining == 2
          && source_diagnostics.sources.animation_frame == 1
          && source_diagnostics.sources.event_timestamp == 1
          && source_diagnostics.sources.intersection_observer == 1
          && source_diagnostics.sources.idle_callback_start == 1);
    script_runtime_destroy(deterministic_clock_sources_runtime);
    puts("test: explicit replay snapshot freezes civil time but not timers");
    char fixed_wall_error[256] = {0};
    bool fixed_wall_started = fetch_trace_replay_begin(
              TILEFINCH_TEST_SOURCE_DIR "/fixtures/http-fixed-wall-clock",
              fixed_wall_error, sizeof(fixed_wall_error));
    if (!fixed_wall_started) fprintf(stderr, "fixed wall trace: %s\n", fixed_wall_error);
    CHECK(fixed_wall_started && fetch_trace_fixed_wall_clock());
    ScriptResult fixed_wall_result;
    ScriptRuntime *fixed_wall_runtime = script_runtime_create_configured(
        &deterministic_tick_document, &budget, 4u * MIB, 1000,
        "https://clock-snapshot.test/", &deterministic_tick_options,
        &fixed_wall_result);
    CHECK(fixed_wall_runtime != NULL
          && script_runtime_evaluate_diagnostic(
              fixed_wall_runtime,
              "globalThis.fixedWallStart=Date.now();"
              "globalThis.fixedWallSame=new Date().getTime()===fixedWallStart;"
              "setTimeout(()=>{globalThis.pocSummary=fixedWallSame"
              "&&Date.now()===fixedWallStart&&performance.now()>=16"
              "?'FIXED-WALL-OK':'FIXED-WALL-BAD';},8)",
              "<fixed-wall-start>", &fixed_wall_result)
          && script_runtime_advance(fixed_wall_runtime, 16, 8, &fixed_wall_result));
    ScriptDeterministicReplayDiagnostics fixed_wall_diagnostics;
    CHECK(fixed_wall_result.success
          && strcmp(fixed_wall_result.summary, "FIXED-WALL-OK") == 0
          && script_runtime_deterministic_replay_diagnostics(
              fixed_wall_runtime, &fixed_wall_diagnostics)
          && fixed_wall_diagnostics.fixed_wall_clock
          && fixed_wall_diagnostics.clock_origin_ms == UINT64_C(1700000000042)
          && fixed_wall_diagnostics.host_elapsed_ms == 16
          && fixed_wall_diagnostics.wall_elapsed_ms == 0
          && fixed_wall_diagnostics.wall_observations >= 3
          && fixed_wall_diagnostics.monotonic_elapsed_ms
                 == fixed_wall_diagnostics.host_elapsed_ms
                    + fixed_wall_diagnostics.monotonic_observations);
    script_runtime_destroy(fixed_wall_runtime);
    fetch_trace_end();
    CHECK(!fetch_trace_fixed_wall_clock());
    script_runtime_configure_deterministic_replay(false, 0);

    puts("test: network tasks checkpoint microtasks between completions");
    char deterministic_network_error[256] = {0};
    CHECK(fetch_trace_replay_begin(
              TILEFINCH_TEST_SOURCE_DIR "/fixtures/http-fetch-order",
              deterministic_network_error,
              sizeof(deterministic_network_error)));
    ScriptResult deterministic_network_result;
    script_runtime_configure_deterministic_replay(true, 42);
    ScriptRuntime *deterministic_network_runtime =
        script_runtime_create_configured(
            &deterministic_tick_document, &budget, 4u * MIB, 1000,
            "https://image-cap.test/", &deterministic_tick_options,
            &deterministic_network_result);
    static const char deterministic_network_order_source[] =
        "(()=>{const order=[],fail=error=>{globalThis.pocSummary='FETCH:'"
        "+String(error)};fetch('https://image-cap.test/a.svg',{mode:'no-cors'}).then("
        "()=>{order.push('f1');Promise.resolve().then(()=>order.push('m1'));},fail);"
        "fetch('https://image-cap.test/b.svg',{mode:'no-cors'}).then(()=>{order.push('f2');"
        "Promise.resolve().then(()=>{order.push('m2');globalThis.pocSummary="
        "order.join(',');});},fail);})()";
    bool deterministic_network_ok = deterministic_network_runtime != NULL
        && script_runtime_evaluate_diagnostic(
            deterministic_network_runtime,
            deterministic_network_order_source,
            "<deterministic-network-order>",
            &deterministic_network_result);
    for (size_t turn = 0;
         deterministic_network_ok && turn < 16
         && strcmp(deterministic_network_result.summary,
                   "f1,m1,f2,m2") != 0;
         turn++) {
        deterministic_network_ok = script_runtime_advance(
            deterministic_network_runtime, 0, 4,
            &deterministic_network_result);
    }
    if (!deterministic_network_ok
        || strcmp(deterministic_network_result.summary,
                  "f1,m1,f2,m2") != 0) {
        fprintf(stderr, "deterministic network order ok=%d summary=%s "
                "error=%s trace=%s completed=%zu failures=%zu pending=%zu\n",
                deterministic_network_ok,
                deterministic_network_result.summary,
                deterministic_network_result.error,
                deterministic_network_error,
                deterministic_network_result.async_network_completed,
                deterministic_network_result.network_failures,
                deterministic_network_result.pending_tasks);
    }
    CHECK(deterministic_network_ok
          && deterministic_network_result.async_network_completed == 2
          && strcmp(deterministic_network_result.summary,
                    "f1,m1,f2,m2") == 0);
    script_runtime_destroy(deterministic_network_runtime);
    script_runtime_configure_deterministic_replay(false, 0);
    fetch_trace_end();

    puts("test: saturated Date remains isolated from monotonic replay time");
    char saturation_directory[] = "/tmp/tilefinch-clock-v2-XXXXXX";
    CHECK(mkdtemp(saturation_directory) != NULL);
    char saturation_trace_path[192];
    int saturation_path_length = snprintf(
        saturation_trace_path, sizeof(saturation_trace_path),
        "%s/trace.meta", saturation_directory);
    CHECK(saturation_path_length > 0
          && (size_t) saturation_path_length
                 < sizeof(saturation_trace_path));
    FILE *saturation_trace = fopen(saturation_trace_path, "wb");
    CHECK(saturation_trace != NULL);
    bool saturation_trace_written = fprintf(
        saturation_trace,
        "psp-http-trace-clock=1\n"
        "origin-ms=8639999999999999\n"
        "capture-complete=yes\n"
        "record-count=0\n") > 0;
    bool saturation_trace_closed = fclose(saturation_trace) == 0;
    CHECK(saturation_trace_written && saturation_trace_closed);
    char saturation_trace_error[256] = {0};
    CHECK(fetch_trace_replay_begin(
              saturation_directory, saturation_trace_error,
              sizeof(saturation_trace_error)));
    script_runtime_configure_deterministic_replay(true, 42);
    ScriptResult saturation_result;
    ScriptRuntime *saturation_runtime = script_runtime_create_configured(
        &deterministic_tick_document, &budget, 4u * MIB, 1000,
        "https://clock-saturation.test/", &deterministic_tick_options,
        &saturation_result);
    static const char saturation_initial_source[] =
        "globalThis.clockSaturation={dates:[Date.now(),Date.now(),Date.now()],"
        "monotonic:[performance.now(),performance.now()]};";
    static const char saturation_final_source[] =
        "(()=>{const date=Date.now(),monotonic=performance.now(),"
        "probe=globalThis.clockSaturation;globalThis.pocSummary="
        "probe.dates[0]===8639999999999999"
        "&&probe.dates[1]===8640000000000000"
        "&&probe.dates[2]===8640000000000000"
        "&&probe.monotonic[0]===0&&probe.monotonic[1]===1"
        "&&date===8640000000000000&&monotonic===9"
        "?'DATE-SATURATION-OK':'DATE-SATURATION-FAILED';})()";
    CHECK(saturation_runtime != NULL
          && script_runtime_evaluate_diagnostic(
              saturation_runtime, saturation_initial_source,
              "<date-saturation-initial>", &saturation_result)
          && script_runtime_advance(
              saturation_runtime, 7, 0, &saturation_result)
          && script_runtime_evaluate_diagnostic(
              saturation_runtime, saturation_final_source,
              "<date-saturation-final>", &saturation_result));
    ScriptDeterministicReplayDiagnostics saturation_diagnostics;
    CHECK(saturation_result.success
          && strcmp(saturation_result.summary,
                    "DATE-SATURATION-OK") == 0
          && script_runtime_deterministic_replay_diagnostics(
              saturation_runtime, &saturation_diagnostics)
          && saturation_diagnostics.seed == 42
          && saturation_diagnostics.clock_origin_ms
                 == UINT64_C(8639999999999999)
          && saturation_diagnostics.host_elapsed_ms == 7
          && saturation_diagnostics.wall_elapsed_ms == 11
          && saturation_diagnostics.monotonic_elapsed_ms == 10
          && saturation_diagnostics.wall_observations == 4
          && saturation_diagnostics.monotonic_observations == 3
          && saturation_diagnostics.monotonic_samples == 0
          && saturation_diagnostics.sources.date_now == 4
          && saturation_diagnostics.sources.date_function == 0
          && saturation_diagnostics.sources.date_constructor == 0
          && saturation_diagnostics.sources.performance_now == 3
          && saturation_diagnostics.sources.performance_mark == 0
          && saturation_diagnostics.sources.performance_measure == 0
          && saturation_diagnostics.sources.animation_timeline == 0
          && saturation_diagnostics.sources
                 .idle_deadline_time_remaining == 0
          && saturation_diagnostics.sources.animation_frame == 0
          && saturation_diagnostics.sources.event_timestamp == 0
          && saturation_diagnostics.sources.intersection_observer == 0
          && saturation_diagnostics.sources.idle_callback_start == 0);
    script_runtime_destroy(saturation_runtime);
    script_runtime_configure_deterministic_replay(false, 0);
    fetch_trace_end();
    CHECK(remove(saturation_trace_path) == 0
          && rmdir(saturation_directory) == 0);
    document_destroy(&deterministic_tick_document);
    CHECK(budget.current == deterministic_tick_baseline);

    puts("test: deterministic entropy is document-derived and byte-exact");
    size_t deterministic_entropy_baseline = budget.current;
    static const char deterministic_entropy_page[] =
        "<!doctype html><html><body></body></html>";
    static const char entropy_url[] =
        "https://example.test/path?q=%E2%9C%93#frag";
    static const char entropy_other_url[] =
        "https://example.test/other";
    const uint64_t entropy_seed = UINT64_C(0x0123456789abcdef);
    PocDocument deterministic_entropy_document;
    CHECK(document_parse(
        &deterministic_entropy_document, &budget,
        deterministic_entropy_page, strlen(deterministic_entropy_page), 17));
    ViewportContext deterministic_entropy_viewport;
    CHECK(viewport_context_init(
        &deterministic_entropy_viewport, 480, 272, 480, 272));

    /* These C vectors pin the v1 framing, endian order, scope tag, and final
       avalanche independently of any JavaScript string formatting. */
    char entropy_overlong_url[2049];
    memset(entropy_overlong_url, 'x', sizeof(entropy_overlong_url));
    memcpy(entropy_overlong_url, "https://example.test/", 21);
    entropy_overlong_url[sizeof(entropy_overlong_url) - 1] = '\0';
    CHECK(script_runtime_deterministic_entropy_state_v1(
              entropy_seed, entropy_url,
              SCRIPT_DOCUMENT_SCOPE_TOP_LEVEL)
              == UINT64_C(0xe5f973356bb39186)
          && script_runtime_deterministic_entropy_state_v1(
              entropy_seed, entropy_url,
              SCRIPT_DOCUMENT_SCOPE_CHILD_FRAME)
              == UINT64_C(0x0e0263c55aff884e)
          && script_runtime_deterministic_entropy_state_v1(
              entropy_seed, entropy_other_url,
              SCRIPT_DOCUMENT_SCOPE_TOP_LEVEL)
              == UINT64_C(0xc13532515dd03e85)
          && script_runtime_deterministic_entropy_state_v1(
              0, NULL, SCRIPT_DOCUMENT_SCOPE_TOP_LEVEL) == 0
          && script_runtime_deterministic_entropy_state_v1(
              0, "", SCRIPT_DOCUMENT_SCOPE_TOP_LEVEL) == 0
          && script_runtime_deterministic_entropy_state_v1(
              0, "https://example.test",
              SCRIPT_DOCUMENT_SCOPE_TOP_LEVEL) == 0
          && script_runtime_deterministic_entropy_state_v1(
              0, "file:///tmp/replay",
              SCRIPT_DOCUMENT_SCOPE_TOP_LEVEL) == 0
          && script_runtime_deterministic_entropy_state_v1(
              0, entropy_url, (ScriptDocumentScope) 99) == 0
          && script_runtime_deterministic_entropy_state_v1(
              0, entropy_overlong_url,
              SCRIPT_DOCUMENT_SCOPE_TOP_LEVEL) == 0);

    ScriptRuntimeOptions invalid_replay_options = {
        .viewport = deterministic_entropy_viewport,
        .defer_document_scripts = true,
        .document_scope = SCRIPT_DOCUMENT_SCOPE_TOP_LEVEL
    };
    ScriptResult invalid_replay_result;
    script_runtime_configure_deterministic_replay(true, entropy_seed);
    size_t invalid_replay_baseline = budget.current;
    ScriptRuntime *invalid_replay_runtime =
        script_runtime_create_configured(
            &deterministic_entropy_document, &budget, 4u * MIB, 1000,
            "https://example.test", &invalid_replay_options,
            &invalid_replay_result);
    CHECK(invalid_replay_runtime == NULL
          && strstr(invalid_replay_result.error,
                    "exact canonical HTTP(S)") != NULL
          && budget.current == invalid_replay_baseline);

    ScriptResult maximum_seed_result;
    script_runtime_configure_deterministic_replay(true, ULLONG_MAX);
    ScriptRuntime *maximum_seed_runtime = script_runtime_create_configured(
        &deterministic_entropy_document, &budget, 4u * MIB, 1000,
        "https://maximum-seed.test/", &invalid_replay_options,
        &maximum_seed_result);
    CHECK(maximum_seed_runtime != NULL
          && script_runtime_evaluate_diagnostic(
              maximum_seed_runtime,
              "globalThis.pocSummary=Number.isFinite(Date.now())"
              "&&Date.now()<=8640000000000000?'SAFE-ORIGIN':'BAD-ORIGIN'",
              "<maximum-replay-seed>", &maximum_seed_result)
          && strcmp(maximum_seed_result.summary, "SAFE-ORIGIN") == 0);
    script_runtime_destroy(maximum_seed_runtime);

    char entropy_first[256] = {0};
    char entropy_repeat[256] = {0};
    char entropy_other[256] = {0};
    char entropy_child[256] = {0};
    static const char entropy_expected[] =
        "8a9695e646a54|eae9cebd39442a5da02e95ab39|"
        "0b2b3939-b393-4980-b97f-204ef0dd9220|92|d00a601d20868";
    CHECK(deterministic_entropy_probe(
              &deterministic_entropy_document, &budget,
              &deterministic_entropy_viewport, entropy_seed, entropy_url,
              SCRIPT_DOCUMENT_SCOPE_TOP_LEVEL,
              entropy_first, sizeof(entropy_first))
          && strcmp(entropy_first, entropy_expected) == 0);
    /* Intervening URL and scope variants would perturb the old global
       runtime_sequence scheme. They must diverge locally without changing a
       later recreation of the original document realm. */
    CHECK(deterministic_entropy_probe(
              &deterministic_entropy_document, &budget,
              &deterministic_entropy_viewport, entropy_seed,
              entropy_other_url, SCRIPT_DOCUMENT_SCOPE_TOP_LEVEL,
              entropy_other, sizeof(entropy_other))
          && strcmp(entropy_other, entropy_first) != 0
          && deterministic_entropy_probe(
              &deterministic_entropy_document, &budget,
              &deterministic_entropy_viewport, entropy_seed, entropy_url,
              SCRIPT_DOCUMENT_SCOPE_CHILD_FRAME,
              entropy_child, sizeof(entropy_child))
          && strcmp(entropy_child, entropy_first) != 0
          && deterministic_entropy_probe(
              &deterministic_entropy_document, &budget,
              &deterministic_entropy_viewport, entropy_seed, entropy_url,
              SCRIPT_DOCUMENT_SCOPE_TOP_LEVEL,
              entropy_repeat, sizeof(entropy_repeat))
          && strcmp(entropy_repeat, entropy_expected) == 0);
    script_runtime_configure_deterministic_replay(false, 0);
    document_destroy(&deterministic_entropy_document);
    CHECK(budget.current == deterministic_entropy_baseline);

    puts("test: Console exposes the standard diagnostic method surface");
    size_t console_baseline = budget.current;
    static const char console_surface_page[] =
        "<!doctype html><html><body><script>"
        "const methods=['assert','clear','count','countReset','dir','dirxml',"
        "'group','groupCollapsed','groupEnd','table','time','timeEnd','timeLog'];"
        "globalThis.pocSummary=methods.every(name=>typeof console[name]==='function')"
        "&&console.groupCollapsed.call(console,'probe')===undefined"
        "&&console.groupEnd.call(console)===undefined?'CONSOLE-SURFACE-OK':'bad'"
        "</script></body></html>";
    PocDocument console_document;
    CHECK(document_parse(&console_document, &budget, console_surface_page,
                         strlen(console_surface_page), 17));
    ScriptResult console_result;
    CHECK(scripts_run_document(&console_document, &budget, 4 * MIB, 1000,
                               &console_result));
    CHECK(console_result.success
          && strcmp(console_result.summary, "CONSOLE-SURFACE-OK") == 0);
    document_destroy(&console_document);
    CHECK(budget.current == console_baseline);

    puts("test: document readiness changes precede their lifecycle events");
    static const char readiness_page[] =
        "<!doctype html><body><script>let readiness=[];"
        "document.addEventListener('readystatechange',()=>{"
        "readiness.push(document.readyState)});"
        "document.addEventListener('DOMContentLoaded',()=>{"
        "readiness.push('dom:'+document.readyState)});"
        "addEventListener('load',()=>{"
        "readiness.push('load:'+document.readyState);"
        "globalThis.pocSummary=readiness.join(',')});</script>";
    PocDocument readiness_document;
    size_t readiness_baseline = budget.current;
    CHECK(document_parse(&readiness_document, &budget, readiness_page,
                         sizeof(readiness_page) - 1, 17));
    ScriptResult readiness_result;
    CHECK(scripts_run_document(&readiness_document, &budget, 4 * MIB, 1000,
                               &readiness_result));
    CHECK(strcmp(readiness_result.summary,
                 "interactive,dom:interactive,complete,load:complete") == 0);
    document_destroy(&readiness_document);
    CHECK(budget.current == readiness_baseline);

    puts("test: uncaught event listener isolation");
    size_t listener_baseline = budget.current;
    static const char listener_page[] =
        "<!doctype html><html><head><title>Listener isolation</title></head>"
        "<body><script>"
        "let sequence=[],errorEvents=0;"
        "addEventListener('error',()=>{errorEvents++;"
        "throw new Error('expected nested error-listener failure')});"
        "document.addEventListener('DOMContentLoaded',()=>{"
        "sequence.push('first');throw new Error('expected listener failure')});"
        "document.addEventListener('DOMContentLoaded',()=>sequence.push('second'));"
        "addEventListener('load',()=>{console.error=()=>{"
        "throw new Error('expected reporter failure')};"
        "throw new Error('expected load failure')});"
        "addEventListener('load',()=>{sequence.push('load');"
        "globalThis.pocSummary=sequence.join(',')+':'+errorEvents});"
        "</script></body></html>";
    PocDocument listener_document;
    CHECK(document_parse(&listener_document, &budget, listener_page,
                         strlen(listener_page), 17));
    ScriptResult listener_result;
    CHECK(scripts_run_document(&listener_document, &budget, 4 * MIB, 1000,
                               &listener_result));
    CHECK(listener_result.success
          && listener_result.dom_content_loaded_dispatched
          && strcmp(listener_result.summary, "first,second,load:2") == 0);
    document_destroy(&listener_document);
    CHECK(budget.current == listener_baseline);

    static const char script_failure_page[] =
        "<!doctype html><html><body>"
        "<script>throw new Error('expected author failure')</script>"
        "<script>globalThis.pocSummary='continued'</script>"
        "</body></html>";
    PocDocument script_failure_document;
    CHECK(document_parse(&script_failure_document, &budget,
                         script_failure_page, strlen(script_failure_page),
                         17));
    ScriptResult script_failure_result;
    CHECK(scripts_run_document(&script_failure_document, &budget, 4 * MIB,
                               1000, &script_failure_result));
    CHECK(script_failure_result.success
          && script_failure_result.scripts_failed == 1
          && script_failure_result.scripts_evaluated == 1
          && strcmp(script_failure_result.summary, "continued") == 0);
    document_destroy(&script_failure_document);

    puts("test: failed hydration restores a complete server-rendered body");
    static const char hydration_page[] =
        "<!doctype html><body><main><h1>Server title</h1>"
        "<p>The server-rendered article remains useful when an author script "
        "clears its mount point and then exhausts its execution budget. This "
        "text deliberately exceeds the useful-content threshold.</p>"
        "<input id=hydration-control value=server>"
        "<a href='/next'>Continue reading</a></main></body>";
    PocDocument hydration_document = {0};
    CHECK(document_parse(&hydration_document, &budget, hydration_page,
                         strlen(hydration_page), 97u));
    DocumentBodySnapshot hydration_snapshot = {0};
    CHECK(document_body_snapshot_capture(
              &hydration_document, &hydration_snapshot));
    lxb_dom_node_t *hydration_body = document_body_node(&hydration_document);
    CHECK(hydration_body != NULL
          && document_set_element_inner_html(
                 &hydration_document, hydration_body,
                 "<input id=loading-control value=loading>",
                 sizeof("<input id=loading-control value=loading>") - 1u));
    lxb_dom_node_t *hydration_control = find_id(
        lxb_dom_interface_node(hydration_document.html), "loading-control");
    CHECK(hydration_control != NULL
          && document_control_value_set(
                 &hydration_document, hydration_control, "changed", 7u)
          && hydration_document.control_state_count == 1u
          && document_body_snapshot_restore_if_degraded(
                 &hydration_document, &hydration_snapshot, NULL, NULL));
    const char *hydration_text = document_body_text(&hydration_document);
    CHECK(hydration_text != NULL
          && strstr(hydration_text, "Server title") != NULL
          && strstr(hydration_text, "Continue reading") != NULL
          && hydration_document.control_state_count == 0u
          && find_id(lxb_dom_interface_node(hydration_document.html),
                     "hydration-control") != NULL);
    document_body_snapshot_destroy(&hydration_snapshot);
    document_destroy(&hydration_document);
    CHECK(budget.current == listener_baseline);

    puts("test: failed hydration restores vanished server action with prose intact");
    static const char actionable_hydration_page[] =
        "<!doctype html><body><main><h1>Account help</h1>"
        "<p>This server-rendered guidance remains fully visible after the "
        "application mount fails, so text-only degradation checks must not "
        "hide the fact that its only useful navigation action disappeared.</p>"
        "<a id=server-action href='/account/help'>Open account help</a>"
        "</main></body>";
    PocDocument actionable_hydration_document = {0};
    DocumentBodySnapshot actionable_hydration_snapshot = {0};
    CHECK(document_parse(
              &actionable_hydration_document, &budget,
              actionable_hydration_page, strlen(actionable_hydration_page),
              97u)
          && document_body_snapshot_capture(
                 &actionable_hydration_document,
                 &actionable_hydration_snapshot)
          && actionable_hydration_snapshot.source_action_count == 1u);
    lxb_dom_node_t *actionable_hydration_body =
        document_body_node(&actionable_hydration_document);
    static const char prose_only_hydration[] =
        "<main><h1>Account help</h1>"
        "<p>This server-rendered guidance remains fully visible after the "
        "application mount fails, so text-only degradation checks must not "
        "hide the fact that its only useful navigation action disappeared.</p>"
        "</main>";
    CHECK(actionable_hydration_body != NULL
          && document_set_element_inner_html(
                 &actionable_hydration_document, actionable_hydration_body,
                 prose_only_hydration, sizeof(prose_only_hydration) - 1u)
          && document_body_snapshot_restore_if_degraded(
                 &actionable_hydration_document,
                 &actionable_hydration_snapshot, NULL, NULL)
          && find_id(
                 lxb_dom_interface_node(actionable_hydration_document.html),
                 "server-action") != NULL);
    document_body_snapshot_destroy(&actionable_hydration_snapshot);
    document_destroy(&actionable_hydration_document);
    CHECK(budget.current == listener_baseline);

    puts("test: compact action-only hydration shell remains recoverable");
    static const char compact_action_page[] =
        "<!doctype html><body><form id=compact-action action=/find method=get>"
        "<input name=q><button>Go</button></form></body>";
    PocDocument compact_action_document = {0};
    DocumentBodySnapshot compact_action_snapshot = {0};
    CHECK(document_parse(
              &compact_action_document, &budget, compact_action_page,
              strlen(compact_action_page), 97u)
          && document_body_snapshot_capture(
                 &compact_action_document, &compact_action_snapshot)
          && compact_action_snapshot.source_text_bytes < 128u
          && compact_action_snapshot.source_action_count != 0u);
    lxb_dom_node_t *compact_action_body =
        document_body_node(&compact_action_document);
    CHECK(compact_action_body != NULL
          && document_set_element_inner_html(
                 &compact_action_document, compact_action_body,
                 "<main id=loading>Loading</main>",
                 sizeof("<main id=loading>Loading</main>") - 1u)
          && document_body_snapshot_restore_if_degraded(
                 &compact_action_document, &compact_action_snapshot,
                 NULL, NULL)
          && find_id(
                 lxb_dom_interface_node(compact_action_document.html),
                 "compact-action") != NULL
          && find_id(
                 lxb_dom_interface_node(compact_action_document.html),
                 "loading") == NULL);
    document_body_snapshot_destroy(&compact_action_snapshot);
    document_destroy(&compact_action_document);
    CHECK(budget.current == listener_baseline);

    puts("test: body snapshot reserves its exact-bound terminator");
    puts("test: action-only census does not inspect body prose");
    PocDocument census_document = {0};
    static const char census_page[] =
        "<body><p>Long server prose whose bytes are irrelevant to action counts.</p>"
        "<a href=/next>Next</a><form><input><button>Go</button></form>"
        "<script><button>Ignored</button></script></body>";
    CHECK(document_parse(&census_document, &budget, census_page,
                         sizeof(census_page) - 1u, 97u));
    tilefinch_test_faults()->document_body_text_bytes_inspected = 0;
    CHECK(document_body_action_count(&census_document) == 4u
          && tilefinch_test_faults()->document_body_text_bytes_inspected == 0);
    DocumentVisibleContent census = document_body_visible_content(
        &census_document, DOCUMENT_SNAPSHOT_VISIT_LIMIT);
    CHECK(census.action_count == 4u && census.text_bytes > 20u
          && tilefinch_test_faults()->document_body_text_bytes_inspected > 20u);
    document_destroy(&census_document);
    CHECK(budget.current == listener_baseline);

    enum { exact_snapshot_bytes = 256u * 1024u };
    static const char exact_prefix[] = "<!doctype html><body><main>";
    static const char exact_suffix[] = "</main></body>";
    size_t exact_text_bytes = exact_snapshot_bytes
        - (sizeof("<main>") - 1u) - (sizeof("</main>") - 1u);
    size_t exact_source_bytes = sizeof(exact_prefix) - 1u
        + exact_text_bytes + sizeof(exact_suffix) - 1u;
    char *exact_source = malloc(exact_source_bytes + 1u);
    CHECK(exact_source != NULL);
    size_t exact_used = 0;
    memcpy(exact_source + exact_used, exact_prefix,
           sizeof(exact_prefix) - 1u);
    exact_used += sizeof(exact_prefix) - 1u;
    memset(exact_source + exact_used, 'x', exact_text_bytes);
    exact_used += exact_text_bytes;
    memcpy(exact_source + exact_used, exact_suffix,
           sizeof(exact_suffix) - 1u);
    exact_used += sizeof(exact_suffix) - 1u;
    exact_source[exact_used] = '\0';
    PocDocument exact_snapshot_document = {0};
    DocumentBodySnapshot exact_snapshot = {0};
    CHECK(exact_used == exact_source_bytes
          && document_parse(
                 &exact_snapshot_document, &budget,
                 exact_source, exact_source_bytes, 4096u)
          && document_body_snapshot_capture(
                 &exact_snapshot_document, &exact_snapshot)
          && exact_snapshot.length == exact_snapshot_bytes
          && exact_snapshot.capacity >= exact_snapshot_bytes + 1u
          && exact_snapshot.markup[exact_snapshot_bytes] == '\0');
    document_body_snapshot_destroy(&exact_snapshot);
    document_destroy(&exact_snapshot_document);
    free(exact_source);
    CHECK(budget.current == listener_baseline);

    puts("test: script-free body snapshot keeps everything but scripts");
    static const char scriptless_page[] =
        "<!doctype html><body><main id=kept><h1>Rates &amp; fees</h1>"
        "<p>One &lt;dollar&gt; buys<br>0.86 euro<img src=a.png alt=x></p>"
        "<script>window.APP_SECRET=1</script>"
        "<div><script type=application/json>{\"APP_DATA\":1}</script></div>"
        "<style>p>b{color:red}</style><template id=tpl><b>inert</b>"
        "<script>window.TEMPLATE_SCRIPT=1</script></template>"
        "<input id=field value=\"a&quot;b\"><a href='/next'>Next</a></main>"
        "<script>window.TAIL=1</script></body>";
    PocDocument scriptless_document = {0};
    DocumentBodySnapshot scriptless_snapshot = {0};
    CHECK(document_parse(&scriptless_document, &budget, scriptless_page,
                         strlen(scriptless_page), 97u)
          && document_body_snapshot_capture_without_scripts(
                 &scriptless_document, &scriptless_snapshot)
          && scriptless_snapshot.source_action_count == 2u);
    CHECK(scriptless_snapshot.markup != NULL
          && strstr(scriptless_snapshot.markup, "APP_SECRET") == NULL
          && strstr(scriptless_snapshot.markup, "APP_DATA") == NULL
          && strstr(scriptless_snapshot.markup, "TAIL") == NULL
          && strstr(scriptless_snapshot.markup, "TEMPLATE_SCRIPT") != NULL
          && strstr(scriptless_snapshot.markup, "p>b{color:red}") != NULL);
    /* Parsing the copy gives back the same text, elements and controls. */
    char scriptless_text[512] = {0};
    const char *scriptless_original = document_body_text(&scriptless_document);
    CHECK(scriptless_original != NULL
          && strlen(scriptless_original) < sizeof(scriptless_text));
    snprintf(scriptless_text, sizeof(scriptless_text), "%s",
             scriptless_original == NULL ? "" : scriptless_original);
    lxb_dom_node_t *scriptless_body = document_body_node(&scriptless_document);
    CHECK(scriptless_body != NULL
          && document_set_element_inner_html(
                 &scriptless_document, scriptless_body,
                 scriptless_snapshot.markup, scriptless_snapshot.length)
          && document_refresh(&scriptless_document));
    const char *scriptless_restored = document_body_text(&scriptless_document);
    lxb_dom_node_t *scriptless_root =
        lxb_dom_interface_node(scriptless_document.html);
    lxb_dom_node_t *scriptless_field = find_id(scriptless_root, "field");
    size_t scriptless_value_length = 0;
    const char *scriptless_value = scriptless_field == NULL ? NULL
        : document_attribute(scriptless_field, "value",
                             &scriptless_value_length);
    CHECK(scriptless_restored != NULL
          && strcmp(scriptless_restored, scriptless_text) == 0
          && find_id(scriptless_root, "kept") != NULL
          && find_id(scriptless_root, "tpl") != NULL
          && scriptless_value != NULL && scriptless_value_length == 3u
          && memcmp(scriptless_value, "a\"b", 3u) == 0);
    document_body_snapshot_destroy(&scriptless_snapshot);
    document_destroy(&scriptless_document);
    CHECK(budget.current == listener_baseline);

    /* A cache without a caller-owned frame uses one temporary Budget surface.
       Refusing that surface must leave the cache reusable. */
    size_t unbound_baseline = budget.current;
    TileCache unbound_cache;
    CHECK(tile_cache_init(&unbound_cache, &budget, &layout, 4));
    budget_inject_failure_after(&budget, 0);
    CHECK(!tile_cache_render_frame(&unbound_cache, 0, 480, 272, NULL));
    budget_clear_failure_injection(&budget);
    CHECK(tile_cache_render_frame(&unbound_cache, 0, 480, 272, NULL));
    tile_cache_destroy(&unbound_cache);
    CHECK(budget.current == unbound_baseline);

    TileCache cache;
    puts("test: tiles");
    CHECK(tile_cache_init(&cache, &budget, &layout, 12));
    uint16_t *frame = budget_malloc(&budget, 480u * 272u * sizeof(*frame));
    CHECK(frame != NULL);
    CHECK(tile_cache_set_frame(&cache, frame, 480u * 272u));
    puts("test: frame zero");
    CHECK(tile_cache_render_frame(&cache, 0, 480, 272, NULL));
    puts("test: frame scrolled");
    CHECK(tile_cache_render_frame(&cache, 128, 480, 272, NULL));
    CHECK(tile_cache_render_frame(&cache, 0, 480, 272, NULL));
    puts("test: frame-aware eight-tile admission avoids cyclic thrash");
    TileCache tight_cache;
    uint16_t *tight_frame = budget_malloc(
        &budget, 480u * 272u * sizeof(*tight_frame));
    CHECK(tight_frame != NULL
          && tile_cache_init(&tight_cache, &budget, &layout, 8)
          && tight_cache.glyph_cache_capacity == TILEFINCH_GLYPH_CACHE_ENTRIES
          && tile_cache_set_frame(&tight_cache, tight_frame, 480u * 272u)
          && tile_cache_render_frame(&tight_cache, 0, 480, 272, NULL)
          && memcmp(tight_frame, frame,
                    480u * 272u * sizeof(*tight_frame)) == 0);
    size_t tight_hits = tight_cache.hits;
    size_t tight_misses = tight_cache.misses;
    size_t tight_rasterized = tight_cache.rasterized;
    CHECK(tile_cache_render_frame(&tight_cache, 0, 480, 272, NULL)
          && memcmp(tight_frame, frame,
                    480u * 272u * sizeof(*tight_frame)) == 0
          && tight_cache.hits - tight_hits == 8
          && tight_cache.misses - tight_misses == 4
          && tight_cache.rasterized - tight_rasterized == 4
          && tight_cache.frame_preserved_tiles >= 8
          && tight_cache.glyph_cache_bytes <= TILEFINCH_GLYPH_CACHE_BYTES);
    tile_cache_destroy(&tight_cache);
    budget_free(&budget, tight_frame);
    size_t valid_before_damage = 0;
    for (size_t i = 0; i < cache.tile_capacity; i++) {
        if (cache.tiles[i] != NULL && cache.tiles[i]->valid) valid_before_damage++;
    }
    size_t rasterized_before_invalidation = cache.rasterized;
    CHECK(tile_cache_replace_layout_damage(&cache, &layout, 0, 0, 64, 64));
    size_t valid_after_damage = 0;
    for (size_t i = 0; i < cache.tile_capacity; i++) {
        if (cache.tiles[i] != NULL && cache.tiles[i]->valid) valid_after_damage++;
    }
    CHECK(tile_cache_render_frame(&cache, 0, 480, 272, NULL)
          && cache.invalidations == 1
          && valid_before_damage == 12
          && valid_after_damage == valid_before_damage - 1
          && cache.rasterized == rasterized_before_invalidation + 1
          && cache.raster_us > 0 && cache.frame_us > 0
          && cache.frames_rendered == 4);
    render_paint_focus_outline(frame, 480u * 272u, 480, 272,
                               10, 10, 20, 12);
    CHECK(frame[8u * 480u + 8u] == test_rgb565(0xffffff)
          && frame[9u * 480u + 9u] == test_rgb565(0x0a84ff));
    render_paint_authored_focus_outline(
        frame, 480u * 272u, 480, 272, 50, 20, 30, 16,
        2, 3, STYLE_OUTLINE_SOLID, 0x123456, 255);
    CHECK(frame[15u * 480u + 45u] == test_rgb565(0x123456)
          && frame[16u * 480u + 46u] == test_rgb565(0x123456));
    puts("test: tile teardown");
    CHECK(cache.misses > 0 && cache.rasterized == cache.misses
          && layout.spatial_band_count > 0
          && cache.command_candidates
             < cache.rasterized * layout.count);
    puts("test: cancellable bounded render work");
    tile_cache_schedule_prefetch_row(&cache, 400, 480);
    CHECK(tile_cache_idle_work_pending(&cache)
          && tile_cache_run_idle_work(&cache, 1, 1)
          && cache.idle_jobs_scheduled == 1
          && cache.idle_slices == 1
          && cache.idle_units == 1);
    tile_cache_cancel_idle_work(&cache);
    CHECK(!tile_cache_idle_work_pending(&cache)
          && cache.idle_jobs_cancelled == 1);
    tile_cache_schedule_prefetch_row(&cache, 528, 480);
    while (tile_cache_idle_work_pending(&cache)) {
        (void) tile_cache_run_idle_work(&cache, 10000, 16);
    }
    CHECK(cache.idle_jobs_scheduled == 2
          && cache.idle_jobs_completed == 1
          && cache.prefetch_rows == 1
          /* A prior frame can already have admitted every eligible glyph,
             and an off-document row legitimately has no glyph candidates.
             The scheduler's bounded completion does not require a miss. */
          && cache.max_idle_unit_us <= cache.max_idle_slice_us);
    puts("test: startup visual budget hands its exact cursor to idle work");
    tile_cache_schedule_prefetch_row(&cache, 0, 480);
    CHECK(tile_cache_idle_work_pending(&cache));
    /* Force more than the startup helper's 32-unit allowance while retaining
       the same target identity that a real scheduled row would use. */
    cache.idle_work.last_tile_x = cache.idle_work.next_tile_x + 63;
    size_t startup_cancelled_before = cache.idle_jobs_cancelled;
    size_t startup_scheduled_before = cache.idle_jobs_scheduled;
    tile_cache_prepare_startup_visuals(
        &cache, 0, 480, UINT64_MAX / 2u, 1);
    CHECK(tile_cache_idle_work_pending(&cache)
          && !cache.idle_work.startup
          && !cache.idle_work.allow_large_images
          && cache.idle_jobs_cancelled == startup_cancelled_before
          && cache.idle_jobs_scheduled == startup_scheduled_before);
    RenderIdleWork startup_cursor = cache.idle_work;
    (void) tile_cache_run_idle_work(&cache, UINT64_MAX / 2u, 1);
    CHECK(cache.idle_jobs_scheduled == startup_scheduled_before
          && cache.idle_jobs_cancelled == startup_cancelled_before
          && memcmp(
                 &startup_cursor, &cache.idle_work,
                 sizeof(startup_cursor)) != 0);
    tile_cache_cancel_idle_work(&cache);
    puts("test: bounded foreground frame preparation");
    TileCache input_cache;
    CHECK(tile_cache_init(&input_cache, &budget, &layout, 16));
    tile_cache_schedule_prefetch_row(&input_cache, 0, 480);
    IdleInputProbe idle_input = {0};
    TilefinchPlatformServices idle_services = {
        .context = &idle_input, .cooperate_at = test_idle_input_cooperate
    };
    size_t idle_units_before = input_cache.idle_units;
    tilefinch_platform_set_services(&idle_services);
    (void) tile_cache_run_idle_work(&input_cache, UINT64_MAX / 2u, 16);
    tilefinch_platform_set_services(NULL);
    CHECK(idle_input.queued && idle_input.borrowed
          && idle_input.boundaries == 2u
          && input_cache.idle_units == idle_units_before + 1u
          && input_cache.rasterized == 1u
          && tile_cache_idle_work_pending(&input_cache));
    RenderIdleWork input_cursor = input_cache.idle_work;
    idle_input.queued = true;
    tilefinch_platform_set_services(&idle_services);
    (void) tile_cache_run_idle_work(&input_cache, UINT64_MAX / 2u, 16);
    tilefinch_platform_set_services(NULL);
    CHECK(memcmp(&input_cursor, &input_cache.idle_work, sizeof(input_cursor)) == 0
          && input_cache.idle_units == idle_units_before + 1u);
    while (tile_cache_idle_work_pending(&input_cache))
        (void) tile_cache_run_idle_work(&input_cache, UINT64_MAX / 2u, 16);
    uint16_t *input_frame = budget_malloc(&budget, 480u * 272u * sizeof(*input_frame));
    CHECK(input_frame != NULL
          && tile_cache_set_frame(&input_cache, input_frame, 480u * 272u)
          && tile_cache_render_frame(&input_cache, 0, 480, 272, NULL)
          && tile_cache_render_frame(&cache, 0, 480, 272, NULL)
          && memcmp(input_frame, frame, 480u * 272u * sizeof(*input_frame)) == 0);
    tile_cache_destroy(&input_cache);
    budget_free(&budget, input_frame);
    uint16_t *stable_frame = budget_malloc(
        &budget, 480u * 272u * sizeof(*stable_frame));
    CHECK(stable_frame != NULL
          && tile_cache_render_frame(&cache, 0, 480, 200, NULL));
    memcpy(stable_frame, frame, 480u * 272u * sizeof(*stable_frame));
    tile_cache_invalidate_rect(&cache, 0, 0, 480, 272);
    CHECK(tile_cache_prepare_frame_bounded(
              &cache, 0, 480, 272, UINT64_MAX / 2u, 1)
              == RENDER_FRAME_WORK_PENDING
          && tile_cache_frame_work_pending(&cache)
          && cache.frame_job_units == 1
          && memcmp(stable_frame, frame,
                    480u * 272u * sizeof(*stable_frame)) == 0);
    TilefinchCancellation frame_cancellation;
    tilefinch_cancellation_init(&frame_cancellation);
    tilefinch_cancellation_request(&frame_cancellation);
    CHECK(tile_cache_prepare_frame_bounded_cancelable(
              &cache, 0, 480, 272, UINT64_MAX / 2u, 1,
              &frame_cancellation)
              == RENDER_FRAME_WORK_CANCELLED
          && !tile_cache_frame_work_pending(&cache)
          && memcmp(stable_frame, frame,
                    480u * 272u * sizeof(*stable_frame)) == 0);
    CHECK(tile_cache_prepare_frame_bounded(
              &cache, 0, 480, 272, UINT64_MAX / 2u, 1)
              == RENDER_FRAME_WORK_PENDING);
    size_t frame_job_cancellations = cache.frame_jobs_cancelled;
    RenderFrameWorkResult replaced_frame_job =
        tile_cache_prepare_frame_bounded(
            &cache, 0, 480, 200, UINT64_MAX / 2u, 1);
    CHECK(replaced_frame_job == RENDER_FRAME_WORK_PENDING);
    CHECK(cache.frame_jobs_cancelled > frame_job_cancellations);
    while (tile_cache_frame_work_pending(&cache)) {
        CHECK(tile_cache_prepare_frame_bounded(
                  &cache, 0, 480, 200, 10000, 2)
                  != RENDER_FRAME_WORK_FAILED);
    }
    CHECK(cache.frame_work.ready
          && cache.frame_jobs_completed == 1
          && tile_cache_render_frame(&cache, 0, 480, 200, NULL)
          && !cache.frame_work.ready
          && memcmp(stable_frame, frame,
                    480u * 200u * sizeof(*stable_frame)) == 0
          && cache.max_frame_job_unit_us
                 <= cache.max_frame_job_slice_us);
    puts("test: cached viewport tiles do not spend raster-work slots");
    size_t warm_units = cache.frame_job_units;
    size_t warm_rasterized = cache.rasterized;
    CHECK(tile_cache_prepare_frame_bounded(
              &cache, 0, 480, 200, UINT64_MAX / 2u, 1)
              == RENDER_FRAME_WORK_READY
          && cache.frame_job_units == warm_units
          && cache.rasterized == warm_rasterized);
    tile_cache_cancel_frame_work(&cache);
    tile_cache_invalidate_rect(&cache, 1, 1, 2, 2);
    CHECK(tile_cache_prepare_frame_bounded(
              &cache, 0, 480, 200, UINT64_MAX / 2u, 1)
              == RENDER_FRAME_WORK_READY
          && cache.frame_job_units == warm_units + 1u
          && cache.rasterized == warm_rasterized + 1u);
    budget_free(&budget, stable_frame);
    tile_cache_destroy(&cache);
    budget_free(&budget, frame);

    puts("test: detached control state is retired before node reclamation");
    size_t control_state_baseline = budget.current;
    static const char control_state_page[] =
        "<!doctype html><body><input id=retired></body>";
    PocDocument control_state_document = {0};
    CHECK(document_parse(
              &control_state_document, &budget, control_state_page,
              sizeof(control_state_page) - 1u, 11));
    lxb_dom_node_t *retired_control = find_id(
        lxb_dom_interface_node(control_state_document.html), "retired");
    CHECK(retired_control != NULL
          && document_control_value_set(
              &control_state_document, retired_control, "live", 4)
          && control_state_document.control_state_count == 1);
    lxb_dom_node_t *control_clone =
        lxb_dom_node_clone(retired_control, false);
    CHECK(control_clone != NULL
          && control_clone->user == retired_control->user);
    /* Lexbor copies node->user. Discarding that clone must only detach its
       borrowed pointer, never unlink or free the original node's state. */
    CHECK(document_control_state_discard_subtree(
              &control_state_document, control_clone)
          && control_clone->user == NULL
          && control_state_document.control_state_count == 1);
    size_t original_value_length = 0;
    CHECK(strcmp(document_control_value(
                     retired_control, &original_value_length), "live") == 0
          && original_value_length == 4);
    lxb_dom_node_destroy_deep(control_clone);
    lxb_dom_node_remove(retired_control);
    CHECK(document_control_state_discard_subtree(
        &control_state_document, retired_control));
    CHECK(control_state_document.control_state_count == 0
          && retired_control->user == NULL);
    lxb_dom_node_destroy_deep(retired_control);
    document_destroy(&control_state_document);
    CHECK(budget.current == control_state_baseline);

    puts("test: template-owned control state is retired with its host");
    static const char template_control_state_page[] =
        "<!doctype html><body><template id=owner><input></template></body>";
    PocDocument template_control_document = {0};
    CHECK(document_parse(
              &template_control_document, &budget,
              template_control_state_page,
              sizeof(template_control_state_page) - 1u, 13));
    lxb_dom_node_t *template_node = find_id(
        lxb_dom_interface_node(template_control_document.html), "owner");
    CHECK(template_node != NULL && template_node->ns == LXB_NS_HTML);
    lxb_html_template_element_t *template_element =
        lxb_html_interface_template(template_node);
    lxb_dom_node_t *template_input =
        template_element->content == NULL ? NULL
        : lxb_dom_interface_node(template_element->content)->first_child;
    CHECK(template_input != NULL
          && document_control_value_set(
              &template_control_document, template_input, "inside", 6)
          && template_control_document.control_state_count == 1);
    lxb_dom_node_remove(template_node);
    CHECK(document_control_state_discard_subtree(
              &template_control_document, template_node)
          && template_control_document.control_state_count == 0
          && template_input->user == NULL);
    lxb_dom_node_destroy_deep(template_node);
    document_destroy(&template_control_document);
    CHECK(budget.current == control_state_baseline);

    puts("test: malformed-table controls retain parser form ownership");
    static const char parser_form_page[] =
        "<!doctype html><body><table><form id=parser-owner>"
        "<tr><td><select id=parser-select></select></tr>"
        "<tr><td><input id=parser-input></tr></form></table></body>";
    PocDocument parser_form_document = {0};
    CHECK(document_parse(
              &parser_form_document, &budget, parser_form_page,
              sizeof(parser_form_page) - 1u, 17));
    lxb_dom_node_t *parser_form_root = lxb_dom_interface_node(
        parser_form_document.html);
    lxb_dom_node_t *parser_form =
        find_id(parser_form_root, "parser-owner");
    lxb_dom_node_t *parser_select =
        find_id(parser_form_root, "parser-select");
    lxb_dom_node_t *parser_input =
        find_id(parser_form_root, "parser-input");
    CHECK(parser_form != NULL && parser_select != NULL
          && parser_input != NULL
          && parser_select->parent != parser_form
          && parser_input->parent != parser_form
          && document_control_parser_form_owner(parser_select) == parser_form
          && document_control_parser_form_owner(parser_input) == parser_form
          && parser_form_document.parser_form_owner_count == 2
          && document_has_parser_form_owners(&parser_form_document));
    lxb_dom_node_remove(parser_form);
    CHECK(document_control_state_discard_subtree(
              &parser_form_document, parser_form)
          && document_control_parser_form_owner(parser_select) == NULL
          && document_control_parser_form_owner(parser_input) == NULL
          && parser_form_document.parser_form_owner_count == 0
          && !document_has_parser_form_owners(&parser_form_document));
    lxb_dom_node_destroy_deep(parser_form);
    document_destroy(&parser_form_document);
    CHECK(budget.current == control_state_baseline);

    puts("test: valueless attributes are present with an empty value");
    size_t cors_baseline = budget.current;
    PocDocument cors_document = {0};
    static const char cors_page[] =
        "<!doctype html><script id=bare crossorigin hidden></script>"
        "<script id=empty crossorigin=''></script>"
        "<script id=anonymous crossorigin=anonymous></script>"
        "<script id=credentials crossorigin=use-credentials></script>"
        "<script id=upper crossorigin=USE-CREDENTIALS></script>"
        "<script id=invalid crossorigin=use-credential></script>"
        "<script id=absent></script>";
    CHECK(document_parse(&cors_document, &budget, cors_page,
                         sizeof(cors_page) - 1u, 17));
    lxb_dom_node_t *cors_root = lxb_dom_interface_node(cors_document.html);
    static const struct {
        const char *id;
        TilefinchCorsSettings settings;
    } cors_cases[] = {
        {"bare", TILEFINCH_CORS_SETTINGS_ANONYMOUS},
        {"empty", TILEFINCH_CORS_SETTINGS_ANONYMOUS},
        {"anonymous", TILEFINCH_CORS_SETTINGS_ANONYMOUS},
        {"credentials", TILEFINCH_CORS_SETTINGS_USE_CREDENTIALS},
        {"upper", TILEFINCH_CORS_SETTINGS_USE_CREDENTIALS},
        {"invalid", TILEFINCH_CORS_SETTINGS_ANONYMOUS},
        {"absent", TILEFINCH_CORS_SETTINGS_NONE},
    };
    for (size_t i = 0; i < sizeof(cors_cases) / sizeof(cors_cases[0]); i++) {
        lxb_dom_node_t *script = find_id(cors_root, cors_cases[i].id);
        CHECK(script != NULL
              && document_cors_settings(script) == cors_cases[i].settings);
    }
    lxb_dom_node_t *bare_script = find_id(cors_root, "bare");
    size_t bare_length = 1;
    /* lexbor keeps no value for a valueless attribute; it still reads as
       present, with the empty value the DOM gives it. */
    const lxb_dom_attr_t *bare_attr = lxb_dom_element_attr_by_name(
        lxb_dom_interface_element(bare_script),
        (const lxb_char_t *) "crossorigin", 11);
    CHECK(bare_attr != NULL && bare_attr->value == NULL);
    const char *bare_value = document_attribute(
        bare_script, "crossorigin", &bare_length);
    CHECK(bare_value != NULL && bare_length == 0);
    CHECK(document_attribute(bare_script, "hidden", &bare_length) != NULL
          && bare_length == 0);
    CHECK(document_attribute(bare_script, "async", &bare_length) == NULL
          && bare_length == 0);
    /* setAttribute(name, "") and removal. */
    lxb_dom_element_t *absent_element =
        lxb_dom_interface_element(find_id(cors_root, "absent"));
    CHECK(lxb_dom_element_set_attribute(
              absent_element, (const lxb_char_t *) "crossorigin", 11,
              (const lxb_char_t *) "", 0) != NULL
          && document_cors_settings(lxb_dom_interface_node(absent_element))
                 == TILEFINCH_CORS_SETTINGS_ANONYMOUS);
    CHECK(lxb_dom_element_remove_attribute(
              absent_element, (const lxb_char_t *) "crossorigin", 11)
              == LXB_STATUS_OK
          && document_cors_settings(lxb_dom_interface_node(absent_element))
                 == TILEFINCH_CORS_SETTINGS_NONE);
    /* The raw-text form the speculative scanner reads. */
    CHECK(tilefinch_cors_settings(NULL, 0) == TILEFINCH_CORS_SETTINGS_NONE
          && tilefinch_cors_settings("", 0)
                 == TILEFINCH_CORS_SETTINGS_ANONYMOUS
          && tilefinch_cors_settings("Use-Credentials>", 15)
                 == TILEFINCH_CORS_SETTINGS_USE_CREDENTIALS
          && tilefinch_cors_settings("use-credentials", 14)
                 == TILEFINCH_CORS_SETTINGS_ANONYMOUS);
    /* No CORS includes credentials (no-cors); a module script's CORS
       request without the attribute is same-origin. */
    CHECK(tilefinch_cors_settings_credentials(
              TILEFINCH_CORS_SETTINGS_NONE, false)
              == TILEFINCH_CREDENTIALS_INCLUDE
          && tilefinch_cors_settings_credentials(
                 TILEFINCH_CORS_SETTINGS_NONE, true)
                 == TILEFINCH_CREDENTIALS_SAME_ORIGIN
          && tilefinch_cors_settings_credentials(
                 TILEFINCH_CORS_SETTINGS_ANONYMOUS, true)
                 == TILEFINCH_CREDENTIALS_SAME_ORIGIN
          && tilefinch_cors_settings_credentials(
                 TILEFINCH_CORS_SETTINGS_USE_CREDENTIALS, true)
                 == TILEFINCH_CREDENTIALS_INCLUDE);
    document_destroy(&cors_document);
    CHECK(budget.current == cors_baseline);

    puts("test: cache gone");
    layout_destroy(&layout);
    puts("test: layout gone");
    stylesheet_destroy(&sheet);
    puts("test: style gone");
    document_destroy(&document);
    puts("test: document gone");
    CHECK(budget.current == 0);

    return 0;
}

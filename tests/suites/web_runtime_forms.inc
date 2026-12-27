    puts("test: Element prototype attribute methods");
    static const char attribute_prototype_page[] =
        "<!doctype html><body><div id=attribute-host></div><script>"
        "const methods=['getAttribute','getAttributeNS','getAttributeNames',"
        "'getAttributeNode','getAttributeNodeNS','setAttribute','setAttributeNS',"
        "'setAttributeNode','setAttributeNodeNS','removeAttribute',"
        "'removeAttributeNS','removeAttributeNode','hasAttribute',"
        "'hasAttributeNS','toggleAttribute'];"
        "let ok=methods.every(name=>typeof Element.prototype[name]==='function');"
        "if(ok){const host=document.getElementById('attribute-host'),"
        "detached=document.createElement('span'),"
        "secondary=document.implementation.createHTMLDocument('Other'),"
        "foreign=secondary.createElementNS('http://www.w3.org/2000/svg','g');"
        "for(const node of [host,detached,foreign]){"
        "node.setAttribute=()=>{throw Error('override must not run')};"
        "node.removeAttribute=()=>{throw Error('override must not run')};"
        "Element.prototype.setAttribute.apply(node,['data-probe','one']);"
        "ok=ok&&Element.prototype.getAttribute.call(node,'data-probe')==='one'"
        "&&Element.prototype.hasAttribute.call(node,'data-probe')"
        "&&Element.prototype.getAttributeNames.call(node).includes('data-probe');"
        "Element.prototype.removeAttribute.apply(node,['data-probe']);"
        "ok=ok&&Element.prototype.getAttribute.call(node,'data-probe')===null;"
        "delete node.setAttribute;delete node.removeAttribute;"
        "Element.prototype.setAttributeNS.call(node,'urn:probe','p:key','value');"
        "ok=ok&&Element.prototype.getAttributeNS.call(node,'urn:probe','key')==='value'"
        "&&Element.prototype.hasAttributeNS.call(node,'urn:probe','key');"
        "Element.prototype.removeAttributeNS.call(node,'urn:probe','key');"
        "ok=ok&&!Element.prototype.hasAttributeNS.call(node,'urn:probe','key');}"
        "class AttributeProbe extends HTMLElement{setAttribute(name,value){"
        "super.setAttribute(name,value+'!')}}"
        "customElements.define('attribute-probe',AttributeProbe);"
        "const custom=document.createElement('attribute-probe');"
        "custom.setAttribute('data-probe','custom');"
        "ok=ok&&custom.getAttribute('data-probe')==='custom!';}"
        "globalThis.pocSummary=ok?'attribute-prototype:ok':'attribute-prototype:fail';"
        "</script></body>";
    static NavigationSession attribute_prototype_navigation;
    CHECK(navigation_init(&attribute_prototype_navigation, &budget, 2));
    navigation_enable_scripts(&attribute_prototype_navigation, 3 * MIB, 1000);
    uint64_t attribute_prototype_generation =
        navigation_begin(&attribute_prototype_navigation);
    bool attribute_prototype_committed = navigation_commit_html(
              &attribute_prototype_navigation, attribute_prototype_generation,
              "https://prototype.test/", attribute_prototype_page,
              strlen(attribute_prototype_page), 480, NULL, NULL, true);
    CHECK(attribute_prototype_committed
          && strcmp(attribute_prototype_navigation.page.script_result.summary,
                    "attribute-prototype:ok") == 0);
    navigation_destroy(&attribute_prototype_navigation);
    CHECK(budget.current == 0);

    /* The attribute reflects its own element; :disabled also inherits. */
    puts("test: inherited fieldset disabled state");
    static const char disabled_page[] =
        "<!doctype html><style>input:disabled{width:61px}input:enabled{height:31px}"
        "</style><body><form id=form><fieldset id=set disabled><legend>Legend "
        "<input id=legend-input name=legend value=yes required></legend>"
        "<input id=blocked-input name=blocked value=no required></fieldset>"
        "<input id=own-disabled name=own value=no disabled><select id=select "
        "name=choice><optgroup disabled><option id=disabled-option value=no "
        "selected>No</option></optgroup><option value=yes>Yes</option></select>"
        "</form><p id=result>WAIT</p><script>const form=document.getElementById("
        "'form'),legend=document.getElementById('legend-input'),blocked=document."
        "getElementById('blocked-input'),own=document.getElementById('own-disabled'),"
        "option=document.getElementById('disabled-option'),set=document.getElementById("
        "'set'),data=new FormData(form);globalThis.pocSummary=set instanceof "
        "HTMLFieldSetElement&&set.elements.length===2&&!legend.disabled&&legend."
        "matches(':enabled')&&!blocked.disabled&&blocked.matches(':disabled')&&"
        "own.disabled&&!option.disabled&&option.matches(':disabled')&&data.get('legend')==='yes'&&!data.has("
        "'blocked')&&!data.has('own')&&!data.has('choice')&&form.checkValidity()?"
        "'disabled:ok':"
        "'disabled:fail';document.getElementById('result').textContent=pocSummary;"
        "</script></body>";
    static NavigationSession disabled_navigation;
    CHECK(navigation_init(&disabled_navigation, &budget, 2));
    navigation_enable_scripts(&disabled_navigation, 3 * MIB, 1000);
    uint64_t disabled_generation = navigation_begin(&disabled_navigation);
    CHECK(navigation_commit_html(
              &disabled_navigation, disabled_generation,
              "https://disabled.test/", disabled_page,
              strlen(disabled_page), 480, NULL, NULL, true)
          && strcmp(disabled_navigation.page.script_result.summary,
                    "disabled:ok") == 0);
    lxb_dom_node_t *disabled_root = lxb_dom_interface_node(
        disabled_navigation.page.document.html);
    lxb_dom_node_t *legend_input_node = find_id(disabled_root, "legend-input");
    lxb_dom_node_t *blocked_input_node = find_id(disabled_root, "blocked-input");
    BrowserController disabled_controller;
    CHECK(controller_init(&disabled_controller, &disabled_navigation)
          && controller_focus_node(&disabled_controller, legend_input_node)
          && !controller_focus_node(&disabled_controller, blocked_input_node));
    navigation_destroy(&disabled_navigation);
    CHECK(budget.current == 0);

    puts("test: WPT-derived form and selector compatibility");
    static const char wpt_compatibility_page[] =
        "<!doctype html><body><div id=css-text-host></div><script>"
        "const textarea=document.createElement('textarea');"
        "textarea.textContent='before\\r\\nafter';"
        "const textareaDefaults=textarea.defaultValue==='before\\r\\nafter'"
        "&&textarea.value==='before\\nafter';textarea.value='dirty';"
        "textarea.textContent='new default';"
        "const textareaDirty=textarea.defaultValue==='new default'"
        "&&textarea.value==='dirty';"
        "const input=document.createElement('input');input.type='text';"
        "input.value='a\\r\\nb';const inputText=input.value==='ab';"
        "input.type='checkbox';input.removeAttribute('value');"
        "const checkboxDefault=input.value==='on'&&!input.indeterminate;"
        "const select=document.createElement('select'),first=new Option(' one '),"
        "second=new Option('two');select.append(first,second);"
        "const selected=select.selectedOptions,liveBefore=selected.length===1"
        "&&selected[0]===first&&first.value==='one';second.selected=true;"
        "const liveAfter=selected.length===1&&selected[0]===second"
        "&&!second.hasAttribute('selected');"
        "const selectorStyle=document.createElement('style');"
        "document.head.append(selectorStyle);const selectorSheet=selectorStyle.sheet;"
        "selectorSheet.insertRule(':is(main, article) > p{}');"
        "const selectorSupports=CSS.supports("
        "'selector(:where(main, article) > p)'),selectorSerialized="
        "selectorSheet.cssRules[0].selectorText===':is(main, article) > p',"
        "selectors=selectorSupports&&selectorSerialized;"
        "const text=document.createTextNode('🌠test');"
        "text.insertData(2,'-');text.replaceData(3,2,'OK');"
        "const characterData=text.data==='🌠-OKst'&&text.length===7"
        "&&text.substringData(0,2)==='🌠';"
        "let characterDataException=false;try{text.deleteData(8,1)}"
        "catch(error){characterDataException=error instanceof DOMException"
        "&&error.name==='IndexSizeError'}"
        "const adjacentHost=document.createElement('div'),"
        "adjacentChild=document.createElement('span');"
        "adjacentHost.insertAdjacentElement('afterbegin',adjacentChild);"
        "adjacentChild.insertAdjacentText('afterend','tail');"
        "const adjacent=adjacentHost.firstChild===adjacentChild"
        "&&adjacentHost.lastChild.textContent==='tail';"
        "const cssTextHost=document.getElementById('css-text-host');"
        "cssTextHost.style.cssText='--space:pre;white-space:var(--space)';"
        "const cssTextValue=cssTextHost.style.cssText.includes('--space: pre'),"
        "emptyStyle=document.createElement('div');"
        "emptyStyle.style.cssText='color:red';"
        "emptyStyle.style.removeProperty('color');"
        "const emptyStyleAfterRemove=emptyStyle.hasAttribute('style')"
        "&&emptyStyle.getAttribute('style')===''&&emptyStyle.matches('[style=\"\"]');"
        "emptyStyle.style.cssText='color:blue';emptyStyle.style.cssText='';"
        "const emptyStyleAfterCssText=emptyStyle.hasAttribute('style')"
        "&&emptyStyle.getAttribute('style')==='';"
        "emptyStyle.removeAttribute('style');"
        "const explicitStyleRemoval=!emptyStyle.hasAttribute('style'),"
        "styleFallback=document.createElement('div');"
        "styleFallback.id='style-fallback';document.body.append(styleFallback);"
        "const deletedOwnStyle=delete styleFallback.style,"
        "styleFallbackIdentity=document.querySelector('#style-fallback')"
        "===styleFallback;styleFallback.style.display='none';"
        "const prototypeStyleFallback=deletedOwnStyle&&styleFallbackIdentity"
        "&&!Object.prototype.hasOwnProperty.call(styleFallback,'style')"
        "&&styleFallback.style.display==='none'"
        "&&styleFallback.getAttribute('style').includes('display'),"
        "reservedCustomProperty=!CSS.supports('--','initial'),"
        "supportsGrid=CSS.supports('display','grid'),"
        "supportsSubgrid=!CSS.supports('display','subgrid'),"
        "supportsQuery=CSS.supports("
        "'(display:grid) and (not (display:subgrid))'),"
        "supportsValues=supportsGrid&&supportsSubgrid&&supportsQuery,"
        "cssText=cssTextValue&&reservedCustomProperty&&supportsValues;"
        "globalThis.pocSummary=textareaDefaults&&textareaDirty&&inputText"
        "&&checkboxDefault&&liveBefore&&liveAfter&&selectors&&characterData"
        "&&characterDataException&&adjacent&&cssText"
        "&&emptyStyleAfterRemove&&emptyStyleAfterCssText&&explicitStyleRemoval"
        "&&prototypeStyleFallback"
        "&&DOMException.SYNTAX_ERR===12?'wpt-compat:ok':'wpt-compat:'"
        "+[textareaDefaults,textareaDirty,inputText,checkboxDefault,"
        "liveBefore,liveAfter,selectors,characterData,"
        "characterDataException,adjacent,cssText,"
        "emptyStyleAfterRemove,emptyStyleAfterCssText,explicitStyleRemoval,"
        "prototypeStyleFallback,"
        "DOMException.SYNTAX_ERR===12,"
        "selectorSupports,selectorSerialized,cssTextValue,supportsValues,"
        "supportsGrid,supportsSubgrid,supportsQuery,"
        "reservedCustomProperty]."
        "map(Number).join('');"
        "</script></body>";
    static NavigationSession wpt_compatibility_navigation;
    CHECK(navigation_init(&wpt_compatibility_navigation, &budget, 2));
    navigation_enable_scripts(&wpt_compatibility_navigation, 4 * MIB, 1000);
    uint64_t wpt_compatibility_generation =
        navigation_begin(&wpt_compatibility_navigation);
    bool wpt_compatibility_committed = navigation_commit_html(
        &wpt_compatibility_navigation, wpt_compatibility_generation,
        "https://wpt-compatibility.test/", wpt_compatibility_page,
        strlen(wpt_compatibility_page), 480, NULL, NULL, true);
    if (!wpt_compatibility_committed
        || strcmp(wpt_compatibility_navigation.page.script_result.summary,
                  "wpt-compat:ok") != 0) {
        fprintf(stderr, "wpt compatibility committed=%d summary=%s error=%s\n",
                wpt_compatibility_committed,
                wpt_compatibility_navigation.page.script_result.summary,
                wpt_compatibility_navigation.page.script_result.error);
    }
    CHECK(wpt_compatibility_committed
          && strcmp(
                 wpt_compatibility_navigation.page.script_result.summary,
                 "wpt-compat:ok") == 0);
    navigation_destroy(&wpt_compatibility_navigation);
    CHECK(budget.current == 0);

    puts("test: document-owned registered CSS lengths");
    static const char registered_property_page[] =
        "<!doctype html><style>"
        "@property --unit{syntax:'<length>';inherits:false;initial-value:3px}"
        "#parent{font-size:16px;--unit:calc(1em / 16)}"
        "#child{font-size:10px;width:calc(40 * var(--unit))}"
        "</style><div id=parent><span id=child>x</span></div><script>"
        "let duplicate=false,invalid=0,order='';"
        "CSS.registerProperty({get inherits(){order+='i';return true},"
        "get initialValue(){order+='v';return '1px'},"
        "get name(){order+='n';return '--unit'},"
        "get syntax(){order+='s';return '<length>'}});"
        "try{CSS.registerProperty({name:'--unit',inherits:true,"
        "syntax:'<length>',initialValue:'1px'})}catch(e){"
        "duplicate=e.name==='InvalidModificationError'}"
        "for(const value of ['1em','10%','auto','var(--x)','1']){"
        "try{CSS.registerProperty({name:'--bad',inherits:false,"
        "syntax:'<length>',initialValue:value})}catch(e){"
        "if(e.name==='SyntaxError')invalid++}}"
        "CSS.registerProperty({name:'--bad',inherits:false,"
        "syntax:'<length>',initialValue:'calc(2px + 3px)'});"
        "globalThis.pocSummary=duplicate&&invalid===5&&order==='ivns'"
        "&&CSS.registerProperty.name==='registerProperty'"
        "&&CSS.registerProperty.length===1"
        "&&Object.getOwnPropertyDescriptor(CSS,'registerProperty').enumerable"
        "&&typeof globalThis.__tilefinchRegisterProperty==='undefined'"
        "?'register:ok':'register:bad:'+duplicate+':'+invalid+':'+order;</script>";
    static NavigationSession registered_navigation;
    CHECK(navigation_init(&registered_navigation, &budget, 2));
    navigation_enable_scripts(&registered_navigation, 4 * MIB, 1000);
    uint64_t registered_generation = navigation_begin(&registered_navigation);
    CHECK(navigation_commit_html(&registered_navigation, registered_generation,
        "https://registered.test/", registered_property_page,
        sizeof(registered_property_page) - 1u, 480, NULL, NULL, true));
    CHECK(strcmp(registered_navigation.page.script_result.summary,
                 "register:ok") == 0);
    CHECK(registered_navigation.page.document.registered_property_count == 2);
    Stylesheet *registered_sheet = &registered_navigation.page.stylesheet;
    CHECK(registered_sheet->registered_property_count == 2);
    CHECK(stylesheet_reset_document_rules(registered_sheet));
    CHECK(registered_sheet->registered_property_count == 2);
    stylesheet_destroy(registered_sheet);
    CHECK(stylesheet_build(registered_sheet, &budget,
        &registered_navigation.page.document, 480));
    CHECK(registered_sheet->registered_property_count == 2);
    ScriptResult registered_probe = {0};
    CHECK(script_runtime_evaluate_diagnostic(registered_navigation.page.runtime,
        "pocSummary=getComputedStyle(document.getElementById('child'))"
        ".getPropertyValue('--unit')", "<registered-rebuild>", &registered_probe));
    CHECK(strcmp(registered_probe.summary, "1px") == 0);
    navigation_destroy(&registered_navigation);
    CHECK(budget.current == 0);

    /* The sheet keeps a long address apart from the value naming it; a
       script reads the value whole. */
    puts("test: scripts read long CSS picture addresses whole");
    static const char long_address_page[] =
        "<!doctype html><style id=s></style><div id=a></div><div id=b></div>"
        "<script>const u='data:image/png;base64,'+'QUJD'.repeat(900);"
        "document.getElementById('s').textContent="
        "':root{--i:url(\"'+u+'\");--two:url('+u+') 0 0,url(x.png)}'"
        "+'#a{background-image:var(--i)}';"
        "</script>";
    static NavigationSession long_address_navigation;
    CHECK(navigation_init(&long_address_navigation, &budget, 2));
    navigation_enable_scripts(&long_address_navigation, 4 * MIB, 1000);
    uint64_t long_address_generation =
        navigation_begin(&long_address_navigation);
    CHECK(navigation_commit_html(&long_address_navigation,
        long_address_generation, "https://address.test/", long_address_page,
        sizeof(long_address_page) - 1u, 480, NULL, NULL, true));
    ScriptResult long_address_probe = {0};
    CHECK(script_runtime_evaluate_diagnostic(
        long_address_navigation.page.runtime,
        "pocSummary=(()=>{const u='data:image/png;base64,'+'QUJD'.repeat(900),"
        "v=(i,n)=>getComputedStyle(document.getElementById(i))"
        ".getPropertyValue(n).trim();"
        "document.getElementById('b').style.backgroundImage='url(\"'+u+'\")';"
        "return [v('a','background-image')==='url(\"'+u+'\")',"
        "v('b','background-image')==='url(\"'+u+'\")',"
        "v('a','--i')==='url(\"'+u+'\")',"
        "v('a','--two')==='url('+u+') 0 0,url(x.png)',"
        /* Theme scripts set many properties on one element. */
        "(()=>{const s=document.documentElement.style,n=200;"
        "for(let i=0;i<n;i++)s.setProperty('--theme-'+i,'value-'+i);"
        "s.setProperty('--theme-7','changed');s.removeProperty('--theme-8');"
        "const c=getComputedStyle(document.body);let held=0;"
        "for(let i=0;i<n;i++)held+=c.getPropertyValue('--theme-'+i).trim()"
        "===(i===7?'changed':i===8?'':'value-'+i);"
        "return held+'/'+s.length})()].join()})()",
        "<long-address>", &long_address_probe));
    if (strcmp(long_address_probe.summary,
               "true,true,true,true,200/199") != 0)
        fprintf(stderr, "long addresses: %s\n", long_address_probe.summary);
    CHECK(strcmp(long_address_probe.summary,
                 "true,true,true,true,200/199") == 0);
    /* A sanitizer keeps a template document's methods and calls them on the
       documents it parses; the fragment it answers moves into the page. */
    ScriptResult sanitizer_probe = {0};
    CHECK(script_runtime_evaluate_diagnostic(
        long_address_navigation.page.runtime,
        "pocSummary=(()=>{const d=document,"
        "t=d.createElement('template').content.ownerDocument,"
        "p=new DOMParser().parseFromString('<b id=k>x</b>y','text/html'),"
        "f=t.createDocumentFragment.call(p),h=d.createElement('div'),"
        "n=t.getElementsByTagName.call(p,'b').length"
        "+t.querySelectorAll.call(p,'b').length;"
        "while(p.body.firstChild)f.appendChild(p.body.firstChild);"
        "const c=d.importNode(f,true),k=f.getElementById('k')!==null;"
        "h.appendChild(c);h.appendChild(f);"
        "return [n,c instanceof DocumentFragment,c.nodeName,k,h.innerHTML,"
        "f.childNodes.length].join()})()",
        "<sanitizer>", &sanitizer_probe));
    if (strcmp(sanitizer_probe.summary, "2,true,#document-fragment,true,"
               "<b id=\"k\">x</b>y<b id=\"k\">x</b>y,0") != 0)
        fprintf(stderr, "sanitizer: %s\n", sanitizer_probe.summary);
    CHECK(strcmp(sanitizer_probe.summary, "2,true,#document-fragment,true,"
                 "<b id=\"k\">x</b>y<b id=\"k\">x</b>y,0") == 0);
    navigation_destroy(&long_address_navigation);
    CHECK(budget.current == 0);

    /* @property and CSS.registerProperty() apply one set of rules. They
       used to disagree: @property accepted any syntax string and relative
       <length> initial values, while the API refused every syntax but "*"
       and <length>. Each pair registers the same definition both ways. */
    puts("test: @property and CSS.registerProperty share registration rules");
    static const char registration_rules_page[] =
        "<!doctype html><style>"
        "@property --rule-rel{syntax:'<length>';inherits:false;"
        "initial-value:1em}"
        "@property --rule-color{syntax:'<color>';inherits:false;"
        "initial-value:red}"
        "@property --rule-list{syntax:'<length>+ | auto';inherits:false;"
        "initial-value:1px 2px}"
        "@property --rule-typo{syntax:'<lenght>';inherits:false;"
        "initial-value:1px}"
        "@property --rule.dot{syntax:'*';inherits:false;initial-value:x}"
        "</style><body><script>"
        "const api=(name,syntax,initialValue)=>{try{CSS.registerProperty("
        "{name,syntax,inherits:false,initialValue});return 1}catch(e){"
        "return e.name==='SyntaxError'?0:'?'+e.name}};"
        "const rule=name=>getComputedStyle(document.body)"
        ".getPropertyValue(name)!==''?1:0;"
        "globalThis.pocSummary=["
        "rule('--rule-rel'),api('--api-rel','<length>','1em'),"
        "rule('--rule-color'),api('--api-color','<color>','red'),"
        "rule('--rule-list'),api('--api-list','<length>+ | auto','1px 2px'),"
        "rule('--rule-typo'),api('--api-typo','<lenght>','1px'),"
        "rule('--rule.dot'),api('--api.dot','*','x')].join('')</script>";
    static NavigationSession registration_rules_navigation;
    CHECK(navigation_init(&registration_rules_navigation, &budget, 2));
    navigation_enable_scripts(&registration_rules_navigation, 4 * MIB, 1000);
    uint64_t registration_rules_generation =
        navigation_begin(&registration_rules_navigation);
    CHECK(navigation_commit_html(&registration_rules_navigation,
        registration_rules_generation, "https://registered.test/",
        registration_rules_page, sizeof(registration_rules_page) - 1u, 480,
        NULL, NULL, true));
    if (strcmp(registration_rules_navigation.page.script_result.summary,
               "0011110000") != 0)
        fprintf(stderr, "registration rules: %s %s\n",
                registration_rules_navigation.page.script_result.summary,
                registration_rules_navigation.page.script_result.error);
    CHECK(strcmp(registration_rules_navigation.page.script_result.summary,
                 "0011110000") == 0);
    navigation_destroy(&registration_rules_navigation);
    CHECK(budget.current == 0);

    puts("test: bounded file, body, beacon, and stream APIs");
    static const char browser_io_page[] =
        "<!doctype html><body><script>"
        "const file=new File(new Set(['tile','finch']),'bird/name.txt',"
        "{type:'TEXT/PLAIN',lastModified:123}),slice=file.slice(4,9),"
        "fileInput=document.createElement('input');fileInput.type='file';"
        "const fileShape=file instanceof Blob&&file.name==='bird/name.txt'"
        "&&file.type==='text/plain'&&file.lastModified===123"
        "&&slice.size===5&&fileInput.files instanceof FileList"
        "&&fileInput.files.length===0&&fileInput.files.item(0)===null;"
        "const readerResult=new Promise(resolve=>{const reader=new FileReader;"
        "let events='';for(const name of ['loadstart','progress','load','loadend'])"
        "reader.addEventListener(name,()=>events+=name+',');"
        "reader.onload=()=>resolve(reader.result==='tilefinch'"
        "&&events==='loadstart,progress,load,');reader.readAsText(file);});"
        "const streamResult=(async()=>{"
        "const source=new ReadableStream({start(c){c.enqueue('one');"
        "c.enqueue('two');c.close();}}),branches=source.tee(),"
        "left=branches[0].getReader(),right=branches[1].getReader();"
        "const l1=await left.read(),r1=await right.read();"
        "const transformed=new TransformStream({transform(value,c){"
        "c.enqueue(String(value).toUpperCase());}}),writer=transformed.writable."
        "getWriter(),output=transformed.readable.getReader();"
        "const pendingOutput=output.read();await writer.write('psp');"
        "const transformedValue=await pendingOutput;"
        "await writer.close();const transformedEnd=await output.read();"
        "const response=new Response(new ReadableStream({start(c){"
        "c.enqueue(new TextEncoder().encode('a=1&b=two'));c.close();}}),"
        "{headers:{'content-type':'application/x-www-form-urlencoded'}}),"
        "data=await response.formData();"
        "return l1.value==='one'&&r1.value==='one'"
        "&&transformedValue.value==='PSP'&&transformedEnd.done"
        "&&data.get('a')==='1'&&data.get('b')==='two';})();"
        "const streamLifecycleResult=(async()=>{const bounded=promise=>Promise."
        "race([promise,new Promise(resolve=>setTimeout(()=>resolve('timeout'),20))]);"
        "let pulls=0;const concurrent=new ReadableStream({pull(c){c.enqueue("
        "++pulls);if(pulls===2)c.close()}}),concurrentReader=concurrent.getReader(),"
        "concurrentReads=await bounded(Promise.all([concurrentReader.read(),"
        "concurrentReader.read()]));const abortReason={kind:'pipe-abort'},"
        "abortController=new AbortController;let sourceCancel=null,sinkAbort=null;"
        "const idleSource=new ReadableStream({start(){},cancel(reason){sourceCancel=reason}}),"
        "idleSink=new WritableStream({abort(reason){sinkAbort=reason}}),pipe=idleSource."
        "pipeTo(idleSink,{signal:abortController.signal}).then(()=>false,error=>"
        "error===abortReason);abortController.abort(abortReason);const pipeResult="
        "await bounded(pipe),transformReason={kind:'transform-error'},transform="
        "new TransformStream({transform(){throw transformReason}}),transformReader="
        "transform.readable.getReader(),transformWriter=transform.writable.getWriter(),"
        "transformRead=bounded(transformReader.read().then(()=>false,error=>error"
        "===transformReason)),transformWrite=await transformWriter.write('x').then("
        "()=>false,error=>error===transformReason),transformReadResult=await "
        "transformRead,teeSource=new ReadableStream({start(c){c.enqueue('kept');"
        "c.close()}}),teeBranches=teeSource.tee(),leftCancel=teeBranches[0].cancel("
        "'left'),rightReader=teeBranches[1].getReader(),rightFirst=await bounded("
        "rightReader.read()),rightEnd=await bounded(rightReader.read()),leftSettled="
        "await bounded(leftCancel.then(()=>true,()=>false));return Array.isArray("
        "concurrentReads)&&concurrentReads[0].value===1&&concurrentReads[1].value"
        "===2&&pipeResult===true&&sourceCancel===abortReason&&sinkAbort===abortReason"
        "&&!idleSource.locked&&!idleSink.locked&&transformWrite&&transformReadResult"
        "===true&&rightFirst.value==='kept'&&rightEnd.done&&leftSettled===true})();"
        "const flushFailureResult=(async()=>{for(const asynchronous of [false,true]){"
        "const reason={kind:asynchronous?'async-flush':'sync-flush'},stream=new "
        "TransformStream({flush(){if(asynchronous)return Promise.reject(reason);"
        "throw reason}}),reader=stream.readable.getReader(),writer=stream.writable."
        "getWriter(),read=reader.read().then(()=>false,error=>error===reason),"
        "readerClosed=reader.closed.then(()=>false,error=>error===reason),writerClosed="
        "writer.closed.then(()=>false,error=>error===reason),close=writer.close().then("
        "()=>false,error=>error===reason),results=await Promise.all([read,readerClosed,"
        "writerClosed,close]);if(!results.every(Boolean))return false}return true})();"
        "const readAll=async stream=>{const reader=stream.getReader(),chunks=[];"
        "let total=0;for(;;){const item=await reader.read();if(item.done)break;"
        "chunks.push(item.value);total+=item.value.byteLength;}const joined=new "
        "Uint8Array(total);let at=0;for(const chunk of chunks){joined.set(chunk,"
        "at);at+=chunk.byteLength;}return joined;};"
        "const compressionResult=(async()=>{let invalidFormat=false,malformed=false;"
        "try{new CompressionStream('br');}catch(error){invalidFormat=error instanceof "
        "TypeError;}const source=new Uint8Array(270000);for(let i=0;i<source.length;"
        "i++)source[i]=(i*29+7)&255;for(const format of ['deflate','deflate-raw',"
        "'gzip']){const compressor=new CompressionStream(format),writer=compressor."
        "writable.getWriter();await writer.write(source.subarray(0,90000));await "
        "writer.write(source.subarray(90000,180000));await writer.write(source."
        "subarray(180000));await writer.close();const packed=await readAll(compressor."
        "readable),decompressor=new DecompressionStream(format),inflateWriter="
        "decompressor.writable.getWriter();await inflateWriter.write(packed);await "
        "inflateWriter.close();const restored=await readAll(decompressor.readable);"
        "if(restored.length!==source.length) return false;for(let i=0;i<source.length;"
        "i+=997)if(restored[i]!==source[i])return false;}try{const broken=new "
        "DecompressionStream('gzip'),writer=broken.writable.getWriter();await writer."
        "write(new Uint8Array([1,2,3]));await writer.close();}catch(error){malformed="
        "error instanceof TypeError;}return invalidFormat&&malformed&&Object.prototype."
        "toString.call(new CompressionStream('gzip'))==='[object CompressionStream]'"
        "&&Object.prototype.toString.call(new DecompressionStream('gzip'))==="
        "'[object DecompressionStream]'&&Function.prototype.toString.call("
        "CompressionStream).includes('[native code]');})();"
        "const request=new Request('/submit',{method:'POST',"
        "body:new URLSearchParams({q:'bird'}),cache:'no-store',"
        "redirect:'manual',keepalive:true}),clone=request.clone(),"
        "bufferClone=request.clone(),"
        "requestAbortController=new AbortController(),"
        "followedRequest=new Request('/follow',{signal:requestAbortController.signal}),"
        "followedClone=followedRequest.clone(),followReason={kind:'follow'},"
        "response=Response.json({ok:true},{status:201}),"
        "redirect=Response.redirect('/next',303),"
        "bodyShape=request.body instanceof ReadableStream"
        "&&request.cache==='no-store'&&request.redirect==='manual'"
        "&&request.keepalive&&clone.method==='POST'"
        "&&followedRequest.signal!==requestAbortController.signal"
        "&&followedClone.signal!==followedRequest.signal"
        "&&request.referrer==='about:client'&&request.referrerPolicy===''"
        "&&response.status===201&&response.headers.get('content-type')"
        "==='application/json'&&redirect.status===303"
        "&&redirect.headers.get('location').endsWith('/next');"
        "requestAbortController.abort(followReason);const requestSignalShape="
        "followedRequest.signal.aborted&&followedClone.signal.aborted"
        "&&followedRequest.signal.reason===followReason"
        "&&followedClone.signal.reason===followReason;"
        "const mutableParams=new URLSearchParams({value:'before'}),"
        "snapshotRequest=new Request('/snapshot',{method:'POST',body:mutableParams}),"
        "mutableBytes=new Uint8Array([65]),byteRequest=new Request('/bytes',"
        "{method:'POST',body:mutableBytes});mutableParams.set('value','after');"
        "mutableBytes[0]=66;const requestReadProbe=new Request('/read',{method:"
        "'POST',body:'request'}),requestReader=requestReadProbe.body.getReader(),"
        "responseReadProbe=new Response('response'),responseReader="
        "responseReadProbe.body.getReader(),lockedState=!requestReadProbe.bodyUsed"
        "&&!responseReadProbe.bodyUsed;let requestCloneRejected=false,"
        "responseCloneRejected=false;try{requestReadProbe.clone()}catch(error){"
        "requestCloneRejected=error instanceof TypeError}try{responseReadProbe."
        "clone()}catch(error){responseCloneRejected=error instanceof TypeError}"
        "const bodyStateResult=Promise.all([snapshotRequest.text(),byteRequest."
        "text(),requestReader.read(),responseReader.read()]).then(values=>"
        "values[0]==='value=before'&&values[1]==='A'&&lockedState&&"
        "requestCloneRejected&&responseCloneRejected&&requestReadProbe.bodyUsed&&"
        "responseReadProbe.bodyUsed&&new TextDecoder().decode(values[2].value)==="
        "'request'&&new TextDecoder().decode(values[3].value)==='response');"
        "const crossReferrer=new Request('/cross',{referrer:"
        "'https://cross-origin.invalid/source'});let badReferrerPolicy=false;"
        "try{new Request('/bad',{referrerPolicy:"
        "'future-policy'})}catch(error){badReferrerPolicy=error instanceof TypeError}"
        "const explicitReferrer=new Request('/ref',{referrer:'/source#secret',"
        "referrerPolicy:'origin'}),referrerShape=crossReferrer.referrer==="
        "'about:client'&&badReferrerPolicy&&"
        "explicitReferrer.referrer.endsWith('/source')&&!explicitReferrer.referrer."
        "includes('#')&&explicitReferrer.referrerPolicy==='origin';"
        "const requestOwnershipResult=request.arrayBuffer().then(buffer=>{"
        "new Uint8Array(buffer)[0]=88;return bufferClone.text()}).then(text=>"
        "text==='q=bird');"
        "const beaconShape=typeof navigator.sendBeacon==='function'"
        "&&!navigator.sendBeacon('/too-large',new Blob([new Uint8Array(65537)]));"
        "Promise.all([readerResult,streamResult,compressionResult,response.json(),"
        "clone.text(),bodyStateResult,requestOwnershipResult,streamLifecycleResult,"
        "flushFailureResult]).then(values=>{globalThis.pocSummary="
        "fileShape&&bodyShape&&requestSignalShape&&beaconShape&&referrerShape&&values[0]&&values[1]"
        "&&values[2]&&values[3].ok&&values[4]==='q=bird'&&values[5]&&values[6]&&values[7]&&values[8]"
        "?'browser-io:ok':"
        "'browser-io:fail:'+Number(fileShape)+Number(bodyShape)+Number(requestSignalShape)+Number(beaconShape)"
        "+Number(referrerShape)+values.map(Number).join('');}).catch(error=>globalThis.pocSummary="
        "'browser-io:error:'+error);"
        "</script></body>";
    static NavigationSession browser_io_navigation;
    CHECK(navigation_init(&browser_io_navigation, &budget, 2));
    navigation_enable_scripts(&browser_io_navigation, 5 * MIB, 1000);
    uint64_t browser_io_generation =
        navigation_begin(&browser_io_navigation);
    bool browser_io_committed = navigation_commit_html(
        &browser_io_navigation, browser_io_generation,
        "https://browser-io.test/", browser_io_page,
        strlen(browser_io_page), 480, NULL, NULL, true);
    if (!browser_io_committed)
        fprintf(stderr, "browser IO commit failed: %.470s; script=%.470s watchdog-ms=%lu\n",
                browser_io_navigation.last_error,
                browser_io_navigation.page.script_result.error,
                browser_io_navigation.page.script_result.watchdog_elapsed_ms);
    CHECK(browser_io_committed);
    for (size_t tick = 0;
         tick < 16
         && strcmp(browser_io_navigation.page.script_result.summary,
                   "browser-io:ok") != 0;
         tick++)
        CHECK(navigation_advance_runtime(&browser_io_navigation, 1, 8));
    if (strcmp(browser_io_navigation.page.script_result.summary,
               "browser-io:ok") != 0)
        fprintf(stderr, "browser io summary=%s error=%s\n",
                browser_io_navigation.page.script_result.summary,
                browser_io_navigation.page.script_result.error);
    CHECK(strcmp(browser_io_navigation.page.script_result.summary,
                 "browser-io:ok") == 0);
    navigation_destroy(&browser_io_navigation);
    CHECK(budget.current == 0);

    puts("test: bounded Canvas 2D paths, transforms, pixels, and PNG");
    FontSet canvas_fonts = {0};
    CHECK(font_set_load(
        &canvas_fonts, &budget, TILEFINCH_TEST_SANS_FONT,
        TILEFINCH_TEST_SERIF_FONT, TILEFINCH_TEST_SANS_ITALIC_FONT,
        TILEFINCH_TEST_SANS_BOLD_FONT, TILEFINCH_TEST_SERIF_BOLD_FONT,
        TILEFINCH_TEST_METRIC_SANS_FONT,
        TILEFINCH_TEST_METRIC_SANS_BOLD_FONT, 2 * MIB));
    static const char canvas_page[] =
        "<!doctype html><body><script>"
        "const canvas=document.createElement('canvas');canvas.width=32;"
        "canvas.height=16;document.body.appendChild(canvas);"
        "const context=canvas.getContext('2d');"
        "context.fillStyle='#ff0000';context.fillRect(0,0,8,8);"
        "context.save();context.translate(8,0);context.fillStyle='#0000ff';"
        "context.fillRect(0,0,8,8);context.restore();"
        "const path=new Path2D;path.moveTo(16,0);path.lineTo(24,8);"
        "path.lineTo(16,8);path.closePath();context.fillStyle='#00ff00';"
        "context.fill(path);context.strokeStyle='#ffffff';context.lineWidth=1;"
        "context.stroke(path);context.setLineDash([2,1]);"
        "const gradient=context.createLinearGradient(0,8,8,8);"
        "gradient.addColorStop(0,'#000000');gradient.addColorStop(1,'#ffffff');"
        "context.fillStyle=gradient;context.fillRect(0,8,8,8);"
        "context.beginPath();context.moveTo(8,12);"
        "context.quadraticCurveTo(12,8,16,12);"
        "context.bezierCurveTo(18,14,20,10,22,12);context.stroke();"
        "context.beginPath();context.ellipse(27,12,3,2,0,0,Math.PI*2);"
        "context.stroke();"
        "const matrix=context.getTransform(),red=context.getImageData(1,1,1,1),"
        "blue=context.getImageData(9,1,1,1),inside=context.isPointInPath(path,18,4),"
        "gradientLeft=context.getImageData(0,9,1,1),"
        "gradientRight=context.getImageData(7,9,1,1),"
        "metrics=context.measureText('PSP'),copy=document.createElement('canvas');"
        "copy.width=32;copy.height=16;copy.getContext('2d').drawImage(canvas,0,0);"
        "const copied=copy.getContext('2d').getImageData(1,1,1,1),"
        "dataURL=canvas.toDataURL(),png=atob(dataURL.split(',')[1]),"
        "syncOk=context.canvas===canvas&&matrix.a===1&&matrix.e===0"
        "&&new DOMMatrix({a:2,b:0,c:0,d:3,e:4,f:5}).f===5"
        "&&(()=>{const css=new DOMMatrixReadOnly('matrix(1, 0, 0, 1, 12, -4)'),"
        "list=new DOMMatrixReadOnly('translate(8px, -3px) scale(2)'),"
        "three=new DOMMatrixReadOnly('matrix3d(1,0,0,0,0,1,0,0,0,0,1,0,7,9,0,1)');"
        "let invalid=false;try{new DOMMatrixReadOnly('translate(20%)')}catch(error)"
        "{invalid=error.name==='SyntaxError'}return css.e===12&&css.f===-4"
        "&&list.a===2&&list.d===2&&list.e===8&&list.f===-3&&three.e===7"
        "&&three.f===9&&css.is2D&&Object.prototype.toString.call(css)==="
        "'[object DOMMatrixReadOnly]'&&invalid})()"
        "&&context.getLineDash().join(',')==='2,1'&&inside&&metrics.width>0"
        "&&gradient instanceof CanvasGradient"
        "&&gradientRight.data[0]>gradientLeft.data[0]"
        "&&red.data.join(',')==='255,0,0,255'"
        "&&blue.data.join(',')==='0,0,255,255'"
        "&&copied.data.join(',')==='255,0,0,255'"
        "&&dataURL.startsWith('data:image/png;base64,')"
        "&&png.charCodeAt(0)===137&&png.slice(1,4)==='PNG';"
        "const advanced=document.createElement('canvas');advanced.width=64;"
        "advanced.height=40;document.body.appendChild(advanced);"
        "const draw=advanced.getContext('2d');"
        "draw.font='bold 16px sans-serif';const narrow=draw.measureText('III'),"
        "wide=draw.measureText('WWW');draw.fillStyle='white';"
        "draw.fillText('W',1,17);let glyphInk=0;for(const value of "
        "draw.getImageData(0,0,20,20).data.filter((_,i)=>i%4===3))"
        "if(value)glyphInk++;draw.save();draw.beginPath();draw.roundRect(24,1,16,14,4);"
        "draw.clip();draw.fillStyle='red';draw.beginPath();draw.rect(20,0,24,20);"
        "draw.fill();"
        "const clippedOut=draw.getImageData(23,1,1,1).data[3],"
        "clippedIn=draw.getImageData(28,5,1,1).data[3];draw.restore();"
        "const boundedClip=document.createElement('canvas');boundedClip.width=8;"
        "boundedClip.height=8;const bounded=boundedClip.getContext('2d');"
        "for(let i=0;i<5;i++){bounded.beginPath();bounded.moveTo(0,0);"
        "bounded.lineTo(8,0);bounded.lineTo(4,8);bounded.closePath();bounded.clip();}"
        "bounded.fillRect(0,0,8,8);const fifthClipEmpty="
        "bounded.getImageData(4,2,1,1).data[3]===0;"
        "const sprite=document.createElement('canvas');sprite.width=2;"
        "sprite.height=1;const spriteContext=sprite.getContext('2d');"
        "spriteContext.fillStyle='red';spriteContext.fillRect(0,0,1,1);"
        "spriteContext.fillStyle='blue';spriteContext.fillRect(1,0,1,1);"
        "draw.imageSmoothingEnabled=true;draw.drawImage(sprite,0,0,2,1,0,24,3,1);"
        "const smooth=draw.getImageData(1,24,1,1).data;"
        "draw.imageSmoothingEnabled=false;draw.drawImage(sprite,0,0,2,1,0,26,4,1);"
        "const nearestLeft=draw.getImageData(0,26,1,1).data,"
        "nearestRight=draw.getImageData(3,26,1,1).data;"
        "draw.beginPath();draw.moveTo(46,4);draw.arcTo(58,4,58,16,5);"
        "draw.lineTo(58,16);draw.lineWidth=4;draw.lineCap='round';"
        "draw.lineJoin='round';draw.miterLimit=8;draw.setLineDash([3,2]);"
        "draw.strokeStyle='lime';draw.stroke();const strokeHit="
        "draw.isPointInStroke(47,4),dashProbe=new Path2D;"
        "dashProbe.moveTo(0,38);dashProbe.lineTo(20,38);draw.setLineDash([4,4]);"
        "const dashOn=draw.isPointInStroke(dashProbe,2,38),"
        "dashOff=draw.isPointInStroke(dashProbe,6,38);let captured=0,capturedMoves=0;"
        "const captureOther=document.createElement('div');"
        "document.body.appendChild(captureOther);advanced.addEventListener("
        "'gotpointercapture',()=>captured++);advanced.addEventListener("
        "'lostpointercapture',()=>captured++);advanced.addEventListener("
        "'pointermove',event=>{if(event.pointerId===1&&Number.isFinite("
        "event.offsetX)&&Number.isFinite(event.offsetY))capturedMoves++;});"
        "advanced.setPointerCapture(1);__tilefinchDispatchActivationHandle("
        "captureOther.__handle,1,10,12,0,0,1);"
        "advanced.releasePointerCapture(1);const advancedOk=wide.width>narrow.width"
        "&&wide.actualBoundingBoxAscent>0&&glyphInk>8&&glyphInk<300"
        "&&clippedOut===0&&clippedIn===255&&fifthClipEmpty"
        "&&smooth[0]>0&&smooth[2]>0"
        "&&nearestLeft[0]===255&&nearestLeft[2]===0"
        "&&nearestRight[0]===0&&nearestRight[2]===255"
        "&&strokeHit&&dashOn&&!dashOff&&draw.getLineDash().join(',')==='4,4'"
        "&&draw.miterLimit===8&&captured===2&&capturedMoves===1;"
        "const diagnosticBefore="
        "{...__tilefinchCanvasDiagnostics};for(let i=0;i<130;i++)"
        "draw.fillRect(i%64,30+(i%8),1,1);draw.getImageData(0,30,1,1);"
        "const rectangleBatchOk=__tilefinchCanvasDiagnostics.rectangleCommands"
        "-diagnosticBefore.rectangleCommands===130&&"
        "__tilefinchCanvasDiagnostics.rectangleBatches"
        "-diagnosticBefore.rectangleBatches===5;const imageBefore="
        "{...__tilefinchCanvasDiagnostics};for(let i=0;i<18;i++)"
        "draw.drawImage(sprite,40,30,2,1);draw.getImageData(40,30,1,1);"
        "const imageBatchOk=__tilefinchCanvasDiagnostics.imageCommands"
        "-imageBefore.imageCommands===18&&__tilefinchCanvasDiagnostics.imageBatches"
        "-imageBefore.imageBatches===2;"
        "const paintCanvas=document.createElement('canvas');paintCanvas.width=64;"
        "paintCanvas.height=24;const paint=paintCanvas.getContext('2d'),paintBefore="
        "{...__tilefinchCanvasDiagnostics};paint.beginPath();paint.rect(1,1,8,8);"
        "paint.fill();paint.font='10px sans-serif';paint.fillText('A',12,10);"
        "paint.beginPath();paint.moveTo(24,2);paint.lineTo(32,10);paint.stroke();"
        "paint.strokeText('B',36,10);paint.getImageData(0,0,1,1);"
        "const paintBatchOk=__tilefinchCanvasDiagnostics.paintCommands"
        "-paintBefore.paintCommands===4&&__tilefinchCanvasDiagnostics.paintBatches"
        "-paintBefore.paintBatches===1&&__tilefinchCanvasDiagnostics.pathRasters"
        "-paintBefore.pathRasters===2&&__tilefinchCanvasDiagnostics.textRasters"
        "-paintBefore.textRasters===2;"
        "const svgCanvas=document.createElement('canvas');svgCanvas.width=40;"
        "svgCanvas.height=16;const svg=svgCanvas.getContext('2d'),"
        "svgPath=new Path2D('M1 1h8v8h-8z'),movedPath=new Path2D;"
        "movedPath.addPath(svgPath,new DOMMatrix({a:1,b:0,c:0,d:1,e:12,f:0}));"
        "svg.fillStyle='rgb(0,255,0)';svg.fill(svgPath);svg.fill(movedPath);"
        "const svgFirst=svg.getImageData(4,4,1,1).data,"
        "svgMoved=svg.getImageData(16,4,1,1).data,"
        "svgPathOk=svgFirst[1]===255&&svgMoved[1]===255"
        "&&svg.isPointInPath(svgPath,4,4)&&svg.isPointInPath(movedPath,16,4);"
        "const curveTextCanvas=document.createElement('canvas'),"
        "curveApiCanvas=document.createElement('canvas');curveTextCanvas.width="
        "curveApiCanvas.width=48;curveTextCanvas.height=curveApiCanvas.height=24;"
        "const curveTextContext=curveTextCanvas.getContext('2d'),"
        "curveApiContext=curveApiCanvas.getContext('2d'),curveText=new Path2D("
        "'M2 12Q6 2 10 12T18 12C20 2 24 2 26 12S32 22 34 12M36 12A4 4 0 0 1 44 12'),"
        "curveApi=new Path2D;curveApi.moveTo(2,12);"
        "curveApi.quadraticCurveTo(6,2,10,12);"
        "curveApi.quadraticCurveTo(14,22,18,12);"
        "curveApi.bezierCurveTo(20,2,24,2,26,12);"
        "curveApi.bezierCurveTo(28,22,32,22,34,12);curveApi.moveTo(36,12);"
        "curveApi.ellipse(40,12,4,4,0,Math.PI,Math.PI*2);"
        "curveTextContext.strokeStyle=curveApiContext.strokeStyle='white';"
        "curveTextContext.stroke(curveText);curveApiContext.stroke(curveApi);"
        "const curveTextPixels=curveTextContext.getImageData(0,0,48,24).data,"
        "curveApiPixels=curveApiContext.getImageData(0,0,48,24).data;"
        "let svgCurveOk=true;for(let i=0;i<curveTextPixels.length;i++)"
        "if(curveTextPixels[i]!==curveApiPixels[i]){svgCurveOk=false;break;}"
        "const shadowCanvas=document.createElement('canvas');shadowCanvas.width=24;"
        "shadowCanvas.height=12;const shadow=shadowCanvas.getContext('2d'),"
        "shadowBefore={...__tilefinchCanvasDiagnostics};shadow.fillStyle='red';"
        "shadow.shadowColor='rgb(0,255,0)';shadow.shadowOffsetX=8;"
        "shadow.fillRect(1,1,4,4);const shadowSource="
        "shadow.getImageData(2,2,1,1).data,shadowPixel="
        "shadow.getImageData(10,2,1,1).data,shadowOk=shadowSource[0]===255"
        "&&shadowSource[1]===0&&shadowPixel[0]===0&&shadowPixel[1]===255"
        "&&__tilefinchCanvasDiagnostics.shadowCommands"
        "-shadowBefore.shadowCommands===1;"
        "canvas.toBlob(blob=>blob.arrayBuffer().then(buffer=>{"
        "const bytes=new Uint8Array(buffer);globalThis.pocSummary="
        "syncOk&&advancedOk&&rectangleBatchOk&&imageBatchOk&&paintBatchOk"
        "&&svgPathOk&&svgCurveOk&&shadowOk&&blob.type==='image/png'"
        "&&bytes[0]===137?"
        "'canvas:ok':'canvas:fail:'+"
        "[syncOk,advancedOk,rectangleBatchOk,imageBatchOk,paintBatchOk,svgPathOk,"
        "svgCurveOk,shadowOk,blob.type,bytes[0],"
        "strokeHit,dashOn,dashOff,draw.getLineDash().join(',')].join('|');}));"
        "</script></body>";
    static NavigationSession canvas_navigation;
    CHECK(navigation_init(&canvas_navigation, &budget, 2));
    navigation_enable_scripts(&canvas_navigation, 6 * MIB, 1000);
    uint64_t canvas_generation = navigation_begin(&canvas_navigation);
    CHECK(navigation_commit_html(
        &canvas_navigation, canvas_generation,
        "https://canvas.test/", canvas_page, strlen(canvas_page),
        480, &canvas_fonts, NULL, true));
    for (size_t tick = 0;
         tick < 16
         && strcmp(canvas_navigation.page.script_result.summary,
                   "canvas:ok") != 0;
         tick++)
        CHECK(navigation_advance_runtime(&canvas_navigation, 1, 8));
    if (strcmp(canvas_navigation.page.script_result.summary,
               "canvas:ok") != 0)
        fprintf(stderr, "canvas summary=%s error=%s\n",
                canvas_navigation.page.script_result.summary,
                canvas_navigation.page.script_result.error);
    /* Canvas, and the layout-less geometry module: the host pointer
       dispatch measures its target for offsetX before layout has run. */
    CHECK(strcmp(canvas_navigation.page.script_result.summary,
                 "canvas:ok") == 0
          && canvas_navigation.page.script_result
                 .bootstrap_lazy_module_loads == 2
          && canvas_navigation.page.script_result
                 .bootstrap_lazy_module_failures == 0);
    navigation_destroy(&canvas_navigation);
    font_set_destroy(&canvas_fonts);
    CHECK(budget.current == 0);

    puts("test: bounded native input widgets and controller defaults");
    static const char native_controls_page[] =
        "<!doctype html><body><form id=form action=/submit method=post>"
        "<input id=check name=check type=checkbox>"
        "<input id=radio name=mode type=radio value=a>"
        "<input id=slider name=slider type=range min=10 max=20 step=2 value=14>"
        "<input id=count name=count type=number min=1 max=9 step=2 value=1>"
        "<select id=choice name=choice><option value=a selected>A</option>"
        "<option value=b>B</option></select>"
        "<input id=send name=send type=submit value=SEND>"
        "<input id=reset type=reset value=RESET>"
        "<input id=plain value=text></form><script>"
        "const count=document.getElementById('count'),"
        "slider=document.getElementById('slider'),"
        "reset=document.getElementById('reset'),"
        "plain=document.getElementById('plain');"
        "count.stepUp(2);const up=count.value==='5';"
        "count.stepDown();const down=count.value==='3';"
        "slider.stepUp();slider.stepDown();"
        "const fractional=document.createElement('input');"
        "fractional.type='number';fractional.value='0.1';fractional.step='0.1';"
        "fractional.stepUp(2);const exact=fractional.value==='0.3';"
        "const offStep=document.createElement('input');offStep.type='number';"
        "offStep.min='0';offStep.step='2';offStep.value='3';offStep.stepUp();"
        "const snapped=offStep.value==='4';"
        "let invalid=false;try{plain.stepUp()}catch(error){invalid="
        "error instanceof DOMException&&error.name==='InvalidStateError'}"
        "count.value='7';reset.click();const resetOk=count.value==='1';"
        "globalThis.pocSummary=up&&down&&slider.value==='14'&&exact&&snapped"
        "&&invalid&&resetOk"
        "?'native-controls:ok':'native-controls:fail';"
        "</script></body>";
    static NavigationSession native_controls_navigation;
    CHECK(navigation_init(&native_controls_navigation, &budget, 2));
    navigation_enable_scripts(&native_controls_navigation, 4 * MIB, 1000);
    uint64_t native_controls_generation =
        navigation_begin(&native_controls_navigation);
    CHECK(navigation_commit_html(
              &native_controls_navigation, native_controls_generation,
              "https://native-controls.test/", native_controls_page,
              strlen(native_controls_page), 480, NULL, NULL, true)
          && strcmp(native_controls_navigation.page.script_result.summary,
                    "native-controls:ok") == 0);
    lxb_dom_node_t *native_controls_root = lxb_dom_interface_node(
        native_controls_navigation.page.document.html);
    lxb_dom_node_t *native_check = find_id(native_controls_root, "check");
    lxb_dom_node_t *native_slider = find_id(native_controls_root, "slider");
    lxb_dom_node_t *native_count = find_id(native_controls_root, "count");
    lxb_dom_node_t *native_choice = find_id(native_controls_root, "choice");
    lxb_dom_node_t *native_send = find_id(native_controls_root, "send");
    lxb_dom_node_t *native_reset = find_id(native_controls_root, "reset");
    const ControlRegion *check_region = NULL, *slider_region = NULL;
    const ControlRegion *count_region = NULL, *choice_region = NULL;
    const ControlRegion *send_region = NULL, *reset_region = NULL;
    for (size_t i = 0;
         i < native_controls_navigation.page.layout.control_count; i++) {
        const ControlRegion *region =
            &native_controls_navigation.page.layout.controls[i];
        if (region->node == native_check) check_region = region;
        else if (region->node == native_slider) slider_region = region;
        else if (region->node == native_count) count_region = region;
        else if (region->node == native_choice) choice_region = region;
        else if (region->node == native_send) send_region = region;
        else if (region->node == native_reset) reset_region = region;
    }
    if (check_region == NULL || slider_region == NULL || count_region == NULL
        || choice_region == NULL || send_region == NULL
        || reset_region == NULL
        || check_region->type != CONTROL_TOGGLE
        || slider_region->type != CONTROL_RANGE
        || count_region->type != CONTROL_INPUT
        || choice_region->type != CONTROL_SELECT
        || send_region->type != CONTROL_BUTTON
        || reset_region->type != CONTROL_BUTTON
        || check_region->width < 18 || check_region->width > 32
        || check_region->height < 18 || check_region->height > 32
        || slider_region->width != 160
        || slider_region->height < 20 || slider_region->height > 32
        || send_region->width <= 32 || send_region->width >= 96) {
        fprintf(
            stderr,
            "native regions check=%p:%d:%dx%d slider=%p:%d:%dx%d "
            "count=%p:%d choice=%p:%d send=%p:%d:%dx%d reset=%p:%d\n",
            (void *) check_region,
            check_region == NULL ? -1 : (int) check_region->type,
            check_region == NULL ? -1 : check_region->width,
            check_region == NULL ? -1 : check_region->height,
            (void *) slider_region,
            slider_region == NULL ? -1 : (int) slider_region->type,
            slider_region == NULL ? -1 : slider_region->width,
            slider_region == NULL ? -1 : slider_region->height,
            (void *) count_region,
            count_region == NULL ? -1 : (int) count_region->type,
            (void *) choice_region,
            choice_region == NULL ? -1 : (int) choice_region->type,
            (void *) send_region,
            send_region == NULL ? -1 : (int) send_region->type,
            send_region == NULL ? -1 : send_region->width,
            send_region == NULL ? -1 : send_region->height,
            (void *) reset_region,
            reset_region == NULL ? -1 : (int) reset_region->type);
    }
    CHECK(check_region != NULL && check_region->type == CONTROL_TOGGLE
          && check_region->width >= 18 && check_region->width <= 32
          && check_region->height >= 18 && check_region->height <= 32
          && slider_region != NULL && slider_region->type == CONTROL_RANGE
          && slider_region->width == 160
          && slider_region->height >= 20 && slider_region->height <= 32
          && count_region != NULL && count_region->type == CONTROL_INPUT
          && choice_region != NULL && choice_region->type == CONTROL_SELECT
          && send_region != NULL && send_region->type == CONTROL_BUTTON
          /* Its measured label plus padding and borders; the exact
             pixels follow the font (Chromium: 54px for SEND). */
          && send_region->width > 32 && send_region->width < 96
          && reset_region != NULL && reset_region->type == CONTROL_BUTTON);
    bool toggle_stroke = false;
    for (size_t i = 0;
         i < native_controls_navigation.page.layout.count; i++) {
        const DrawCommand *command =
            &native_controls_navigation.page.layout.commands[i];
        if (command->type == DRAW_STROKE_RECT
            && command->x >= check_region->x
            && command->x + command->width
                   <= check_region->x + check_region->width
            && command->y >= check_region->y
            && command->y + command->height
                   <= check_region->y + check_region->height) {
            toggle_stroke = true;
            break;
        }
    }
    CHECK(toggle_stroke);
    BrowserController native_controls_controller;
    ControllerAction native_controls_action;
    ControllerTextInputInfo native_controls_text = {0};
    CHECK(controller_init(
              &native_controls_controller, &native_controls_navigation)
          && controller_focus_node(
              &native_controls_controller, native_check)
          && !controller_text_input_info(
              &native_controls_controller, &native_controls_text)
          && controller_activate(
              &native_controls_controller, &native_controls_action)
          && native_controls_action.type == CONTROLLER_ACTION_CONTROL);
    CHECK(document_control_checked(native_check)
          && !lxb_dom_element_has_attribute(
              lxb_dom_interface_element(native_check),
              (const lxb_char_t *) "checked", 7));
    CHECK(controller_focus_node(
              &native_controls_controller, native_slider)
          && !controller_text_input_info(
              &native_controls_controller, &native_controls_text)
          && controller_activate(
              &native_controls_controller, &native_controls_action));
    size_t native_value_length = 0;
    const char *native_value =
        document_control_value(native_slider, &native_value_length);
    CHECK(native_value != NULL && native_value_length == 2
          && memcmp(native_value, "16", 2) == 0);
    CHECK(controller_focus_node(
              &native_controls_controller, native_choice)
          && controller_activate(
              &native_controls_controller, &native_controls_action));
    ScriptResult native_controls_result = {0};
    CHECK(script_runtime_evaluate_diagnostic(
              native_controls_navigation.page.runtime,
              "globalThis.pocSummary=document.getElementById('choice').value",
              "<native-select-value>", &native_controls_result)
          && strcmp(native_controls_result.summary, "b") == 0);
    bool native_send_focused = controller_focus_node(
        &native_controls_controller, native_send);
    bool native_send_editable = controller_text_input_info(
        &native_controls_controller, &native_controls_text);
    bool native_send_activated = native_send_focused
        && controller_activate(
            &native_controls_controller, &native_controls_action);
    if (!native_send_focused || native_send_editable
        || !native_send_activated
        || native_controls_action.type != CONTROLLER_ACTION_FORM_SUBMIT
        || strcmp(native_controls_action.body,
                  "check=on&slider=16&count=1&choice=b&send=SEND") != 0) {
        fprintf(
            stderr,
            "native submit focus=%d editable=%d activate=%d type=%d body=%s\n",
            native_send_focused, native_send_editable,
            native_send_activated, (int) native_controls_action.type,
            native_controls_action.body);
    }
    CHECK(native_send_focused && !native_send_editable
          && native_send_activated
          && native_controls_action.type == CONTROLLER_ACTION_FORM_SUBMIT
          && strcmp(native_controls_action.body,
                    "check=on&slider=16&count=1&choice=b&send=SEND") == 0);
    CHECK(controller_focus_node(
              &native_controls_controller, native_reset)
          && controller_activate(
              &native_controls_controller, &native_controls_action)
          && native_controls_action.type == CONTROLLER_ACTION_CONTROL);
    native_value = document_control_text(
        native_slider, &native_value_length);
    if (native_value == NULL || native_value_length != 2
        || memcmp(native_value, "14", 2) != 0
        || document_control_checked(native_check)) {
        fprintf(
            stderr, "native reset value=%.*s length=%zu checked=%d\n",
            (int) native_value_length,
            native_value == NULL ? "" : native_value,
            native_value_length,
            document_control_checked(native_check));
    }
    CHECK(native_value != NULL && native_value_length == 2
          && memcmp(native_value, "14", 2) == 0
          && !document_control_checked(native_check));
    navigation_destroy(&native_controls_navigation);
    CHECK(budget.current == 0);

    puts("test: parser blocking, defer, module, and DOMContentLoaded order");
    static const char ordered_scripts_page[] =
        "<!doctype html><title>Order</title><link rel=stylesheet href=/theme.css integrity='sha256-JYeLaMI2g2JUyAMRFmomzPdWGigJn1ucaCO79KhxyU8='><body><p id=probe>ORDER</p>"
        "<script>globalThis.order=['blocking-1'];globalThis.computedOk=getComputedStyle(document.getElementById('probe')).display==='grid';</script>"
        "<script type=module>globalThis.order.push('module');</script>"
        "<script>order.push('blocking-2');const dynamic=document.createElement('script');dynamic.textContent=\"order.push('dynamic')\";document.head.appendChild(dynamic);const dynamicExternal=document.createElement('script');dynamicExternal.id='integrity-probe';dynamicExternal.src='/dynamic.js';dynamicExternal.integrity='sha256-je76BYeNXYod08OvLmLDwnDbjXxJIeo2AGjkf/ksgfA=';dynamicExternal.addEventListener('load',()=>{order.push('dynamic-load');globalThis.pocSummary=order.join(',')+':'+computedOk});document.head.appendChild(dynamicExternal);const dynamicStyle=document.createElement('style');dynamicStyle.textContent='#probe{color:#123456}';document.head.appendChild(dynamicStyle);const dynamicLink=document.createElement('link');dynamicLink.rel='stylesheet';dynamicLink.href='/dynamic.css';dynamicLink.integrity='sha256-W127z64XoV2/VrojvPV5g6AvZ+0tpirAWF2hhaS65ac=';dynamicLink.addEventListener('load',()=>{order.push('dynamic-style-load');globalThis.pocSummary=order.join(',')+':'+computedOk});document.head.appendChild(dynamicLink);const delayedFrame=document.createElement('iframe');setTimeout(()=>document.body.appendChild(delayedFrame),0);document.addEventListener('DOMContentLoaded',()=>globalThis.pocSummary=order.join(',')+':'+computedOk);</script>"
        "</body>";
    static const unsigned char ordered_css[] = "#probe{display:grid}";
    static const unsigned char ordered_dynamic_css[] =
        "#probe{font-weight:700}";
    static const unsigned char ordered_dynamic_script[] =
        "const selfTiming=performance.getEntriesByName("
        "'https://order.test/dynamic.js','resource')[0];"
        "order.push(selfTiming&&Object.prototype.toString.call(selfTiming)==="
        "'[object PerformanceResourceTiming]'&&Object.keys(selfTiming).length===0"
        "&&selfTiming.initiatorType==='script'&&selfTiming.decodedBodySize>0"
        "?'dynamic-external':'dynamic-timing-missing')";
    static BrowserSession ordered_browser_session;
    CHECK(browser_session_init(&ordered_browser_session, &budget,
                               128 * 1024)
          && test_cache_put_stylesheet(
              &ordered_browser_session, "https://order.test/theme.css",
              ordered_css, sizeof(ordered_css) - 1, "ordered-v1")
          && test_cache_put_stylesheet(
              &ordered_browser_session, "https://order.test/dynamic.css",
              ordered_dynamic_css, sizeof(ordered_dynamic_css) - 1,
              "ordered-dynamic-v1")
          && test_cache_put_classic_script(
              &ordered_browser_session, "https://order.test/",
              "https://order.test/dynamic.js", ordered_dynamic_script,
              sizeof(ordered_dynamic_script) - 1));
    static NavigationSession ordered_navigation;
    CHECK(navigation_init(&ordered_navigation, &budget, 4));
    navigation_attach_browser_session(&ordered_navigation,
                                      &ordered_browser_session);
    navigation_enable_scripts(&ordered_navigation, 4 * MIB, 1000);
    navigation_enable_document_scripts(&ordered_navigation, 8, 64 * 1024,
                                       32 * 1024, 1000);
    navigation_enable_external_resources(
        &ordered_navigation, 2, 64 * 1024, 32 * 1024,
        2, 64 * 1024, 32 * 1024, 128 * 1024, 1000);
    uint64_t ordered_generation = navigation_begin(&ordered_navigation);
    bool ordered_committed = navigation_commit_html(
        &ordered_navigation, ordered_generation,
        "https://order.test/", ordered_scripts_page,
        strlen(ordered_scripts_page), 480, NULL, NULL, true);
    CHECK(ordered_committed
          && ordered_navigation.script_discovered == 5
          && ordered_navigation.script_parser_blocking == 2
          && ordered_navigation.script_deferred == 1
          && ordered_navigation.script_asynchronous == 0
          && ordered_navigation.script_modules == 1
          && ordered_navigation.page.script_result.scripts_evaluated == 4
          && ordered_navigation.page.script_result.dynamic_scripts_queued == 1
          && ordered_navigation.page.script_result.dynamic_scripts_started == 0
          && ordered_navigation.page.script_result.dynamic_scripts_completed == 0
          && ordered_navigation.page.script_result.pending_tasks == 2
          && ordered_navigation.page.script_result.dom_content_loaded_dispatched
          && ordered_navigation.page.external_stylesheets.loaded == 2
          && ordered_navigation.page.external_stylesheets.cache_hits == 2
          && ordered_navigation.page.external_stylesheets.retained_body_hits
                 == 0
          && ordered_browser_session.cache_hits == 2
          && strcmp(ordered_navigation.page.script_result.summary,
                    "blocking-1,blocking-2,dynamic,module,"
                    "dynamic-style-load:true") == 0);
    lxb_dom_node_t *ordered_probe = find_id(
        lxb_dom_interface_node(ordered_navigation.page.document.html),
        "probe");
    ComputedStyle ordered_probe_style = style_for_node(
        &ordered_navigation.page.stylesheet, ordered_probe, NULL);
    CHECK(ordered_probe != NULL && ordered_probe_style.color == 0x123456);
    CHECK(ordered_navigation.frames_discovered == 0
          && navigation_advance_runtime(&ordered_navigation, 1, 4)
          && ordered_navigation.page.script_result.dynamic_scripts_started == 1
          && ordered_navigation.page.script_result.dynamic_scripts_completed == 1
          && ordered_navigation.page.script_result.dynamic_scripts_cache_hits == 1
          && ordered_navigation.page.script_result.pending_tasks == 0
          && ordered_navigation.page.script_result.runtime_ticks == 1
          && ordered_navigation.page.script_result.timer_callbacks_run == 1
          && ordered_browser_session.cache_hits == 3
          && strcmp(ordered_navigation.page.script_result.summary,
                    "blocking-1,blocking-2,dynamic,module,"
                    "dynamic-style-load,dynamic-external,dynamic-load:true")
                 == 0
          /* A missing-src iframe is the local about:blank document, not a
             failed network frame. */
          && ordered_navigation.frames_discovered == 0
          && ordered_navigation.frames_failed == 0
          && ordered_navigation.page.frame_count == 0);
    lxb_dom_node_t *integrity_probe = find_id(
        lxb_dom_interface_node(ordered_navigation.page.document.html),
        "integrity-probe");
    static const char invalid_integrity[] =
        "sha256-AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA=";
    CHECK(integrity_probe != NULL
          && lxb_dom_element_set_attribute(
                 lxb_dom_interface_element(integrity_probe),
                 (const lxb_char_t *) "integrity", 9,
                 (const lxb_char_t *) invalid_integrity,
                 sizeof(invalid_integrity) - 1) != NULL
          && !navigation_evaluate_external_script(
                 &ordered_navigation, integrity_probe,
                 "globalThis.sriPoison=true", 25,
                 "https://order.test/integrity-probe.js")
          && script_runtime_evaluate_diagnostic(
                 ordered_navigation.page.runtime,
                 "globalThis.pocSummary=typeof sriPoison",
                 "https://order.test/integrity-result.js",
                 &ordered_navigation.page.script_result)
          && strcmp(ordered_navigation.page.script_result.summary,
                    "undefined") == 0);
    navigation_destroy(&ordered_navigation);
    browser_session_destroy(&ordered_browser_session);
    CHECK(budget.current == 0);

    puts("test: fetching iframe does not block ready sibling messages");
    static const char frame_fairness_page[] =
        "<!doctype html><body><iframe id='pending' src='/pending.html'>"
        "</iframe><iframe id='ready' src='/ready.html'></iframe></body>";
    static const char frame_fairness_child[] =
        "<!doctype html><body>ready child</body>";
    static BrowserSession frame_fairness_session;
    static NavigationSession frame_fairness_navigation;
    CHECK(browser_session_init(
              &frame_fairness_session, &budget, 64 * 1024)
          && navigation_init(&frame_fairness_navigation, &budget, 2));
    navigation_attach_browser_session(
        &frame_fairness_navigation, &frame_fairness_session);
    navigation_enable_scripts(&frame_fairness_navigation, 4 * MIB, 1000);
    navigation_enable_document_scripts(
        &frame_fairness_navigation, 4, 64 * 1024, 64 * 1024, 1000);
    uint64_t frame_fairness_generation =
        navigation_begin(&frame_fairness_navigation);
    CHECK(navigation_commit_html(
        &frame_fairness_navigation, frame_fairness_generation,
        "https://frame-fairness.test/", frame_fairness_page,
        strlen(frame_fairness_page), 480, NULL, NULL, true));
    for (size_t tick = 0;
         tick < 8 && frame_fairness_navigation.frames_failed < 2; tick++) {
        CHECK(navigation_advance_runtime(
            &frame_fairness_navigation, 1, 8));
    }
    CHECK(frame_fairness_navigation.page.frame_count == 2
          && frame_fairness_navigation.frames_failed == 2);
    FetchScheduler *frame_fairness_scheduler =
        frame_fairness_navigation.page.resource_scheduler;
    frame_fairness_navigation.page.resource_scheduler = NULL;
    NavigationFrame *pending_frame =
        frame_fairness_navigation.page.frames[0];
    NavigationFrame *ready_frame =
        frame_fairness_navigation.page.frames[1];
    CHECK(test_frame_rebind(pending_frame, frame_fairness_navigation.page.runtime));
    pending_frame->loaded = false;
    pending_frame->fetch_pending = true;
    pending_frame->fetch_request_id = UINT64_C(99);
    CHECK(test_frame_rebind(ready_frame, frame_fairness_navigation.page.runtime));
    CHECK(document_parse(
              &ready_frame->document, &budget, frame_fairness_child,
              sizeof(frame_fairness_child) - 1, 16));
    ready_frame->runtime = script_runtime_create_deferred(
        &ready_frame->document, &budget, 3 * MIB, 1000,
        "https://frame-fairness.test/ready.html", NULL,
        &ready_frame->script_result);
    ready_frame->loaded = true;
    CHECK(ready_frame->runtime != NULL
          && navigation_test_configure_frame_messaging(
              &frame_fairness_navigation, ready_frame)
          && script_runtime_evaluate_diagnostic(
              frame_fairness_navigation.page.runtime,
              "globalThis.pocSummary='waiting';addEventListener('message',"
              "event=>{if(event.data.ready)pocSummary='READY-DELIVERED'})",
              "https://frame-fairness.test/listener.js",
              &frame_fairness_navigation.page.script_result));
    static const char pending_message_json[] = "{\"pending\":true}";
    static const char ready_message_json[] = "{\"ready\":true}";
    static const char wildcard_origin[] = "*";
    NavigationMessage *pending_message =
        &frame_fairness_navigation.page.messages[0];
    NavigationMessage *ready_message =
        &frame_fairness_navigation.page.messages[1];
    pending_message->json = budget_malloc_category(
        &budget, BUDGET_CATEGORY_NAVIGATION,
        sizeof(pending_message_json));
    pending_message->target_origin = budget_malloc_category(
        &budget, BUDGET_CATEGORY_NAVIGATION, sizeof(wildcard_origin));
    ready_message->json = budget_malloc_category(
        &budget, BUDGET_CATEGORY_NAVIGATION, sizeof(ready_message_json));
    ready_message->target_origin = budget_malloc_category(
        &budget, BUDGET_CATEGORY_NAVIGATION, sizeof(wildcard_origin));
    CHECK(pending_message->json != NULL
          && pending_message->target_origin != NULL
          && ready_message->json != NULL
          && ready_message->target_origin != NULL);
    memcpy(pending_message->json, pending_message_json,
           sizeof(pending_message_json));
    memcpy(pending_message->target_origin, wildcard_origin,
           sizeof(wildcard_origin));
    pending_message->source = frame_fairness_navigation.page.runtime;
    pending_message->target_frame_handle = pending_frame->parent_handle;
    pending_message->target_generation =
        pending_frame->lifecycle_generation;
    snprintf(pending_message->source_origin,
             sizeof(pending_message->source_origin),
             "https://frame-fairness.test");
    pending_message->sequence = 1;
    memcpy(ready_message->json, ready_message_json,
           sizeof(ready_message_json));
    memcpy(ready_message->target_origin, wildcard_origin,
           sizeof(wildcard_origin));
    ready_message->source = ready_frame->runtime;
    ready_message->source_frame_handle = ready_frame->parent_handle;
    ready_message->source_generation = ready_frame->lifecycle_generation;
    ready_message->target_frame_handle = -1;
    snprintf(ready_message->source_origin,
             sizeof(ready_message->source_origin),
             "https://frame-fairness.test");
    ready_message->sequence = 2;
    frame_fairness_navigation.page.message_count = 2;
    size_t fairness_delivered_before =
        frame_fairness_navigation.frame_messages_delivered;
    CHECK(navigation_advance_runtime(
              &frame_fairness_navigation, 0, 8)
          && frame_fairness_navigation.page.message_count == 1
          && frame_fairness_navigation.frame_messages_deferred >= 1
          && frame_fairness_navigation.frame_messages_delivered
                 == fairness_delivered_before + 1
          && strcmp(frame_fairness_navigation.page.script_result.summary,
                    "READY-DELIVERED") == 0);
    pending_frame->fetch_pending = false;
    CHECK(navigation_advance_runtime(
              &frame_fairness_navigation, 0, 8)
          && frame_fairness_navigation.page.message_count == 0);
    frame_fairness_navigation.page.resource_scheduler =
        frame_fairness_scheduler;
    navigation_destroy(&frame_fairness_navigation);
    browser_session_destroy(&frame_fairness_session);
    CHECK(budget.current == 0);

    puts("test: detached iframe retires runtime, fetch, and messages");
    static const char owned_frame_page[] =
        "<!doctype html><body><iframe id='owned' src='/child.html'>"
        "</iframe></body>";
    static const char owned_child_page[] =
        "<!doctype html><body><input id='frame-check' type='checkbox'>"
        "<div id='frame-pointer' style='position:absolute;left:100px;top:50px;"
        "width:80px;height:30px'>"
        "<span id='frame-pointer-ink'>POINTER</span></div>"
        "<script>globalThis.pocSummary='child-ready';"
        "document.getElementById('frame-check').addEventListener('click',"
        "()=>globalThis.pocSummary='frame-clicked');"
        "document.getElementById('frame-pointer').addEventListener('click',"
        "()=>globalThis.pocSummary='frame-pointer-clicked')</script></body>";
    static BrowserSession frame_owner_session;
    static NavigationSession frame_owner_navigation;
    CHECK(browser_session_init(&frame_owner_session, &budget, 64 * 1024)
          && navigation_init(&frame_owner_navigation, &budget, 2));
    navigation_attach_browser_session(&frame_owner_navigation,
                                      &frame_owner_session);
    navigation_enable_scripts(&frame_owner_navigation, 4 * MIB, 1000);
    navigation_enable_document_scripts(&frame_owner_navigation, 4,
                                       64 * 1024, 64 * 1024, 1000);
    uint64_t frame_owner_generation =
        navigation_begin(&frame_owner_navigation);
    CHECK(navigation_commit_html(
        &frame_owner_navigation, frame_owner_generation,
        "https://frame-owner.test/", owned_frame_page,
        strlen(owned_frame_page), 480, NULL, NULL, true));
    for (size_t tick = 0;
         tick < 8 && frame_owner_navigation.frames_loaded == 0; tick++) {
        CHECK(navigation_advance_runtime(&frame_owner_navigation, 1, 8));
    }
    /* The unit fetch backend deliberately has no network response path for
       frames. Install a real child realm in the discovered ownership slot so
       this test stays hermetic while exercising navigation's teardown seam. */
    CHECK(frame_owner_navigation.frames_discovered == 1
          && frame_owner_navigation.frames_failed == 1
          && frame_owner_navigation.page.frame_count == 1);
    NavigationFrame *owned_frame = frame_owner_navigation.page.frames[0];
    size_t early_message_drops =
        frame_owner_navigation.frame_messages_dropped;
    CHECK(owned_frame->runtime == NULL && !owned_frame->loaded
          && !owned_frame->retired && !owned_frame->fetch_pending
          && script_runtime_evaluate_diagnostic(
              frame_owner_navigation.page.runtime,
              "document.getElementById('owned').contentWindow.postMessage("
              "{early:true},'*')",
              "https://frame-owner.test/early-message-send.js",
              &frame_owner_navigation.page.script_result)
          && frame_owner_navigation.page.message_count == 1u);
    FetchScheduler *early_scheduler =
        frame_owner_navigation.page.resource_scheduler;
    frame_owner_navigation.page.resource_scheduler = NULL;
    CHECK(navigation_advance_runtime(&frame_owner_navigation, 0, 4)
          && frame_owner_navigation.page.message_count == 0u
          && frame_owner_navigation.frame_messages_dropped
                 == early_message_drops + 1u);
    /* Reuse the bounded slot as a successful child. A failed child must not
       poison delivery for a later unrelated browsing context. */
    early_message_drops = frame_owner_navigation.frame_messages_dropped;
    CHECK(script_runtime_set_frame_window_state(
              frame_owner_navigation.page.runtime,
              owned_frame->parent_handle, true, true, false,
              "https://frame-owner.test/child.html",
              true,
              &frame_owner_navigation.page.script_result));
    CHECK(document_parse(&owned_frame->document, &budget,
                         owned_child_page, sizeof(owned_child_page) - 1, 16));
    owned_frame->runtime = script_runtime_create_deferred(
        &owned_frame->document, &budget, 4 * MIB, 1000,
        "https://frame-owner.test/child.html", NULL,
        &owned_frame->script_result);
    CHECK(owned_frame->runtime != NULL
          && navigation_test_install_frame_capability_trace(owned_frame));
    size_t frame_trace_errors_before =
        owned_frame->script_result.uncaught_callback_errors;
    CHECK(script_runtime_evaluate_diagnostic(
              owned_frame->runtime,
              "(()=>{const entries=performance.getEntries(),origin="
              "performance.timeOrigin,now=performance.now();pocSummary="
              "'FRAME-TRACE-PENDING';setTimeout(()=>{pocSummary="
              "Array.isArray(entries)&&Number.isFinite(origin)&&"
              "Number.isFinite(now)&&performance.getEntries().length==="
              "entries.length?'FRAME-TRACE-OK':'FRAME-TRACE-BAD'},0)})()",
              "https://frame-owner.test/trace-receiver.js",
              &owned_frame->script_result)
          && script_runtime_advance(
              owned_frame->runtime, 1, 8, &owned_frame->script_result)
          && owned_frame->script_result.uncaught_callback_errors
                 == frame_trace_errors_before
          && strcmp(owned_frame->script_result.summary,
                    "FRAME-TRACE-OK") == 0
          && navigation_test_configure_frame_messaging(
              &frame_owner_navigation, owned_frame));
    CHECK(script_runtime_evaluate_diagnostic(
              owned_frame->runtime,
              "addEventListener('message',event=>{if(event.data.early)"
              "globalThis.pocSummary='early-message-delivered'})",
              "https://frame-owner.test/early-message.js",
              &owned_frame->script_result)
          && script_runtime_evaluate_diagnostic(
              frame_owner_navigation.page.runtime,
              "document.getElementById('owned').contentWindow.postMessage("
              "{early:true},'*')",
              "https://frame-owner.test/replacement-message-send.js",
              &frame_owner_navigation.page.script_result)
          && frame_owner_navigation.page.message_count == 1u);
    owned_frame->loaded = true;
    frame_owner_navigation.page.resource_scheduler = NULL;
    CHECK(navigation_advance_runtime(&frame_owner_navigation, 0, 4)
          && frame_owner_navigation.page.message_count == 0u
          && frame_owner_navigation.frame_messages_dropped
                 == early_message_drops
          && strcmp(owned_frame->script_result.summary,
                    "early-message-delivered") == 0);
    puts("test: frame postMessage preserves bounded structured clone values");
    CHECK(script_runtime_evaluate_diagnostic(
              owned_frame->runtime,
              "addEventListener('message',event=>{const d=event.data;"
              "if(d.event!=='clone-probe')return;const okay="
              "Object.prototype.hasOwnProperty.call(d,'missing')&&"
              "d.missing===undefined&&Number.isNaN(d.nan)&&"
              "Object.is(d.negativeZero,-0)&&d.self===d&&d.first===d.second&&"
              "d.first.value===7&&d.bytes instanceof Uint16Array&&"
              "d.bytes[0]===513&&d.map instanceof Map&&d.map.get(d.first)==="
              "d.bytes&&d.set instanceof Set&&d.set.has(d.first)&&"
              "d.when instanceof Date&&d.when.getTime()===42&&"
              "d.pattern instanceof RegExp&&d.pattern.source==='a+b'&&"
              "d.pattern.flags==='gi'&&d.custom.value===17&&"
              "Object.getPrototypeOf(d.custom)===Object.prototype;"
              "globalThis.pocSummary=okay?"
              "'FRAME-CLONE-OK':'FRAME-CLONE-BAD'})",
              "https://frame-owner.test/clone-listener.js",
              &owned_frame->script_result)
          && script_runtime_evaluate_diagnostic(
              frame_owner_navigation.page.runtime,
              "const shared={value:7},bytes=new Uint16Array([513]);"
              "const payload={event:'clone-probe',missing:undefined,nan:NaN,"
              "negativeZero:-0,first:shared,second:shared,bytes,"
              "map:new Map([[shared,bytes]]),set:new Set([shared]),"
              "when:new Date(42),pattern:/a+b/gi,"
              "custom:new (class FramePayload{constructor(){this.value=17}})};"
              "payload.self=payload;"
              "document.getElementById('owned').contentWindow.postMessage("
              "payload,'*');shared.value=9;bytes[0]=7",
              "https://frame-owner.test/clone-send.js",
              &frame_owner_navigation.page.script_result)
          && frame_owner_navigation.page.message_count == 1u
          && navigation_advance_runtime(&frame_owner_navigation, 0, 4)
          && frame_owner_navigation.page.message_count == 0u
          && strcmp(owned_frame->script_result.summary,
                    "FRAME-CLONE-OK") == 0);
    bool frame_checkpoint_listener_ok = script_runtime_evaluate_diagnostic(
              owned_frame->runtime,
              "(()=>{const synthetic=[],target=new EventTarget;"
              "target.addEventListener('probe',()=>{synthetic.push('first');"
              "Promise.resolve().then(()=>synthetic.push('micro'))});"
              "target.addEventListener('probe',()=>synthetic.push('second'));"
              "target.dispatchEvent(new Event('probe'));synthetic.push('after');"
              "const sync=synthetic.join(',');let state;"
              "addEventListener('message',event=>{if(event.data.event!=="
              "'checkpoint-probe')return;let chain=Promise.resolve();"
              "for(let i=0;i<70;i++)chain=chain.then(()=>{});"
              "chain.then(()=>state='ready')});"
              "addEventListener('message',event=>{if(event.data.event!=="
              "'checkpoint-probe')return;globalThis.pocSummary="
              "state==='ready'&&sync==='first,second,after'&&"
              "synthetic.join(',')==='first,second,after,micro'?"
              "'FRAME-CHECKPOINT-OK':'FRAME-CHECKPOINT-BAD'})})()",
              "https://frame-owner.test/checkpoint-listener.js",
              &owned_frame->script_result);
    if (!frame_checkpoint_listener_ok) {
        fprintf(stderr, "frame checkpoint listener error=%s summary=%s\n",
                owned_frame->script_result.error,
                owned_frame->script_result.summary);
    }
    CHECK(frame_checkpoint_listener_ok);
    bool frame_checkpoint_send_ok = script_runtime_evaluate_diagnostic(
        frame_owner_navigation.page.runtime,
        "document.getElementById('owned').contentWindow.postMessage("
        "{event:'checkpoint-probe'},'*')",
        "https://frame-owner.test/checkpoint-send.js",
        &frame_owner_navigation.page.script_result);
    size_t frame_checkpoint_queued =
        frame_owner_navigation.page.message_count;
    bool frame_checkpoint_advance_ok =
        navigation_advance_runtime(&frame_owner_navigation, 0, 4);
    bool frame_checkpoint_resume_ok = frame_checkpoint_advance_ok
        && navigation_advance_runtime(&frame_owner_navigation, 0, 4);
    if (!frame_checkpoint_send_ok || frame_checkpoint_queued != 1u
        || !frame_checkpoint_resume_ok
        || frame_owner_navigation.page.message_count != 0u
        || strcmp(owned_frame->script_result.summary,
                  "FRAME-CHECKPOINT-OK") != 0) {
        fprintf(stderr,
                "frame checkpoint send=%d queued=%zu advance=%d resume=%d "
                "remaining=%zu "
                "error=%s summary=%s\n",
                frame_checkpoint_send_ok, frame_checkpoint_queued,
                frame_checkpoint_advance_ok,
                frame_checkpoint_resume_ok,
                frame_owner_navigation.page.message_count,
                owned_frame->script_result.error,
                owned_frame->script_result.summary);
    }
    CHECK(frame_checkpoint_send_ok && frame_checkpoint_queued == 1u
          && frame_checkpoint_resume_ok
          && frame_owner_navigation.page.message_count == 0u
          && strcmp(owned_frame->script_result.summary,
                    "FRAME-CHECKPOINT-OK") == 0);
    puts("test: frame messages wait for the prior task checkpoint");
    CHECK(script_runtime_evaluate_diagnostic(
              frame_owner_navigation.page.runtime,
              "addEventListener('message',event=>{if(event.data.event==="
              "'checkpoint-sibling')pocSummary='CHECKPOINT-SIBLING'})",
              "https://frame-owner.test/checkpoint-sibling.js",
              &frame_owner_navigation.page.script_result)
          && script_runtime_evaluate_diagnostic(
              owned_frame->runtime,
              "(()=>{let checkpoint=false,dispatchDone=false,second=false,ordered=false,"
              "workerStarted=false,worker=null,url='';const report=()=>{"
              "if(checkpoint&&dispatchDone&&second&&workerStarted)pocSummary="
              "'FRAME-TASK-ORDER:'+ordered+':'+workerStarted};"
              "addEventListener('message',event=>{if(event.data.event==="
              "'checkpoint-first'){parent.postMessage({event:"
              "'checkpoint-sibling'},'*');url=URL.createObjectURL(new Blob(["
              "\"postMessage('started')\"]));worker=new Worker(url);"
              "worker.onmessage=()=>{workerStarted=true;worker.terminate();"
              "URL.revokeObjectURL(url);report()};let chain="
              "Promise.resolve();for(let i=0;i<100;i++)chain=chain.then(()=>{});"
              "chain.then(()=>{checkpoint=true;report()})}else if("
              "event.data.event==='checkpoint-second'){second=true;"
              "ordered=checkpoint&&dispatchDone;report()}});"
              "for(let i=0;i<90;i++)addEventListener('message',()=>{});"
              "addEventListener('message',event=>{if(event.data.event==="
              "'checkpoint-first'){dispatchDone=true;report()}});"
              "pocSummary='TASK-ORDER-READY'})()",
              "https://frame-owner.test/message-task-order.js",
              &owned_frame->script_result)
          && script_runtime_evaluate_diagnostic(
              frame_owner_navigation.page.runtime,
              "const child=document.getElementById('owned').contentWindow;"
              "child.postMessage({event:'checkpoint-first'},'*');"
              "child.postMessage({event:'checkpoint-second'},'*')",
              "https://frame-owner.test/message-task-order-send.js",
              &frame_owner_navigation.page.script_result));
    for (size_t task_order_turn = 0; task_order_turn < 8; task_order_turn++) {
        CHECK(navigation_advance_runtime(&frame_owner_navigation,
                                         (unsigned) task_order_turn, 4));
        if (strcmp(owned_frame->script_result.summary,
                   "FRAME-TASK-ORDER:true:true") == 0) break;
    }
    if (strcmp(owned_frame->script_result.summary,
               "FRAME-TASK-ORDER:true:true") != 0
        || strcmp(frame_owner_navigation.page.script_result.summary,
                  "CHECKPOINT-SIBLING") != 0) {
        fprintf(stderr,
                "frame task order child=%s parent=%s error=%s remaining=%zu\n",
                owned_frame->script_result.summary,
                frame_owner_navigation.page.script_result.summary,
                owned_frame->script_result.error,
                frame_owner_navigation.page.message_count);
    }
    CHECK(strcmp(owned_frame->script_result.summary,
                 "FRAME-TASK-ORDER:true:true") == 0
          && strcmp(frame_owner_navigation.page.script_result.summary,
                    "CHECKPOINT-SIBLING") == 0
          && frame_owner_navigation.page.message_count == 0u);
    puts("test: frame postMessage clones private CryptoKeys in both directions");
    const size_t drops_before_wrong_origin =
        frame_owner_navigation.frame_messages_dropped;
    CHECK(script_runtime_evaluate_diagnostic(
              owned_frame->runtime,
              "(()=>{let count=0;addEventListener('message',async e=>{"
              "if(e.data.event!=='key-probe')return;count++;try{"
              "const k=e.data.first,s=crypto.subtle,valid=count===1&&!e.data.wrong"
              "&&e.source===parent&&e.origin==='https://frame-owner.test'"
              "&&k===e.data.again&&k instanceof CryptoKey&&!k.extractable"
              "&&k.algorithm.hash.name==='SHA-256'&&k.usages.join()==='sign'"
              "&&typeof globalThis.__tilefinchReceiveKeyMessage==='undefined';"
              "const sig=String(new Uint8Array(await s.sign('HMAC',k,"
              "new Uint8Array([9])))),exported=await s.exportKey('raw',k)"
              ".then(()=>'exported',e=>e.name);"
              "parent.postMessage({event:'key-reply',valid,sig,exported,key:k},"
              "'https://frame-owner.test')}catch(e){pocSummary=e.name+':'+e.message}"
              "});pocSummary='KEY-LISTENER-READY'})()",
              "https://frame-owner.test/key-message-listener.js",
              &owned_frame->script_result)
          && script_runtime_evaluate_diagnostic(
              frame_owner_navigation.page.runtime,
              "(async()=>{const target=document.getElementById('owned').contentWindow,"
              "s=crypto.subtle,key=await s.importKey('raw',new Uint8Array([1,2,3]),"
              "{name:'HMAC',hash:'SHA-256'},false,['sign']),"
              "want=String(new Uint8Array(await s.sign('HMAC',key,new Uint8Array([9]))));"
              "addEventListener('message',async e=>{if(e.data.event!=='key-reply')return;"
              "try{const d=e.data,k=d.key,sig=String(new Uint8Array("
              "await s.sign('HMAC',k,new Uint8Array([9]))));pocSummary="
              "d.valid&&d.sig===want&&sig===want&&d.exported==='InvalidAccessError'"
              "&&k instanceof CryptoKey&&k!==key&&!k.extractable"
              "&&k.usages.join()==='sign'&&e.source===target"
              "&&typeof globalThis.__tilefinchPostKeyMessage==='undefined'"
              "?'FRAME-KEY-OK':'FRAME-KEY-BAD'}"
              "catch(error){pocSummary=error.name+':'+error.message}});"
              "key.algorithm.hash.name='SHA-1';key.usages[0]='verify';"
              "const payload={event:'key-probe',first:key,again:key};"
              "target.postMessage({...payload,wrong:true},'https://wrong-origin.test');"
              "target.postMessage(payload,'*')})()"
              ".catch(e=>pocSummary=e.name+':'+e.message)",
              "https://frame-owner.test/key-message-send.js",
              &frame_owner_navigation.page.script_result));
    for (size_t turn = 0; turn < 32u; turn++) {
        CHECK(navigation_advance_runtime(&frame_owner_navigation, 0, 8));
        if (strcmp(frame_owner_navigation.page.script_result.summary,
                   "FRAME-KEY-OK") == 0) break;
    }
    if (strcmp(frame_owner_navigation.page.script_result.summary,
               "FRAME-KEY-OK") != 0)
        fprintf(stderr, "frame key: parent=%s child=%s error=%s\n",
                frame_owner_navigation.page.script_result.summary,
                owned_frame->script_result.summary, owned_frame->script_result.error);
    CHECK(strcmp(frame_owner_navigation.page.script_result.summary,
                 "FRAME-KEY-OK") == 0
          && frame_owner_navigation.frame_messages_dropped
                 == drops_before_wrong_origin + 1u);
    puts("test: frame message senders are not page globals");
    static const char hidden_sender_probe[] =
        "pocSummary=typeof __tilefinchPostMessage+':'"
        "+('__tilefinchPostMessage' in globalThis)";
    CHECK(script_runtime_evaluate_diagnostic(
              owned_frame->runtime, hidden_sender_probe,
              "https://frame-owner.test/hidden-sender.js",
              &owned_frame->script_result)
          && strcmp(owned_frame->script_result.summary,
                    "undefined:false") == 0
          && script_runtime_evaluate_diagnostic(
              frame_owner_navigation.page.runtime, hidden_sender_probe,
              "https://frame-owner.test/hidden-sender.js",
              &frame_owner_navigation.page.script_result)
          && strcmp(frame_owner_navigation.page.script_result.summary,
                    "undefined:false") == 0);
    puts("test: browser timer, crypto and ancestor helpers are not page globals");
    /* No name of them, nor the names that carry dom.js's private share,
       can be read, listed or called in the frame, or in its parent before
       and after the lazy modules that take the share load there (motion.js
       through AnimationEvent, Worker, SubtleCrypto). A page that could
       reserve tasks or cancel timers would stall the browser's
       clocks; one that could stop a crypto scope or call an ancestor
       sender would end or forge browser work. The frame still posts to
       its parent through parent.postMessage. */
#define HIDDEN_INTERNALS_PROBE                                              \
    "pocSummary=['StopCryptoScope','PostParentMessage','PostTopMessage',"   \
    "'ScheduleReservedTask','ScheduleReservedFrame','CancelTimer',"         \
    "'DomShared','TakeDomShared']"                                          \
    ".map(n=>'__tilefinch'+n).filter(n=>(0,eval)('typeof '+n)!=="          \
    "'undefined'||n in globalThis||Object.getOwnPropertyNames(globalThis)"  \
    ".includes(n)).join()||'hidden'"
    const size_t hidden_messages_before =
        frame_owner_navigation.page.message_count;
    bool hidden_in_frame = script_runtime_evaluate_diagnostic(
              owned_frame->runtime, HIDDEN_INTERNALS_PROBE,
              "https://frame-owner.test/hidden-internals.js",
              &owned_frame->script_result)
          && strcmp(owned_frame->script_result.summary, "hidden") == 0;
    bool hidden_in_parent = script_runtime_evaluate_diagnostic(
              frame_owner_navigation.page.runtime, HIDDEN_INTERNALS_PROBE,
              "https://frame-owner.test/hidden-internals.js",
              &frame_owner_navigation.page.script_result)
          && strcmp(frame_owner_navigation.page.script_result.summary,
                    "hidden") == 0
          && script_runtime_evaluate_diagnostic(
              frame_owner_navigation.page.runtime,
              "void AnimationEvent;void Worker;void crypto.subtle.sign;"
              HIDDEN_INTERNALS_PROBE,
              "https://frame-owner.test/hidden-internals.js",
              &frame_owner_navigation.page.script_result)
          && strcmp(frame_owner_navigation.page.script_result.summary,
                    "hidden") == 0;
#undef HIDDEN_INTERNALS_PROBE
    if (!hidden_in_frame || !hidden_in_parent)
        fprintf(stderr, "hidden internals: frame=%s %s parent=%s %s\n",
                owned_frame->script_result.summary,
                owned_frame->script_result.error,
                frame_owner_navigation.page.script_result.summary,
                frame_owner_navigation.page.script_result.error);
    CHECK(hidden_in_frame && hidden_in_parent
          && script_runtime_evaluate_diagnostic(
              owned_frame->runtime,
              "parent.postMessage({event:'hidden-internals'},'*')",
              "https://frame-owner.test/hidden-internals-post.js",
              &owned_frame->script_result)
          && frame_owner_navigation.page.message_count
                 == hidden_messages_before + 1u);
    for (size_t turn = 0; turn < 8u
             && frame_owner_navigation.page.message_count != 0u; turn++) {
        CHECK(navigation_advance_runtime(&frame_owner_navigation, 0, 8));
    }
    puts("test: a frame message that fails to deserialize is dropped");
    /* Bytes no page encoder produces, as a frame with the native sender
       could once queue them: an unknown node type, a key node without key
       bytes, a keyed message whose graph is malformed, and text that is
       not JSON. Each reaches the parent as a messageerror event; the
       parent's document and the frame stay live, and the next message is
       delivered as usual. */
    static const char clone_bad_node[] =
        "{\"tilefinchClone\":\"tilefinch-clone-v1\",\"root\":[\"r\",0],"
        "\"nodes\":[{\"t\":\"zz\"}]}";
    static const char clone_bare_key[] =
        "{\"tilefinchClone\":\"tilefinch-clone-v1\",\"root\":[\"r\",0],"
        "\"nodes\":[{\"t\":\"k\",\"o\":0}]}";
    static const uint8_t stray_key_byte[] = {0};
    const size_t malformed_failed_before = frame_owner_navigation.frames_failed;
    CHECK(script_runtime_evaluate_diagnostic(
              frame_owner_navigation.page.runtime,
              "(()=>{const frame=document.getElementById('owned').contentWindow;"
              "let errors=0,good=true;addEventListener('messageerror',e=>{"
              "errors++;good=good&&e.data===null&&e.source===frame"
              "&&e.origin==='https://frame-owner.test'});"
              "addEventListener('message',e=>{if(e.data&&e.data.event==="
              "'after-malformed')pocSummary='MALFORMED:'+errors+':'+good});"
              "pocSummary='MALFORMED-READY'})()",
              "https://frame-owner.test/malformed-listener.js",
              &frame_owner_navigation.page.script_result)
          && frame_owner_navigation.page.message_count == 0u
          && queue_raw_frame_message(
              &frame_owner_navigation, owned_frame->runtime,
              owned_frame->parent_handle, owned_frame->lifecycle_generation,
              0, 0, clone_bad_node, NULL, 0)
          && queue_raw_frame_message(
              &frame_owner_navigation, owned_frame->runtime,
              owned_frame->parent_handle, owned_frame->lifecycle_generation,
              0, 0, clone_bare_key, NULL, 0)
          && queue_raw_frame_message(
              &frame_owner_navigation, owned_frame->runtime,
              owned_frame->parent_handle, owned_frame->lifecycle_generation,
              0, frame_owner_navigation.page.instance_id, clone_bad_node,
              stray_key_byte, sizeof(stray_key_byte))
          && queue_raw_frame_message(
              &frame_owner_navigation, owned_frame->runtime,
              owned_frame->parent_handle, owned_frame->lifecycle_generation,
              0, 0, "{", NULL, 0)
          && script_runtime_evaluate_diagnostic(
              owned_frame->runtime,
              "parent.postMessage({event:'after-malformed'},'*')",
              "https://frame-owner.test/after-malformed.js",
              &owned_frame->script_result)
          && frame_owner_navigation.page.message_count == 5u);
    for (size_t turn = 0; turn < 8u
             && frame_owner_navigation.page.message_count != 0u; turn++) {
        CHECK(navigation_advance_runtime(&frame_owner_navigation, 0, 8));
    }
    if (strcmp(frame_owner_navigation.page.script_result.summary,
               "MALFORMED:4:true") != 0)
        fprintf(stderr, "malformed frame message: parent=%s error=%s\n",
                frame_owner_navigation.page.script_result.summary,
                frame_owner_navigation.page.script_result.error);
    CHECK(frame_owner_navigation.page.runtime != NULL
          && owned_frame->runtime != NULL && !owned_frame->retired
          && frame_owner_navigation.frames_failed == malformed_failed_before
          && frame_owner_navigation.page.message_count == 0u
          && strcmp(frame_owner_navigation.page.script_result.summary,
                    "MALFORMED:4:true") == 0);
    puts("test: a keyed frame message is dropped when its document changes");
    /* The owner's document generation moves on while a keyed message waits
       in the queue, as when the top-level document is replaced. Neither
       direction may deliver the key; once the generation is current again
       the same kind of message is delivered. */
    CHECK(script_runtime_evaluate_diagnostic(
              owned_frame->runtime,
              "addEventListener('message',e=>{if(e.data.event==='stale-key')"
              "pocSummary='STALE-KEY:'+(e.data.key instanceof CryptoKey)});"
              "pocSummary='STALE-KEY-READY'",
              "https://frame-owner.test/stale-key-listener.js",
              &owned_frame->script_result)
          && script_runtime_evaluate_diagnostic(
              frame_owner_navigation.page.runtime,
              "addEventListener('message',e=>{if(e.data.event==='stale-up')"
              "pocSummary='STALE-UP:'+(e.data.key instanceof CryptoKey)});"
              "pocSummary='STALE-UP-READY';(async()=>{const key=await "
              "crypto.subtle.importKey('raw',new Uint8Array([4,5,6]),"
              "{name:'HMAC',hash:'SHA-256'},false,['sign']);"
              "globalThis.__staleKey=key;document.getElementById('owned')"
              ".contentWindow.postMessage({event:'stale-key',key},'*')})()",
              "https://frame-owner.test/stale-key-send.js",
              &frame_owner_navigation.page.script_result)
          && script_runtime_evaluate_diagnostic(
              owned_frame->runtime,
              "(async()=>{const key=await crypto.subtle.importKey('raw',"
              "new Uint8Array([7,8]),{name:'HMAC',hash:'SHA-256'},false,"
              "['sign']);parent.postMessage({event:'stale-up',key},'*')})()",
              "https://frame-owner.test/stale-up-send.js",
              &owned_frame->script_result)
          && frame_owner_navigation.page.message_count == 2u
          && frame_owner_navigation.page.messages[0].key_length != 0u
          && frame_owner_navigation.page.messages[1].key_length != 0u);
    const size_t stale_drops_before =
        frame_owner_navigation.frame_messages_dropped;
    frame_owner_navigation.page.instance_id++;
    bool stale_advanced =
        navigation_advance_runtime(&frame_owner_navigation, 0, 8);
    frame_owner_navigation.page.instance_id--;
    CHECK(stale_advanced && frame_owner_navigation.page.message_count == 0u
          && frame_owner_navigation.frame_messages_dropped
                 == stale_drops_before + 2u
          && strcmp(owned_frame->script_result.summary,
                    "STALE-KEY-READY") == 0
          && strcmp(frame_owner_navigation.page.script_result.summary,
                    "STALE-UP-READY") == 0);
    CHECK(script_runtime_evaluate_diagnostic(
              frame_owner_navigation.page.runtime,
              "document.getElementById('owned').contentWindow.postMessage("
              "{event:'stale-key',key:__staleKey},'*')",
              "https://frame-owner.test/current-key-send.js",
              &frame_owner_navigation.page.script_result));
    /* Starting another request does not replace either document. */
    uint64_t abandoned = navigation_begin(&frame_owner_navigation);
    navigation_cancel(&frame_owner_navigation, abandoned);
    CHECK(navigation_advance_runtime(&frame_owner_navigation, 0, 8)
          && navigation_advance_runtime(&frame_owner_navigation, 0, 8)
          && strcmp(owned_frame->script_result.summary,
                    "STALE-KEY:true") == 0);
    puts("test: Window onmessage retains its listener-list position");
    CHECK(script_runtime_evaluate_diagnostic(
              owned_frame->runtime,
              "(()=>{let order=[],phase=0;const accept=event=>"
              "event.data.event==='handler-order';"
              "addEventListener('message',event=>{if(!accept(event))return;"
              "phase=event.data.phase;order.length=0;order.push('A');"
              "Promise.resolve().then("
              "()=>order.push('micro'))});"
              "onmessage=event=>{if(accept(event))order.push('B1')};"
              "addEventListener('message',event=>{if(!accept(event))return;"
              "order.push('C');if(phase!==3)pocSummary=order.join(',')});"
              "globalThis.__replaceWindowMessageHandler=()=>{onmessage="
              "event=>{if(accept(event))order.push('B2')}};"
              "globalThis.__readdWindowMessageHandler=()=>{onmessage=null;"
              "onmessage=event=>{if(!accept(event))return;order.push('B3');"
              "pocSummary=order.join(',')}};globalThis.__windowHandlerOrder="
              "order;pocSummary='HANDLER-READY'})()",
              "https://frame-owner.test/handler-order-listener.js",
              &owned_frame->script_result));
    CHECK(script_runtime_evaluate_diagnostic(
              frame_owner_navigation.page.runtime,
              "document.getElementById('owned').contentWindow.postMessage("
              "{event:'handler-order',phase:1},'*')",
              "https://frame-owner.test/handler-order-send-1.js",
              &frame_owner_navigation.page.script_result)
          && navigation_advance_runtime(&frame_owner_navigation, 0, 4)
          && navigation_advance_runtime(&frame_owner_navigation, 0, 4)
          && strcmp(owned_frame->script_result.summary,
                    "A,micro,B1,C") == 0
          && script_runtime_evaluate_diagnostic(
              owned_frame->runtime, "__replaceWindowMessageHandler()",
              "https://frame-owner.test/handler-order-replace.js",
              &owned_frame->script_result)
          && script_runtime_evaluate_diagnostic(
              frame_owner_navigation.page.runtime,
              "document.getElementById('owned').contentWindow.postMessage("
              "{event:'handler-order',phase:2},'*')",
              "https://frame-owner.test/handler-order-send-2.js",
              &frame_owner_navigation.page.script_result)
          && navigation_advance_runtime(&frame_owner_navigation, 0, 4)
          && navigation_advance_runtime(&frame_owner_navigation, 0, 4)
          && strcmp(owned_frame->script_result.summary,
                    "A,micro,B2,C") == 0
          && script_runtime_evaluate_diagnostic(
              owned_frame->runtime, "__readdWindowMessageHandler()",
              "https://frame-owner.test/handler-order-readd.js",
              &owned_frame->script_result)
          && script_runtime_evaluate_diagnostic(
              frame_owner_navigation.page.runtime,
              "document.getElementById('owned').contentWindow.postMessage("
              "{event:'handler-order',phase:3},'*')",
              "https://frame-owner.test/handler-order-send-3.js",
              &frame_owner_navigation.page.script_result)
          && navigation_advance_runtime(&frame_owner_navigation, 0, 4)
          && navigation_advance_runtime(&frame_owner_navigation, 0, 4)
          && strcmp(owned_frame->script_result.summary,
                    "A,micro,C,B3") == 0
          && script_runtime_evaluate_diagnostic(
              owned_frame->runtime,
              "(()=>{const event=new MessageEvent('message',{data:"
              "{event:'handler-order',phase:4}});"
              "EventTarget.prototype.dispatchEvent.call(window,event);"
              "pocSummary=__windowHandlerOrder.join(',')})()",
              "https://frame-owner.test/handler-order-borrowed.js",
              &owned_frame->script_result)
          && strcmp(owned_frame->script_result.summary, "A,C,B3") == 0);
    puts("test: propagation stop flags end with each event dispatch");
    CHECK(script_runtime_evaluate_diagnostic(
              owned_frame->runtime,
              "(()=>{const target=new EventTarget(),event=new Event('again',"
              "{cancelable:true});let once=0,ordinary=0;"
              "target.addEventListener('again',value=>{once++;"
              "value.stopImmediatePropagation()},{once:true});"
              "target.addEventListener('again',value=>{ordinary++;"
              "value.preventDefault()});const first=target.dispatchEvent(event),"
              "firstStopped=event.cancelBubble,"
              "second=target.dispatchEvent(event),"
              "secondStopped=event.cancelBubble,"
              "third=target.dispatchEvent(event);pocSummary=[once,ordinary,"
              "first,firstStopped,second,secondStopped,third,"
              "event.defaultPrevented].join(',')})()",
              "https://frame-owner.test/event-redispatch.js",
              &owned_frame->script_result)
          && strcmp(owned_frame->script_result.summary,
                    "1,2,true,false,false,false,false,true") == 0);
    puts("test: SubtleCrypto accepts raw buffers from another realm");
    bool cross_realm_buffer_ok = true;
    bool cross_realm_digest_ok = script_runtime_evaluate_diagnostic(
              frame_owner_navigation.page.runtime,
              "(()=>{pocSummary='pending';const frame=document."
              "getElementById('owned').contentWindow;frame.eval("
              "'globalThis.__crossRealmBuffer=new ArrayBuffer(4);' +"
              "'new Uint8Array(__crossRealmBuffer).set([9,8,7,6])');"
              "const buffer=frame.__crossRealmBuffer;"
              "Promise.all([crypto.subtle.digest('SHA-256',buffer),"
              "crypto.subtle.digest('SHA-256',new Uint8Array(buffer))])"
              ".then(values=>{const a=new Uint8Array(values[0]),"
              "b=new Uint8Array(values[1]);pocSummary=a.length===32&&"
              "a.every((value,index)=>value===b[index])?"
              "'CROSS-REALM-DIGEST-OK':'CROSS-REALM-DIGEST-BAD'},"
              "error=>pocSummary='CROSS-REALM-DIGEST-'+error.name+'-'+"
              "String(error.message))})()",
              "https://frame-owner.test/cross-realm-digest.js",
              &frame_owner_navigation.page.script_result);
    bool cross_realm_advance_ok = cross_realm_digest_ok
          && navigation_advance_runtime(&frame_owner_navigation, 0, 4);
    if (!cross_realm_advance_ok
        || strcmp(frame_owner_navigation.page.script_result.summary,
                  "CROSS-REALM-DIGEST-OK") != 0) {
        fprintf(stderr,
                "cross realm digest created=%d started=%d advanced=%d "
                "child-error=%s parent-error=%s summary=%s\n",
                cross_realm_buffer_ok, cross_realm_digest_ok,
                cross_realm_advance_ok, owned_frame->script_result.error,
                frame_owner_navigation.page.script_result.error,
                frame_owner_navigation.page.script_result.summary);
    }
    CHECK(cross_realm_advance_ok
          && strcmp(frame_owner_navigation.page.script_result.summary,
                    "CROSS-REALM-DIGEST-OK") == 0);
    CHECK(script_runtime_evaluate_diagnostic(
              owned_frame->runtime,
              "setTimeout(()=>parent.postMessage({event:'timer-cause'},'*'),1)",
              "https://frame-owner.test/timer-message.js",
              &owned_frame->script_result)
          && script_runtime_advance(
              owned_frame->runtime, 2, 4, &owned_frame->script_result)
          && frame_owner_navigation.page.message_count == 1u
          && strcmp(frame_owner_navigation.last_frame_message_event,
                    "timer-cause") == 0
          && strncmp(frame_owner_navigation.last_frame_message_task_kind,
                     "timer:timeout:id=", 17) == 0
          && frame_owner_navigation.last_frame_message_task_sequence != 0u
          && frame_owner_navigation.last_frame_message_source_generation
                 == owned_frame->lifecycle_generation);
    CHECK(navigation_advance_runtime(&frame_owner_navigation, 0, 4)
          && frame_owner_navigation.page.message_count == 0u);
    frame_owner_navigation.page.resource_scheduler = early_scheduler;
    CHECK(script_runtime_evaluate_diagnostic(
              owned_frame->runtime,
              "const original=parent.postMessage;parent.postMessage=()=>{};"
              "globalThis.pocSummary=parent.postMessage===original?"
              "'same-origin-blocked':'same-origin-writable'",
              "https://frame-owner.test/same-origin-window.js",
              &owned_frame->script_result)
          && strcmp(owned_frame->script_result.summary,
                    "same-origin-writable") == 0);
    CHECK(script_runtime_evaluate_diagnostic(
              owned_frame->runtime,
              "document.getElementById('frame-check').addEventListener("
              "'click',()=>globalThis.pocSummary='frame-clicked')",
              "https://frame-owner.test/frame-activation.js",
              &owned_frame->script_result));
    frame_owner_navigation.images = &frame_owner_navigation.page.images;
    CHECK(navigation_test_refresh_frame_presentation(
        &frame_owner_navigation, owned_frame));
    CHECK(owned_frame->presentation != NULL);
    CHECK(script_runtime_evaluate_diagnostic(
              owned_frame->runtime,
              "globalThis.pocSummary=[innerWidth,innerHeight,screen.width,"
              "screen.height].join(':')",
              "https://frame-owner.test/viewport.js",
              &owned_frame->script_result)
          && strcmp(owned_frame->script_result.summary,
                    "300:150:480:272") == 0);
    CHECK(images_find_node(
        &frame_owner_navigation.page.images,
        owned_frame->element) != NULL);
    CHECK(navigation_activate_frame(
        &frame_owner_navigation, owned_frame->element));
    CHECK(strcmp(owned_frame->script_result.summary,
                 "frame-clicked") == 0);
    CHECK(script_runtime_evaluate_diagnostic(
        owned_frame->runtime,
        "document.getElementById('frame-pointer-ink').addEventListener('click',()=>"
        "globalThis.pocSummary='frame-pointer-clicked')",
        "https://frame-owner.test/frame-pointer-activation.js",
        &owned_frame->script_result));
    CHECK(navigation_activate_frame_at(
        &frame_owner_navigation, owned_frame->element, 110, 60));
    CHECK(strcmp(owned_frame->script_result.summary,
                 "frame-pointer-clicked") == 0);
    puts("test: refused child-frame publication retries committed mutation");
    NavigationFramePresentation *presentation_before_refusal =
        owned_frame->presentation;
    CHECK(script_runtime_evaluate_diagnostic(
              owned_frame->runtime,
              "document.body.style.backgroundColor='rgb(1, 2, 3)';"
              "globalThis.pocSummary='frame-presentation-dirty'",
              "https://frame-owner.test/frame-presentation-dirty.js",
              &owned_frame->script_result)
          && strcmp(owned_frame->script_result.summary,
                    "frame-presentation-dirty") == 0);
    navigation_test_refuse_next_frame_presentation();
    CHECK(navigation_advance_runtime(&frame_owner_navigation, 0, 4)
          && owned_frame->presentation != presentation_before_refusal
          && !owned_frame->presentation_dirty);
    /* Queue one complete legacy-capacity burst before delivery.  The first
       child task replies three times while fifteen messages remain queued.
       postMessage must queue all three replies rather than exposing the
       bounded native queue as an author-visible InternalError. */
    size_t posted_before = frame_owner_navigation.frame_messages_posted;
    size_t delivered_before = frame_owner_navigation.frame_messages_delivered;
    size_t dropped_burst_before = frame_owner_navigation.frame_messages_dropped;
    CHECK(navigation_test_configure_frame_messaging(
              &frame_owner_navigation, owned_frame)
          && script_runtime_evaluate_diagnostic(
              owned_frame->runtime,
              "addEventListener('message',event=>{if(event.data.trigger){"
              "parent.postMessage({reply:1},'*');"
              "parent.postMessage({reply:2},'*');"
              "parent.postMessage({reply:3},'*')}})",
              "https://frame-owner.test/reply-burst.js",
              &owned_frame->script_result)
          && script_runtime_evaluate_diagnostic(
              frame_owner_navigation.page.runtime,
              "globalThis.replyBurst=0;"
              "addEventListener('message',event=>{if(event.data.reply)"
              "replyBurst++;globalThis.pocSummary=String(replyBurst)});"
              "const target=document.getElementById('owned').contentWindow;"
              "target.postMessage({trigger:true},'*');"
              "for(let i=0;i<15;i++)target.postMessage({filler:i},'*')",
              "https://frame-owner.test/queue-burst.js",
              &frame_owner_navigation.page.script_result)
          && frame_owner_navigation.page.message_count == 16u);
    for (size_t burst_turn = 0;
         burst_turn < 32u
             && frame_owner_navigation.page.message_count != 0u;
         burst_turn++) {
        CHECK(navigation_advance_runtime(
            &frame_owner_navigation, (unsigned) burst_turn + 1u, 64));
    }
    CHECK(frame_owner_navigation.page.message_count == 0u
          && frame_owner_navigation.frame_messages_posted
                 == posted_before + 19u
          && frame_owner_navigation.frame_messages_delivered
                 == delivered_before + 19u
          && frame_owner_navigation.frame_messages_dropped
                 == dropped_burst_before
          && owned_frame->script_result.uncaught_callback_errors == 0u
          && strcmp(frame_owner_navigation.page.script_result.summary,
                    "3") == 0);
    static const char failed_child_json[] = "{\"event\":\"failed-child\"}";
    static const char queued_origin[] = "*";
    CHECK(script_runtime_evaluate_diagnostic(
        owned_frame->runtime,
        "globalThis.__tilefinchReceiveMessage=()=>{throw new Error('failed realm')}",
        "https://frame-owner.test/fail-message.js",
        &owned_frame->script_result));
    NavigationMessage *failed_child_message =
        &frame_owner_navigation.page.messages[0];
    failed_child_message->json = budget_malloc_category(
        &budget, BUDGET_CATEGORY_NAVIGATION, sizeof(failed_child_json));
    failed_child_message->target_origin = budget_malloc_category(
        &budget, BUDGET_CATEGORY_NAVIGATION, sizeof(queued_origin));
    CHECK(failed_child_message->json != NULL
          && failed_child_message->target_origin != NULL);
    memcpy(failed_child_message->json, failed_child_json,
           sizeof(failed_child_json));
    memcpy(failed_child_message->target_origin, queued_origin,
           sizeof(queued_origin));
    failed_child_message->source = frame_owner_navigation.page.runtime;
    failed_child_message->target_frame_handle = owned_frame->parent_handle;
    failed_child_message->target_generation =
        owned_frame->lifecycle_generation;
    snprintf(failed_child_message->source_origin,
             sizeof(failed_child_message->source_origin),
             "https://frame-owner.test");
    failed_child_message->sequence = 1;
    frame_owner_navigation.page.message_count = 1;
    const size_t drops_before_failed_child =
        frame_owner_navigation.frame_messages_dropped;
    /* Author replacement of a compatibility global must not intercept the
       native scheduler's retained bootstrap callback. */
    CHECK(navigation_advance_runtime(&frame_owner_navigation, 1, 8)
          && frame_owner_navigation.frames_failed == 1
          && frame_owner_navigation.frame_messages_dropped
                 == drops_before_failed_child
          && frame_owner_navigation.page.message_count == 0
          && frame_owner_navigation.page.runtime != NULL
          && owned_frame->runtime != NULL
          && owned_frame->document.html != NULL);
    script_runtime_destroy(owned_frame->runtime);
    owned_frame->runtime = NULL;
    document_destroy(&owned_frame->document);
    owned_frame->loaded = false;
    memset(&owned_frame->script_result, 0, sizeof(owned_frame->script_result));
    CHECK(document_parse(&owned_frame->document, &budget,
                         owned_child_page, sizeof(owned_child_page) - 1, 16));
    owned_frame->runtime = script_runtime_create_deferred(
        &owned_frame->document, &budget, 3 * MIB, 1000,
        "https://frame-owner.test/replacement-child.html", NULL,
        &owned_frame->script_result);
    CHECK(owned_frame->runtime != NULL
          && navigation_test_configure_frame_messaging(
              &frame_owner_navigation, owned_frame));
    owned_frame->loaded = true;
    static const char queued_json[] = "{\"event\":\"queued-before-detach\"}";
    NavigationMessage *queued = &frame_owner_navigation.page.messages[0];
    queued->json = budget_malloc_category(
        &budget, BUDGET_CATEGORY_NAVIGATION, sizeof(queued_json));
    queued->target_origin = budget_malloc_category(
        &budget, BUDGET_CATEGORY_NAVIGATION, sizeof(queued_origin));
    CHECK(queued->json != NULL && queued->target_origin != NULL);
    memcpy(queued->json, queued_json, sizeof(queued_json));
    memcpy(queued->target_origin, queued_origin, sizeof(queued_origin));
    queued->source = owned_frame->runtime;
    queued->source_frame_handle = owned_frame->parent_handle;
    queued->source_generation = owned_frame->lifecycle_generation;
    snprintf(queued->source_origin, sizeof(queued->source_origin),
             "https://frame-owner.test");
    queued->sequence = 2;
    frame_owner_navigation.page.message_count = 1;
    const size_t drops_before_detach =
        frame_owner_navigation.frame_messages_dropped;
    CHECK(frame_owner_navigation.page.message_count == 1
          && script_runtime_evaluate_diagnostic(
              frame_owner_navigation.page.runtime,
              "globalThis.ownedFrame=document.getElementById('owned');"
              "globalThis.savedOwnedWindow=ownedFrame.contentWindow;"
              "ownedFrame.remove()",
              "https://frame-owner.test/remove-frame.js",
              &frame_owner_navigation.page.script_result)
          && navigation_advance_runtime(&frame_owner_navigation, 1, 8)
          && frame_owner_navigation.frames_detached == 1
          && frame_owner_navigation.frame_messages_dropped
                 == drops_before_detach + 1u
          && frame_owner_navigation.page.message_count == 0
          && owned_frame->retired && owned_frame->runtime == NULL
          && owned_frame->document.html == NULL
          && script_runtime_evaluate_diagnostic(
              frame_owner_navigation.page.runtime,
              "savedOwnedWindow.postMessage({late:true},'*');"
              "globalThis.pocSummary=savedOwnedWindow.closed?"
              "'FRAME-DETACHED-OK':'FRAME-DETACHED-FAILED'",
              "https://frame-owner.test/check-frame.js",
              &frame_owner_navigation.page.script_result)
          && frame_owner_navigation.page.message_count == 0
          && strcmp(frame_owner_navigation.page.script_result.summary,
                    "FRAME-DETACHED-OK") == 0);
    CHECK(script_runtime_evaluate_diagnostic(
              frame_owner_navigation.page.runtime,
              "document.body.appendChild(ownedFrame)",
              "https://frame-owner.test/reattach-frame.js",
              &frame_owner_navigation.page.script_result)
          && navigation_advance_runtime(&frame_owner_navigation, 1, 8)
          && frame_owner_navigation.frames_discovered == 2
          && frame_owner_navigation.page.frame_count == 1
          && !owned_frame->retired
          && script_runtime_evaluate_diagnostic(
              frame_owner_navigation.page.runtime,
              "globalThis.pocSummary=ownedFrame.contentWindow"
              "===savedOwnedWindow&&!savedOwnedWindow.closed?"
              "'FRAME-REATTACHED-OK':'FRAME-REATTACHED-FAILED'",
              "https://frame-owner.test/check-reattach.js",
              &frame_owner_navigation.page.script_result)
          && strcmp(frame_owner_navigation.page.script_result.summary,
                    "FRAME-REATTACHED-OK") == 0);

    /* A child realm mutates its owned document before the bounded refresh
       fails.  The parent page must be retired too: its frame tables and
       controller/layout state otherwise retain pointers into that poisoned
       child graph. */
    script_runtime_destroy(owned_frame->runtime);
    owned_frame->runtime = NULL;
    document_destroy(&owned_frame->document);
    CHECK(document_parse(&owned_frame->document, &budget,
                         owned_child_page, sizeof(owned_child_page) - 1, 16));
    owned_frame->runtime = script_runtime_create_deferred(
        &owned_frame->document, &budget, 3 * MIB, 1000,
        "https://frame-owner.test/refresh-child.html", NULL,
        &owned_frame->script_result);
    CHECK(owned_frame->runtime != NULL
          && script_runtime_evaluate_diagnostic(
              owned_frame->runtime,
              "setTimeout(()=>document.body.innerHTML='<p>changed</p>',0)",
              "https://frame-owner.test/refresh-failure.js",
              &owned_frame->script_result));
    owned_frame->loaded = true;
    script_runtime_test_refuse_next_document_refresh();
    CHECK(!navigation_advance_runtime(&frame_owner_navigation, 1, 8)
          && !frame_owner_navigation.page.loaded
          && frame_owner_navigation.page.document.html == NULL
          && frame_owner_navigation.page.runtime == NULL
          && frame_owner_navigation.page.layout.count == 0u
          && strstr(frame_owner_navigation.last_error,
                    "refresh mutated DOM") != NULL);
    navigation_destroy(&frame_owner_navigation);
    browser_session_destroy(&frame_owner_session);
    CHECK(budget.current == 0);

    puts("test: top navigation outranks outgoing child failure");
    static const char navigation_wins_page[] =
        "<!doctype html><body><iframe src='/outgoing.html'></iframe></body>";
    static const char navigation_wins_child[] =
        "<!doctype html><body>outgoing child</body>";
    static BrowserSession navigation_wins_session;
    static NavigationSession navigation_wins;
    CHECK(browser_session_init(&navigation_wins_session, &budget, 64 * 1024)
          && navigation_init(&navigation_wins, &budget, 2));
    navigation_attach_browser_session(&navigation_wins,
                                      &navigation_wins_session);
    navigation_enable_scripts(&navigation_wins, 4 * MIB, 1000);
    navigation_enable_document_scripts(&navigation_wins, 4,
                                       64 * 1024, 64 * 1024, 1000);
    uint64_t navigation_wins_generation = navigation_begin(&navigation_wins);
    CHECK(navigation_commit_html(
        &navigation_wins, navigation_wins_generation,
        "https://navigation-wins.test/", navigation_wins_page,
        sizeof(navigation_wins_page) - 1, 480, NULL, NULL, true));
    for (size_t tick = 0;
         tick < 8 && navigation_wins.frames_failed == 0; tick++) {
        CHECK(navigation_advance_runtime(&navigation_wins, 1, 8));
    }
    CHECK(navigation_wins.page.frame_count == 1
          && navigation_wins.frames_failed == 1);
    NavigationFrame *navigation_wins_frame = navigation_wins.page.frames[0];
    CHECK(document_parse(&navigation_wins_frame->document, &budget,
                         navigation_wins_child,
                         sizeof(navigation_wins_child) - 1, 16));
    navigation_wins_frame->runtime = script_runtime_create_deferred(
        &navigation_wins_frame->document, &budget, 3 * MIB, 1000,
        "https://navigation-wins.test/outgoing.html", NULL,
        &navigation_wins_frame->script_result);
    CHECK(navigation_wins_frame->runtime != NULL);
    navigation_wins_frame->loaded = true;
    CHECK(script_runtime_evaluate_diagnostic(
              navigation_wins.page.runtime,
              "setTimeout(()=>location.replace("
              "'https://stream.test/document'),0)",
              "https://navigation-wins.test/request-replacement.js",
              &navigation_wins.page.script_result)
          && script_runtime_evaluate_diagnostic(
              navigation_wins_frame->runtime,
              "setTimeout(()=>{for(;;){}},0)",
              "https://navigation-wins.test/stale-child.js",
              &navigation_wins_frame->script_result));
    char navigation_wins_error[256] = {0};
    bool navigation_wins_replay = fetch_trace_replay_begin(
        TILEFINCH_TEST_SOURCE_DIR "/fixtures/http-stream",
        navigation_wins_error, sizeof(navigation_wins_error));
    uint64_t navigation_wins_before = navigation_wins.generation;
    bool navigation_wins_advanced = navigation_wins_replay
        && navigation_advance_runtime(&navigation_wins, 1, 8);
    /* The replay intentionally lacks the contextual Referer-bearing request,
       so replacement transport fails.  Dispatch itself must nevertheless win
       the tick: the generation advances and the stale child error is never
       surfaced.  Before the fix, the child timeout fires first, leaves the
       generation unchanged, and reports "frame scheduler failed". */
    CHECK(navigation_wins_replay && !navigation_wins_advanced
          && navigation_wins.generation == navigation_wins_before + 1u
          && navigation_wins.page.loaded
          && strstr(navigation_wins.last_error,
                    "frame scheduler failed") == NULL
          && strstr(navigation_wins.last_error,
                    "does not match any unclaimed record") != NULL);
    if (navigation_wins_replay) fetch_trace_end();
    navigation_destroy(&navigation_wins);
    browser_session_destroy(&navigation_wins_session);
    CHECK(budget.current == 0);

    puts("test: nested iframe presentation and activation recurse by realm");
    static const char nested_frame_page[] =
        "<!doctype html><body><iframe id='outer' src='/outer.html'>"
        "</iframe></body>";
    static const char nested_outer_page[] =
        "<!doctype html><body><iframe id='inner' src='/inner.html'>"
        "</iframe></body>";
    static const char nested_inner_page[] =
        "<!doctype html><body><input id='nested-check' type='checkbox'>"
        "<script>document.getElementById('nested-check').addEventListener("
        "'click',()=>globalThis.pocSummary='nested-clicked')</script></body>";
    static BrowserSession nested_frame_session;
    static NavigationSession nested_frame_navigation;
    MessageOpaqueProbe nested_frame_probe = {0};
    CHECK(browser_session_init(&nested_frame_session, &budget, 64 * 1024)
          && navigation_init(&nested_frame_navigation, &budget, 4));
    navigation_attach_browser_session(&nested_frame_navigation,
                                      &nested_frame_session);
    navigation_enable_scripts(&nested_frame_navigation, 6 * MIB, 1000);
    navigation_enable_document_scripts(&nested_frame_navigation, 8,
                                       128 * 1024, 128 * 1024, 1000);
    uint64_t nested_frame_generation = navigation_begin(
        &nested_frame_navigation);
    CHECK(navigation_commit_html(
              &nested_frame_navigation, nested_frame_generation,
              "https://nested-frame.test/", nested_frame_page,
              strlen(nested_frame_page), 480, NULL, NULL, true)
          && navigation_advance_runtime(&nested_frame_navigation, 1, 8)
          && nested_frame_navigation.page.frame_count == 1);
    NavigationFrame *outer_frame =
        nested_frame_navigation.page.frames[0];
    CHECK(test_frame_supply_window(
        &nested_frame_navigation, outer_frame, nested_frame_navigation.page.runtime,
        &nested_frame_navigation.page.script_result,
        "https://nested-frame.test/outer.html"));
    CHECK(outer_frame->parent_runtime
              == nested_frame_navigation.page.runtime
          && outer_frame->parent_frame_slot_plus_one == 0
          && document_parse(&outer_frame->document, &budget,
                            nested_outer_page,
                            sizeof(nested_outer_page) - 1, 16));
    /* The outer document's realm also hosts the inner frame's WindowProxy
       realm; 2 MiB left under 100 KiB once the bootstrap grew, which this
       test is not about. */
    outer_frame->runtime = script_runtime_create_deferred(
        &outer_frame->document, &budget, 3 * MIB, 1000,
        "https://nested-frame.test/outer.html", NULL,
        &outer_frame->script_result);
    CHECK(outer_frame->runtime != NULL
          && script_runtime_configure_messaging(
              outer_frame->runtime, true, true, false, true,
              count_test_message, &nested_frame_probe));
    script_runtime_set_images(outer_frame->runtime, &outer_frame->images);
    outer_frame->loaded = true;
    nested_frame_navigation.images = &nested_frame_navigation.page.images;
    bool outer_presented = navigation_test_refresh_frame_presentation(
        &nested_frame_navigation, outer_frame);
    bool outer_advanced = outer_presented
        && navigation_advance_runtime(&nested_frame_navigation, 1, 8);
    if (!outer_presented || !outer_advanced
        || nested_frame_navigation.page.frame_count != 2) {
        fprintf(stderr,
                "nested discover presented=%d advanced=%d count=%zu "
                "failed=%zu scheduler=%p outer-retired=%d outer-runtime=%p\n",
                outer_presented, outer_advanced,
                nested_frame_navigation.page.frame_count,
                nested_frame_navigation.frames_failed,
                (void *) nested_frame_navigation.page.resource_scheduler,
                outer_frame->retired, (void *) outer_frame->runtime);
    }
    CHECK(outer_presented && outer_advanced
          && nested_frame_navigation.page.frame_count == 2);
    NavigationFrame *inner_frame =
        nested_frame_navigation.page.frames[1];
    CHECK(test_frame_supply_window(
        &nested_frame_navigation, inner_frame, outer_frame->runtime,
        &outer_frame->script_result,
        "https://nested-frame.test/inner.html"));
    CHECK(inner_frame->parent_runtime == outer_frame->runtime
          && inner_frame->parent_frame_slot_plus_one == 1
          && document_parse(&inner_frame->document, &budget,
                            nested_inner_page,
                            sizeof(nested_inner_page) - 1, 16));
    /* 3 MiB: this realm only needs room for the bootstrap plus a small
       script; 2 MiB stopped fitting once the bootstrap gained the HTML
       element interfaces (2026-10). Bootstrap growth is guarded directly
       by tilefinch-bootstrap-footprint-tests. */
    inner_frame->runtime = script_runtime_create_deferred(
        &inner_frame->document, &budget, 3 * MIB, 1000,
        "https://nested-frame.test/inner.html", NULL,
        &inner_frame->script_result);
    CHECK(inner_frame->runtime != NULL
          && script_runtime_configure_messaging(
              inner_frame->runtime, true, true, false, false,
              count_test_message, &nested_frame_probe)
          && script_runtime_evaluate_diagnostic(
              inner_frame->runtime,
              "top.postMessage({event:'nested-top'},'*');"
              "globalThis.pocSummary=top!==parent&&parent.window===parent&&"
              "parent.self===parent&&parent.frames===parent&&parent.top===top&&"
              "parent.parent===top&&top.window===top&&top.parent===top&&"
              "top.top===top&&top.closed===false?'nested-top-distinct':"
              "'nested-top-aliased'",
              "https://nested-frame.test/nested-top.js",
              &inner_frame->script_result)
          && strcmp(inner_frame->script_result.summary,
                    "nested-top-distinct") == 0
          && nested_frame_probe.calls == 1
          && nested_frame_probe.last_target == -1
          && script_runtime_evaluate_diagnostic(
              inner_frame->runtime,
              "document.getElementById('nested-check').addEventListener("
              "'click',()=>globalThis.pocSummary='nested-clicked')",
              "https://nested-frame.test/nested-activation.js",
              &inner_frame->script_result));
    script_runtime_set_images(inner_frame->runtime, &inner_frame->images);
    inner_frame->loaded = true;
    bool inner_presented = navigation_test_refresh_frame_presentation(
        &nested_frame_navigation, inner_frame);
    bool inner_image = images_find_node(
        &outer_frame->images, inner_frame->element) != NULL;
    bool outer_image = images_find_node(
        &nested_frame_navigation.page.images, outer_frame->element) != NULL;
    bool nested_activated = navigation_activate_frame(
        &nested_frame_navigation, outer_frame->element);
    if (!inner_presented || !inner_image || !outer_image || !nested_activated
        || strcmp(inner_frame->script_result.summary, "nested-clicked") != 0) {
        fprintf(stderr,
                "nested activation presented=%d inner-image=%d outer-image=%d "
                "activated=%d summary=%s\n",
                inner_presented, inner_image, outer_image, nested_activated,
                inner_frame->script_result.summary);
    }
    CHECK(inner_presented && inner_image && outer_image && nested_activated
          && strcmp(inner_frame->script_result.summary,
                    "nested-clicked") == 0);
    CHECK(script_runtime_evaluate_diagnostic(
              nested_frame_navigation.page.runtime,
              "document.getElementById('outer').remove()",
              "https://nested-frame.test/remove-ancestor.js",
              &nested_frame_navigation.page.script_result)
          && navigation_advance_runtime(&nested_frame_navigation, 1, 8)
          && outer_frame->retired && outer_frame->runtime == NULL
          && outer_frame->document.html == NULL
          && inner_frame->retired && inner_frame->runtime == NULL
          && inner_frame->document.html == NULL);
    navigation_destroy(&nested_frame_navigation);
    browser_session_destroy(&nested_frame_session);
    CHECK(budget.current == 0);

    puts("test: iframe snapshots paint at CSS scale and follow resizes");
    /* A 100px frame once painted at display/frame scale (4.8x here) and
       cropped, and a parent-side resize kept drawing the old snapshot
       squashed into the new box (Cloudflare Turnstile's widget frame). */
    static const char scale_frame_page[] =
        "<!doctype html><body style='margin:0'><iframe id='sized' "
        "src='/child.html' style='border:0;width:100px;height:40px'>"
        "</iframe></body>";
    static const char scale_child_page[] =
        "<!doctype html><body style='margin:0;background:#fff'>"
        "<div style='width:50px;height:20px;background:#ff0000'></div>"
        "</body>";
    static BrowserSession scale_frame_session;
    static NavigationSession scale_frame_navigation;
    CHECK(browser_session_init(&scale_frame_session, &budget, 64 * 1024)
          && navigation_init(&scale_frame_navigation, &budget, 4));
    navigation_attach_browser_session(&scale_frame_navigation,
                                      &scale_frame_session);
    navigation_enable_scripts(&scale_frame_navigation, 6 * MIB, 1000);
    navigation_enable_document_scripts(&scale_frame_navigation, 8,
                                       128 * 1024, 128 * 1024, 1000);
    uint64_t scale_frame_generation = navigation_begin(
        &scale_frame_navigation);
    CHECK(navigation_commit_html(
              &scale_frame_navigation, scale_frame_generation,
              "https://scale-frame.test/", scale_frame_page,
              strlen(scale_frame_page), 480, NULL, NULL, true)
          && navigation_advance_runtime(&scale_frame_navigation, 1, 8)
          && scale_frame_navigation.page.frame_count == 1);
    NavigationFrame *scale_frame = scale_frame_navigation.page.frames[0];
    CHECK(test_frame_supply_window(
        &scale_frame_navigation, scale_frame, scale_frame_navigation.page.runtime,
        &scale_frame_navigation.page.script_result,
        "https://scale-frame.test/child.html"));
    CHECK(document_parse(&scale_frame->document, &budget, scale_child_page,
                         sizeof(scale_child_page) - 1, 16));
    scale_frame->runtime = script_runtime_create_deferred(
        &scale_frame->document, &budget, 3 * MIB, 1000,
        "https://scale-frame.test/child.html", NULL,
        &scale_frame->script_result);
    CHECK(scale_frame->runtime != NULL);
    script_runtime_set_images(scale_frame->runtime, &scale_frame->images);
    scale_frame->loaded = true;
    scale_frame_navigation.images = &scale_frame_navigation.page.images;
    CHECK(navigation_test_refresh_frame_presentation(
        &scale_frame_navigation, scale_frame));
    const ImageResource *scale_snapshot = NULL;
    for (size_t i = 0; i < scale_frame_navigation.page.images.count; i++) {
        const ImageResource *candidate =
            &scale_frame_navigation.page.images.items[i];
        if (candidate->node == scale_frame->element && !candidate->is_mask
            && !candidate->is_background) scale_snapshot = candidate;
    }
    CHECK(scale_snapshot != NULL && scale_snapshot->pixels != NULL
          && scale_snapshot->width == 100 && scale_snapshot->height == 40);
    /* Red covers the left half of the top 20 rows and nothing else. */
    const unsigned char *red_pixel = scale_snapshot->pixels
        + ((size_t) 5 * 100u + 25u) * 4u;
    const unsigned char *white_pixel = scale_snapshot->pixels
        + ((size_t) 5 * 100u + 75u) * 4u;
    const unsigned char *below_pixel = scale_snapshot->pixels
        + ((size_t) 30 * 100u + 25u) * 4u;
    CHECK(red_pixel[0] > 200 && red_pixel[1] < 60
          && white_pixel[0] > 200 && white_pixel[1] > 200
          && below_pixel[0] > 200 && below_pixel[1] > 200);
    CHECK(script_runtime_evaluate_diagnostic(
              scale_frame_navigation.page.runtime,
              "document.getElementById('sized').style.height='60px'",
              "https://scale-frame.test/resize.js",
              &scale_frame_navigation.page.script_result));
    for (int tick = 0; tick < 4; tick++)
        CHECK(navigation_advance_runtime(&scale_frame_navigation, 1, 8));
    scale_snapshot = NULL;
    for (size_t i = 0; i < scale_frame_navigation.page.images.count; i++) {
        const ImageResource *candidate =
            &scale_frame_navigation.page.images.items[i];
        if (candidate->node == scale_frame->element && !candidate->is_mask
            && !candidate->is_background) scale_snapshot = candidate;
    }
    CHECK(scale_snapshot != NULL && scale_snapshot->width == 100
          && scale_snapshot->height == 60);
    navigation_destroy(&scale_frame_navigation);
    browser_session_destroy(&scale_frame_session);
    CHECK(budget.current == 0);

    puts("test: inline script refused before an impossible compile");
    CHECK(test_inline_script_refused_before_compile(&budget));

    puts("test: external, module and dynamic scripts refused before an "
         "impossible compile");
    CHECK(test_external_scripts_refused_before_compile(&budget));

    puts("test: an inserted script pair keeps the realm in either order");
    CHECK(test_inserted_script_pair_keeps_realm(&budget));

    puts("test: the memory stop rule reclaims cached responses first");
    CHECK(test_memory_verdict_reclaims_cached_responses(&budget));

    puts("test: a refused heavy script leaves the cache it cannot use");
    CHECK(test_refused_heavy_script_keeps_cache(&budget));

    puts("test: a heavy script is collected for before it is refused");
    CHECK(test_heavy_script_collects_before_refusal(&budget));

    puts("test: script pressure admission skips before allocator failure");
    static const char pressure_script_page[] =
        "<!doctype html><title>Pressure</title><body><p>READY</p>"
        "<script>globalThis.inlinePressureScriptRan=true</script>"
        "<script src='/pressure.js' defer></script></body>";
    static const unsigned char pressure_script_source[] =
        "globalThis.pocSummary='pressure-script-ran'";
    static BrowserSession pressure_browser_session;
    static NavigationSession pressure_navigation;
    BudgetReservation pressure_reservation = {0};
    CHECK(browser_session_init(&pressure_browser_session, &budget,
                               64 * 1024)
          && test_cache_put_classic_script(
              &pressure_browser_session, "https://pressure.test/",
              "https://pressure.test/pressure.js", pressure_script_source,
              sizeof(pressure_script_source) - 1)
          && navigation_init(&pressure_navigation, &budget, 2));
    navigation_attach_browser_session(&pressure_navigation,
                                      &pressure_browser_session);
    navigation_enable_scripts(&pressure_navigation, 3 * MIB, 1000);
    navigation_enable_document_scripts(&pressure_navigation, 2,
                                       64 * 1024, 32 * 1024, 1000);
    TestScriptPressureSeam pressure_seam = {
        .navigation = &pressure_navigation,
        .reservation = &pressure_reservation,
        /* Room for the page's layout after both scripts are skipped. The
           realm heap takes Budget memory in arena steps, so a few hundred
           bootstrap bytes can move this by 4 KiB: keep a margin. */
        .leave_free = 304 * 1024
    };
    pressure_navigation.heavy_policy_resolver = test_script_pressure_at_realm;
    pressure_navigation.heavy_policy_opaque = &pressure_seam;
    uint64_t pressure_generation = navigation_begin(&pressure_navigation);
    bool pressure_committed = navigation_commit_html(
        &pressure_navigation, pressure_generation,
        "https://pressure.test/", pressure_script_page,
        strlen(pressure_script_page), 480, NULL, NULL, true);
    bool pressure_diagnostic = pressure_committed
        && script_runtime_evaluate_diagnostic(
            pressure_navigation.page.runtime,
            "globalThis.pocSummary="
            "globalThis.inlinePressureScriptRan?"
            "'inline-pressure-ran':'inline-pressure-missing'",
            "https://pressure.test/verify-inline.js",
            &pressure_navigation.page.script_result);
    if (!pressure_diagnostic || !pressure_seam.reserved
        || pressure_navigation.script_skipped_pressure != 2
        || budget.failure_count != pressure_seam.failures_before) {
        fprintf(stderr, "script pressure: committed=%d reserved=%d "
                "skipped=%zu attempted=%zu collections=%zu failures=%zu/%zu "
                "error=%s\n",
                pressure_committed, pressure_seam.reserved,
                pressure_navigation.script_skipped_pressure,
                pressure_navigation.script_attempted,
                pressure_navigation.script_pressure_collections,
                budget.failure_count, pressure_seam.failures_before,
                pressure_navigation.last_error);
    }
    CHECK(pressure_diagnostic && pressure_seam.reserved
          && pressure_navigation.script_discovered == 2
          && pressure_navigation.script_attempted == 0
          && pressure_navigation.script_loaded == 0
          && pressure_navigation.script_failed == 0
          && pressure_navigation.script_skipped_quota == 0
          && pressure_navigation.script_skipped_pressure == 2
          && pressure_navigation.script_pressure_collections == 1
          && budget.failure_count == pressure_seam.failures_before
          && budget.pressure[BUDGET_PRESSURE_JAVASCRIPT].decisions
                 == pressure_seam.decisions_before + 2
          && budget.pressure[BUDGET_PRESSURE_JAVASCRIPT].avoided_bytes
                 != 0
          && strcmp(pressure_navigation.page.script_result.summary,
                    "inline-pressure-missing") == 0);
    budget_reservation_release(&pressure_reservation);
    navigation_destroy(&pressure_navigation);
    browser_session_destroy(&pressure_browser_session);
    CHECK(budget.current == 0);

    /* The same page, with the room the scripts need held by compiled-script
       tables instead: the tables are optional memory, so they are evicted
       and both scripts run (before, both were skipped for pressure). */
    puts("test: script pressure evicts compiled-script tables first");
    static BrowserSession table_browser_session;
    static NavigationSession table_navigation;
    static unsigned char table_bytecode[1024 * 1024];
    BudgetReservation table_reservation = {0};
    CHECK(browser_session_init(&table_browser_session, &budget, 64 * 1024)
          && test_cache_put_classic_script(
              &table_browser_session, "https://pressure.test/",
              "https://pressure.test/pressure.js", pressure_script_source,
              sizeof(pressure_script_source) - 1)
          && navigation_init(&table_navigation, &budget, 2));
    navigation_attach_browser_session(&table_navigation,
                                      &table_browser_session);
    navigation_enable_scripts(&table_navigation, 3 * MIB, 1000);
    navigation_enable_document_scripts(&table_navigation, 2,
                                       64 * 1024, 32 * 1024, 1000);
    browser_session_script_bytecode_set_limit(
        &table_browser_session, BROWSER_SCRIPT_BYTECODE_CLASSIC, 6 * MIB);
    uint32_t table_realm = browser_session_module_bytecode_generation(
        &table_browser_session);
    static const char *const table_urls[4] = {
        "https://other.test/a.js", "https://other.test/b.js",
        "https://other.test/c.js", "https://other.test/d.js"
    };
    for (size_t i = 0; i < 4; i++) {
        BrowserScriptBytecodeKey table_key = {
            .module_name = table_urls[i],
            .response_url = table_urls[i],
            .partition_key = "https://other.test",
            .source = (const unsigned char *) table_urls[i],
            .source_length = strlen(table_urls[i])
        };
        CHECK(browser_session_script_bytecode_put(
            &table_browser_session, BROWSER_SCRIPT_BYTECODE_CLASSIC,
            &table_key, table_realm, table_bytecode,
            sizeof(table_bytecode)));
    }
    TestScriptPressureSeam table_seam = {
        .navigation = &table_navigation,
        .reservation = &table_reservation,
        .leave_free = 256 * 1024,
        .reclaim = test_reclaim_script_bytecode,
        .reclaim_opaque = &table_browser_session
    };
    table_navigation.heavy_policy_resolver = test_script_pressure_at_realm;
    table_navigation.heavy_policy_opaque = &table_seam;
    uint64_t table_generation = navigation_begin(&table_navigation);
    bool table_committed = navigation_commit_html(
        &table_navigation, table_generation,
        "https://pressure.test/", pressure_script_page,
        strlen(pressure_script_page), 480, NULL, NULL, true);
    bool table_diagnostic = table_committed
        && script_runtime_evaluate_diagnostic(
            table_navigation.page.runtime,
            "globalThis.pocSummary=globalThis.inlinePressureScriptRan?"
            "'inline-pressure-ran':'inline-pressure-missing'",
            "https://pressure.test/verify-inline.js",
            &table_navigation.page.script_result);
    if (!table_diagnostic || !table_seam.reserved
        || table_navigation.script_skipped_pressure != 0) {
        fprintf(stderr, "table pressure: committed=%d reserved=%d "
                "skipped=%zu loaded=%zu entries=%zu summary=%s error=%s\n",
                table_committed, table_seam.reserved,
                table_navigation.script_skipped_pressure,
                table_navigation.script_loaded,
                browser_session_script_bytecode_entries(
                    &table_browser_session,
                    BROWSER_SCRIPT_BYTECODE_CLASSIC),
                table_navigation.page.script_result.summary,
                table_navigation.last_error);
    }
    CHECK(table_diagnostic && table_seam.reserved
          && table_navigation.script_discovered == 2
          && table_navigation.script_skipped_pressure == 0
          && table_navigation.script_loaded == 1
          && budget.failure_count == table_seam.failures_before
          && browser_session_script_bytecode_entries(
                 &table_browser_session,
                 BROWSER_SCRIPT_BYTECODE_CLASSIC) < 4
          && strcmp(table_navigation.page.script_result.summary,
                    "inline-pressure-ran") == 0);
    budget_set_reclaim_hook(&budget, NULL, NULL);
    budget_reservation_release(&table_reservation);
    navigation_destroy(&table_navigation);
    browser_session_destroy(&table_browser_session);
    CHECK(budget.current == 0);

    puts("test: cached nested stylesheet imports and range media");
    static const char import_page[] =
        "<!doctype html><link rel=stylesheet href=/styles/root.css>"
        "<body><div id=import-card>IMPORT</div></body>";
    static const unsigned char import_root_css[] =
        "@import url('/import.css') screen and (400px <= width < 600px);"
        "@import '/print.css' print;"
        "@import '/never.css' supports(display: subgrid);"
        "#import-card{background:#dce9f7}";
    static const unsigned char import_child_css[] =
        "@import \"nested.css\";"
        "#import-card{border-left:3px solid #315780}";
    static const unsigned char import_nested_css[] =
        "@media (400px <= width < 600px) and (height >= 272px)"
        "{#import-card{color:#246813;background:#112233}}"
        "@media (width >= 700px){#import-card{display:none}}";
    PocDocument import_document;
    Stylesheet import_sheet;
    static BrowserSession import_session;
    ExternalStylesheetStats import_stats;
    CHECK(document_parse(&import_document, &budget, import_page,
                         strlen(import_page), 17)
          && stylesheet_build(&import_sheet, &budget, &import_document, 480)
          && browser_session_init(&import_session, &budget, 64 * 1024)
          && test_cache_put_stylesheet(
              &import_session, "https://imports.test/styles/root.css",
              import_root_css, sizeof(import_root_css) - 1, NULL)
          && test_cache_put_stylesheet(
              &import_session, "https://imports.test/import.css",
              import_child_css, sizeof(import_child_css) - 1, NULL)
          && test_cache_put_stylesheet(
              &import_session, "https://imports.test/nested.css",
              import_nested_css, sizeof(import_nested_css) - 1, NULL)
          && stylesheets_load_external(
              &import_document, &import_sheet, &budget,
              "https://imports.test/page", 8, 64 * 1024, 16 * 1024,
              1000, NULL, &import_session, &import_stats));
    lxb_dom_node_t *import_card = find_id(
        lxb_dom_interface_node(import_document.html), "import-card");
    ComputedStyle import_card_style = style_for_node(
        &import_sheet, import_card, NULL);
    CHECK(import_card != NULL && import_stats.discovered == 5
          && import_stats.attempted == 3 && import_stats.loaded == 3
          && import_stats.cache_hits == 3
          && import_stats.imports_discovered == 4
          && import_stats.imports_loaded == 2
          && import_stats.imports_skipped_conditions == 2
          && import_stats.imports_skipped_depth == 0
          && import_card_style.display == DISPLAY_BLOCK
          && import_card_style.color == 0x246813
          && import_card_style.has_background
          && import_card_style.background == 0xdce9f7
          && import_card_style.border.left == 3
          && stylesheet_border_color(
                 &import_sheet, &import_card_style,
                 STYLE_BORDER_LEFT, NULL) == 0x315780);
    static const char repeated_minimum_pass[] =
        "(min-width:20em) and (min-width:29em)";
    static const char repeated_minimum_fail[] =
        "(min-width:20em) and (min-width:40.0625em)";
    static const char repeated_maximum_pass[] =
        "(max-width:40em) and (max-width:30em)";
    static const char repeated_maximum_fail[] =
        "(max-width:40em) and (max-width:20em)";
    static const char repeated_height_fail[] =
        "(min-height:10em) and (min-height:20em)";
    static const char responsive_geometry_pass[] =
        "(max-device-width:480px) and (orientation:landscape) and "
        "(min-aspect-ratio:16/10)";
    static const char responsive_geometry_fail[] =
        "(max-aspect-ratio:4/3)";
    static const char tailwind_desktop_breakpoint[] =
        "(min-width:64rem)";
    CHECK(stylesheet_media_matches(
              &import_sheet, repeated_minimum_pass,
              strlen(repeated_minimum_pass))
          && !stylesheet_media_matches(
              &import_sheet, repeated_minimum_fail,
              strlen(repeated_minimum_fail))
          && stylesheet_media_matches(
              &import_sheet, repeated_maximum_pass,
              strlen(repeated_maximum_pass))
          && !stylesheet_media_matches(
              &import_sheet, repeated_maximum_fail,
              strlen(repeated_maximum_fail))
          && !stylesheet_media_matches(
              &import_sheet, repeated_height_fail,
              strlen(repeated_height_fail))
          && stylesheet_media_matches(
              &import_sheet, responsive_geometry_pass,
              strlen(responsive_geometry_pass))
          && !stylesheet_media_matches(
              &import_sheet, responsive_geometry_fail,
              strlen(responsive_geometry_fail))
          && !stylesheet_media_matches(
              &import_sheet, tailwind_desktop_breakpoint,
              strlen(tailwind_desktop_breakpoint))
          && style_parse_length(&import_sheet, "10vmin", 6, -1, NULL) == 27
          && style_parse_length(&import_sheet, "10vmax", 6, -1, NULL) == 48
          && style_parse_length(&import_sheet, "10dvw", 5, -1, NULL) == 48
          && stylesheet_media_matches(
              &import_sheet, "(device-width:480px)",
              sizeof("(device-width:480px)") - 1)
          && !stylesheet_media_matches(
              &import_sheet, "(width:479px)", 13));
    stylesheet_destroy(&import_sheet);
    document_destroy(&import_document);
    browser_session_destroy(&import_session);
    CHECK(budget.current == 0);

    puts("test: layered utility breakpoints preserve mobile display");
    PocDocument utility_document;
    Stylesheet utility_sheet;
    CHECK(document_parse(
              &utility_document, &budget,
              "<!doctype html><div id=mobile-wordmark "
              "class='hidden lg:flex'>WORDMARK</div>",
              strlen("<!doctype html><div id=mobile-wordmark "
                     "class='hidden lg:flex'>WORDMARK</div>"), 17)
          && stylesheet_build(&utility_sheet, &budget,
                              &utility_document, 480));
    lxb_dom_node_t *mobile_wordmark = find_id(
        lxb_dom_interface_node(utility_document.html), "mobile-wordmark");
    CHECK(mobile_wordmark != NULL
          && stylesheet_add_css(
              &utility_sheet,
              "@layer utilities{.hidden{display:none}"
              "@media(min-width:64rem){.lg\\:flex{display:flex}}",
              strlen("@layer utilities{.hidden{display:none}"
                     "@media(min-width:64rem){.lg\\:flex{display:flex}}")));
    ComputedStyle mobile_wordmark_style = style_for_node(
        &utility_sheet, mobile_wordmark, NULL);
    CHECK(mobile_wordmark_style.display == DISPLAY_NONE);
    stylesheet_destroy(&utility_sheet);
    document_destroy(&utility_document);
    CHECK(budget.current == 0);

    puts("test: large generated stylesheets retain bounded sampled rules");
    static const char split_css[] =
        ".head{padding-top:1px}.unused{padding-left:4px}"
        ":where(.absent-helper){margin-top:9px}"
        ".middle\\:wide{padding-right:2px}"
        ":root{--late-pad:6px}h1{padding-left:var(--late-pad)}"
        ".tail{padding-bottom:3px}";
    PocDocument split_document;
    Stylesheet split_sheet;
    CHECK(document_parse(
              &split_document, &budget,
              "<!doctype html><h1 id=heading>Heading</h1>"
              "<div id=split class='head middle:wide tail'></div>",
              strlen("<!doctype html><h1 id=heading>Heading</h1>"
                     "<div id=split class='head middle:wide tail'></div>"), 17)
          && stylesheet_build(&split_sheet, &budget, &split_document, 480));
    size_t split_start = split_sheet.count;
    uint32_t split_bloom[64] = {0};
    static const unsigned char middle_token[] = "middle:wide";
    uint32_t middle_hash = UINT32_C(2166136261) ^ '.';
    for (size_t i = 0; i < sizeof(middle_token) - 1u; i++) {
        middle_hash ^= middle_token[i];
        middle_hash *= UINT32_C(16777619);
    }
    uint32_t middle_rotated = (middle_hash << 13) | (middle_hash >> 19);
    size_t middle_first = (size_t) middle_hash & (64u * 32u - 1u);
    size_t middle_second = (size_t) (
        middle_rotated ^ UINT32_C(0x9e3779b9))
        & (64u * 32u - 1u);
    split_bloom[middle_first / 32u] |=
        UINT32_C(1) << (middle_first & 31u);
    split_bloom[middle_second / 32u] |=
        UINT32_C(1) << (middle_second & 31u);
    static const unsigned char heading_token[] = "h1";
    uint32_t heading_hash = UINT32_C(2166136261) ^ 't';
    for (size_t i = 0; i < sizeof(heading_token) - 1u; i++) {
        heading_hash ^= heading_token[i];
        heading_hash *= UINT32_C(16777619);
    }
    uint32_t heading_rotated = (heading_hash << 13) | (heading_hash >> 19);
    size_t heading_first = (size_t) heading_hash & (64u * 32u - 1u);
    size_t heading_second = (size_t) (
        heading_rotated ^ UINT32_C(0x9e3779b9))
        & (64u * 32u - 1u);
    split_bloom[heading_first / 32u] |=
        UINT32_C(1) << (heading_first & 31u);
    split_bloom[heading_second / 32u] |=
        UINT32_C(1) << (heading_second & 31u);
    StyleSourceOptions split_source = {
        .rule_head_limit_end = split_start + 1u,
        .rule_relevant_limit_end = split_start + 4u,
        .rule_limit_end = split_start + 5u,
        .rule_token_bloom = split_bloom,
        .rule_token_bloom_words = 64u,
        .rule_tail_begin = strstr(split_css, ".tail")
    };
    CHECK(split_source.rule_tail_begin != NULL
          && stylesheet_add_css_from_context(
                 &split_sheet, split_css, sizeof(split_css) - 1u, NULL, NULL,
                 &split_source)
          && !style_source_options_active(&split_sheet.source));
    lxb_dom_node_t *split = find_id(
        lxb_dom_interface_node(split_document.html), "split");
    lxb_dom_node_t *heading = find_id(
        lxb_dom_interface_node(split_document.html), "heading");
    ComputedStyle split_style = style_for_node(&split_sheet, split, NULL);
    ComputedStyle heading_style = style_for_node(
        &split_sheet, heading, NULL);
    CHECK(split != NULL && heading != NULL);
    CHECK(split_style.padding.top == 1
          && split_style.padding.left == 0
          && split_style.padding.right == 2
          && split_style.padding.bottom == 3);
    CHECK(heading_style.padding.left == 6);
    CHECK(split_sheet.count == split_start + 4u
          && split_sheet.diagnostic_selector_drops >= 1u);
    stylesheet_destroy(&split_sheet);
    document_destroy(&split_document);
    CHECK(budget.current == 0);

    puts("test: large stylesheets keep DOM-relevant rules past 256");
    {
        /* itch.io and reuters.com ship 640-770 KB sheets. Below the first
           screen, the rules sizing their inline SVG icons (and hiding a
           banner at mobile widths) sat after more than 256 other rules that
           also match the page, and were dropped although the sheet's rule
           ceiling was far from spent: the icons drew 300 px wide. */
        enum { FILLER = 520, RELEVANT = 300 };
        size_t page_capacity = 64u * 1024u;
        char *page = budget_malloc(&budget, page_capacity);
        size_t css_capacity = 600u * 1024u;
        unsigned char *css = budget_malloc(&budget, css_capacity);
        CHECK(page != NULL && css != NULL);
        size_t page_length = (size_t) snprintf(
            page, page_capacity,
            "<!doctype html><link rel=stylesheet href=/big.css><body>");
        /* Push every relevant element past the 512-node first-screen
           census so only the whole-document census can admit its rules. */
        for (int i = 0; i < FILLER; i++) {
            page_length += (size_t) snprintf(
                page + page_length, page_capacity - page_length, "<i></i>");
        }
        for (int i = 0; i < RELEVANT; i++) {
            page_length += (size_t) snprintf(
                page + page_length, page_capacity - page_length,
                "<b class=r%d></b>", i);
        }
        page_length += (size_t) snprintf(
            page + page_length, page_capacity - page_length,
            "<svg id=big-icon class=icon viewBox='0 0 21 21'></svg>"
            "</body>");
        CHECK(page_length < page_capacity);
        size_t css_length = 0;
        for (int i = 0; i < 512; i++) {
            css_length += (size_t) snprintf(
                (char *) css + css_length, css_capacity - css_length,
                ".head-%d{color:red}", i);
        }
        for (int i = 0; i < RELEVANT; i++) {
            css_length += (size_t) snprintf(
                (char *) css + css_length, css_capacity - css_length,
                ".r%d{padding-top:1px}", i);
        }
        css_length += (size_t) snprintf(
            (char *) css + css_length, css_capacity - css_length,
            ".icon{width:21px;height:21px}/*");
        /* A comment pads the source over the 512 KiB large-sheet
           threshold; the 5% tail allowance lands inside it. */
        while (css_length < 560u * 1024u) css[css_length++] = 'x';
        css_length += (size_t) snprintf(
            (char *) css + css_length, css_capacity - css_length, "*/");
        PocDocument big_document;
        Stylesheet big_sheet;
        static BrowserSession big_session;
        ExternalStylesheetStats big_stats;
        CHECK(document_parse(&big_document, &budget, page, page_length, 512)
              && stylesheet_build(&big_sheet, &budget, &big_document, 480)
              && browser_session_init(&big_session, &budget, 1024 * 1024)
              && test_cache_put_stylesheet(
                  &big_session, "https://big-sheet.test/big.css",
                  css, css_length, NULL)
              && stylesheets_load_external(
                  &big_document, &big_sheet, &budget,
                  "https://big-sheet.test/page", 8, 1024 * 1024,
                  1024 * 1024, 1000, NULL, &big_session, &big_stats));
        lxb_dom_node_t *icon = find_id(
            lxb_dom_interface_node(big_document.html), "big-icon");
        ComputedStyle icon_style = style_for_node(&big_sheet, icon, NULL);
        CHECK(icon != NULL && big_stats.loaded == 1);
        CHECK(icon_style.has_width && icon_style.width == 21
              && icon_style.has_height && icon_style.height == 21);
        /* The head's 512 absent selectors stay admitted, the sheet stays
           bounded, and nothing else past the head was taken. */
        CHECK(big_sheet.count <= 512u + RELEVANT + 1u
              && big_sheet.count >= 512u + RELEVANT);
        stylesheet_destroy(&big_sheet);
        document_destroy(&big_document);
        browser_session_destroy(&big_session);
        budget_free(&budget, css);
        budget_free(&budget, page);
        CHECK(budget.current == 0);
    }

    puts("test: an empty media query list matches all");
    {
        /* Media Queries 4 section 2.1. Stitches (washingtonpost.com) wraps
           its theme custom properties and component sizes in `@media{`. */
        static const char empty_media_page[] =
            "<!doctype html><style>--sxs{--sxs:0 t}"
            "@media{:root,.t{--icon:20px}.b{padding-left:7px}}"
            "@media   {.c{padding-right:5px}}"
            ".a{width:var(--icon);height:var(--icon)}</style>"
            "<body><svg id=empty-media-icon class='a b c' "
            "viewBox='0 0 16 16'></svg></body>";
        PocDocument empty_media_document;
        Stylesheet empty_media_sheet;
        CHECK(document_parse(&empty_media_document, &budget,
                             empty_media_page, strlen(empty_media_page), 17)
              && stylesheet_build(&empty_media_sheet, &budget,
                                  &empty_media_document, 480));
        lxb_dom_node_t *icon = find_id(
            lxb_dom_interface_node(empty_media_document.html),
            "empty-media-icon");
        ComputedStyle icon_style = style_for_node(
            &empty_media_sheet, icon, NULL);
        CHECK(icon != NULL && icon_style.has_width && icon_style.width == 20
              && icon_style.has_height && icon_style.height == 20
              && icon_style.padding.left == 7
              && icon_style.padding.right == 5);
        CHECK(stylesheet_media_matches(&empty_media_sheet, "", 0)
              && stylesheet_media_matches(&empty_media_sheet, "  ", 2)
              && !stylesheet_media_matches(&empty_media_sheet, "print", 5));
        stylesheet_destroy(&empty_media_sheet);
        document_destroy(&empty_media_document);
        CHECK(budget.current == 0);
    }

    puts("test: bounded selector admission retains attribute-only rules");
    PocDocument attribute_document;
    Stylesheet attribute_sheet;
    CHECK(document_parse(
              &attribute_document, &budget,
              "<!doctype html><div id=attribute data-probe></div>",
              strlen("<!doctype html><div id=attribute data-probe></div>"),
              17)
          && stylesheet_build(
                 &attribute_sheet, &budget, &attribute_document, 480));
    size_t attribute_start = attribute_sheet.count;
    uint32_t empty_bloom[2] = {0};
    StyleSourceOptions attribute_source = {
        .rule_head_limit_end = attribute_start,
        .rule_relevant_limit_end = attribute_start + 1u,
        .rule_limit_end = attribute_start + 1u,
        .rule_token_bloom = empty_bloom,
        .rule_token_bloom_words = 2u
    };
    CHECK(stylesheet_add_css_from_context(
              &attribute_sheet, "[data-probe]{padding-left:11px}",
              strlen("[data-probe]{padding-left:11px}"), NULL, NULL,
              &attribute_source));
    lxb_dom_node_t *attribute = find_id(
        lxb_dom_interface_node(attribute_document.html), "attribute");
    ComputedStyle attribute_style = style_for_node(
        &attribute_sheet, attribute, NULL);
    CHECK(attribute != NULL
          && attribute_sheet.count == attribute_start + 1u
          && attribute_style.padding.left == 11);
    stylesheet_destroy(&attribute_sheet);
    document_destroy(&attribute_document);
    CHECK(budget.current == 0);

    puts("test: exhausted author realm reveals unresolved component light DOM");
    PocDocument component_document;
    Stylesheet component_sheet;
    CHECK(document_parse(
              &component_document, &budget,
              "<!doctype html><site-header><site-brand id=brand>Brand"
              "</site-brand><app-menu id=menu>Navigation"
              "</app-menu></site-header><app-shell id=shell>Readable fallback"
              "</app-shell>",
              strlen("<!doctype html><site-header><site-brand id=brand>Brand"
                     "</site-brand><app-menu id=menu>Navigation"
                     "</app-menu></site-header><app-shell id=shell>"
                     "Readable fallback</app-shell>"), 17)
          && stylesheet_build(&component_sheet, &budget,
                              &component_document, 480)
          && stylesheet_add_css(
              &component_sheet,
              "app-shell:not(:defined){visibility:hidden;opacity:0}"
              "app-shell:defined{visibility:visible;opacity:1}"
              "site-brand:not(:defined){visibility:hidden}"
              "app-menu:not(:defined){visibility:hidden}",
              strlen("app-shell:not(:defined){visibility:hidden;opacity:0}"
                     "app-shell:defined{visibility:visible;opacity:1}"
                     "site-brand:not(:defined){visibility:hidden}"
                     "app-menu:not(:defined){visibility:hidden}")));
    lxb_dom_node_t *component_shell = find_id(
        lxb_dom_interface_node(component_document.html), "shell");
    lxb_dom_node_t *component_menu = find_id(
        lxb_dom_interface_node(component_document.html), "menu");
    lxb_dom_node_t *component_brand = find_id(
        lxb_dom_interface_node(component_document.html), "brand");
    ComputedStyle unresolved_component = style_for_node(
        &component_sheet, component_shell, NULL);
    CHECK(component_shell != NULL && unresolved_component.visibility_hidden
          && unresolved_component.opacity == 0);
    uint64_t component_generation = component_sheet.build_generation;
    stylesheet_enable_static_custom_element_fallback(&component_sheet);
    ComputedStyle fallback_component = style_for_node(
        &component_sheet, component_shell, NULL);
    ComputedStyle fallback_menu = style_for_node(
        &component_sheet, component_menu, NULL);
    ComputedStyle fallback_brand = style_for_node(
        &component_sheet, component_brand, NULL);
    CHECK(component_sheet.static_custom_element_fallback
          && component_sheet.build_generation != component_generation
          && !fallback_component.visibility_hidden
          && fallback_component.opacity == 255
          && !fallback_brand.visibility_hidden
          && fallback_menu.visibility_hidden);
    stylesheet_destroy(&component_sheet);
    document_destroy(&component_document);
    CHECK(budget.current == 0);

    puts("test: exhausted author realm reveals only the staged first frame");
    static const char staged_content_page[] =
        "<!doctype html><style>.opacity-0{opacity:0}.slide{position:absolute;"
        "opacity:0}img{opacity:0}#modal{position:fixed;z-index:4}</style>"
        "<body><h1 id=heading class=opacity-0>Server title</h1>"
        "<div id=intro style='position:absolute;opacity:0'>"
        "<h2 class=opacity-0>Intro title</h2></div>"
        "<div id=deck><section id=first class=slide><img id=poster></section>"
        "<section id=later class=slide>Later</section></div>"
        "<div id=modal class=opacity-0>Dialog</div>"
        "<p id=hidden class=opacity-0 aria-hidden=true>Hidden</p></body>";
    PocDocument staged_content_document;
    Stylesheet staged_content_sheet;
    CHECK(document_parse(&staged_content_document, &budget,
                         staged_content_page,
                         strlen(staged_content_page), 18)
          && stylesheet_build(&staged_content_sheet, &budget,
                              &staged_content_document, 480));
    lxb_dom_node_t *staged_heading = find_id(
        lxb_dom_interface_node(staged_content_document.html), "heading");
    lxb_dom_node_t *staged_first = find_id(
        lxb_dom_interface_node(staged_content_document.html), "first");
    lxb_dom_node_t *staged_intro = find_id(
        lxb_dom_interface_node(staged_content_document.html), "intro");
    lxb_dom_node_t *staged_later = find_id(
        lxb_dom_interface_node(staged_content_document.html), "later");
    lxb_dom_node_t *staged_poster = find_id(
        lxb_dom_interface_node(staged_content_document.html), "poster");
    lxb_dom_node_t *staged_modal = find_id(
        lxb_dom_interface_node(staged_content_document.html), "modal");
    lxb_dom_node_t *staged_hidden = find_id(
        lxb_dom_interface_node(staged_content_document.html), "hidden");
    stylesheet_enable_static_custom_element_fallback(&staged_content_sheet);
    ComputedStyle revealed_heading = style_for_node(
        &staged_content_sheet, staged_heading, NULL);
    ComputedStyle revealed_first = style_for_node(
        &staged_content_sheet, staged_first, NULL);
    ComputedStyle revealed_intro = style_for_node(
        &staged_content_sheet, staged_intro, NULL);
    ComputedStyle retained_later = style_for_node(
        &staged_content_sheet, staged_later, NULL);
    ComputedStyle revealed_poster = style_for_node(
        &staged_content_sheet, staged_poster, &revealed_first);
    ComputedStyle retained_modal = style_for_node(
        &staged_content_sheet, staged_modal, NULL);
    ComputedStyle retained_hidden = style_for_node(
        &staged_content_sheet, staged_hidden, NULL);
    CHECK(revealed_heading.opacity == 255
          && revealed_intro.opacity == 255
          && revealed_first.opacity == 0
          && revealed_poster.opacity == 0
          && retained_later.opacity == 0
          && retained_modal.opacity == 0
          && retained_hidden.opacity == 0);
    stylesheet_destroy(&staged_content_sheet);
    document_destroy(&staged_content_document);
    CHECK(budget.current == 0);

    puts("test: failed bootstrap reveals a text-rich staged body only");
    static const char staged_body_page[] =
        "<!doctype html><style>html{visibility:hidden}body{display:none;opacity:0}</style><body>"
        "<header><h1>Published server heading</h1></header><main><p>"
        "This complete server-rendered introduction remains useful when the "
        "optional bootstrap cannot add its ready class. It contains enough "
        "ordinary prose to distinguish a page shell from an empty loader."
        "</p></main><aside id=staged-dialog style='display:none'>"
        "<h2>Closed dialog must stay hidden</h2></aside></body>";
    PocDocument staged_body_document;
    Stylesheet staged_body_sheet;
    CHECK(document_parse(&staged_body_document, &budget, staged_body_page,
                         strlen(staged_body_page), 18)
          && stylesheet_build(&staged_body_sheet, &budget,
                              &staged_body_document, 480));
    lxb_dom_node_t *staged_body = document_body_node(&staged_body_document);
    lxb_dom_node_t *staged_dialog = find_id(
        lxb_dom_interface_node(staged_body_document.html), "staged-dialog");
    ComputedStyle staged_body_before = style_for_node(
        &staged_body_sheet, staged_body, NULL);
    lxb_dom_node_t *staged_html = staged_body == NULL
        ? NULL : staged_body->parent;
    ComputedStyle staged_html_before = style_for_node(
        &staged_body_sheet, staged_html, NULL);
    CHECK(staged_body_before.display == DISPLAY_NONE
          && staged_body_before.opacity == 0
          && staged_html_before.visibility_hidden);
    stylesheet_enable_static_custom_element_fallback(&staged_body_sheet);
    ComputedStyle staged_html_after = style_for_node(
        &staged_body_sheet, staged_html, NULL);
    ComputedStyle staged_body_after = style_for_node(
        &staged_body_sheet, staged_body, NULL);
    CHECK(staged_html_after.display == DISPLAY_BLOCK
          && !staged_html_after.hidden
          && !staged_html_after.visibility_hidden
          && staged_body_after.display == DISPLAY_BLOCK
          && !staged_body_after.hidden
          && !staged_body_after.visibility_hidden
          && staged_body_after.opacity == 255
          && staged_dialog != NULL
          && style_for_node(
                 &staged_body_sheet, staged_dialog, &staged_body_after).display
                 == DISPLAY_NONE);
    stylesheet_destroy(&staged_body_sheet);
    document_destroy(&staged_body_document);
    CHECK(budget.current == 0);

    puts("test: staged root recovery respects a bare hidden body");
    static const char bare_hidden_body_page[] =
        "<!doctype html><body hidden><main>"
        "<h1>Explicitly hidden server document</h1><p>"
        "This complete text-rich document deliberately uses the boolean hidden "
        "attribute on its body, so static script fallback must preserve that "
        "authored state even though the attribute has no explicit value."
        "</p></main></body>";
    PocDocument bare_hidden_body_document;
    Stylesheet bare_hidden_body_sheet;
    CHECK(document_parse(
              &bare_hidden_body_document, &budget, bare_hidden_body_page,
              strlen(bare_hidden_body_page), 12u)
          && stylesheet_build(
              &bare_hidden_body_sheet, &budget,
              &bare_hidden_body_document, 480));
    lxb_dom_node_t *bare_hidden_body = document_body_node(
        &bare_hidden_body_document);
    stylesheet_enable_static_custom_element_fallback(
        &bare_hidden_body_sheet);
    ComputedStyle bare_hidden_body_style = style_for_node(
        &bare_hidden_body_sheet, bare_hidden_body, NULL);
    CHECK(bare_hidden_body != NULL
          && lxb_dom_element_has_attribute(
                 lxb_dom_interface_element(bare_hidden_body),
                 (const lxb_char_t *) "hidden", 6u)
          && bare_hidden_body_style.display == DISPLAY_NONE);
    stylesheet_destroy(&bare_hidden_body_sheet);
    document_destroy(&bare_hidden_body_document);
    CHECK(budget.current == 0);

    puts("test: staged root recovery preserves geometry hiding");
    static const char transformed_body_page[] =
        "<!doctype html><style>body{display:none;transform:scale(0)}"
        "</style><body><main><h1>Geometry-hidden document</h1><p>"
        "This otherwise readable server document deliberately carries an "
        "independent zero-scale transform which static recovery must not "
        "erase merely because the same root also uses display none."
        "</p></main></body>";
    PocDocument transformed_body_document;
    Stylesheet transformed_body_sheet;
    CHECK(document_parse(
              &transformed_body_document, &budget, transformed_body_page,
              strlen(transformed_body_page), 16u)
          && stylesheet_build(
              &transformed_body_sheet, &budget,
              &transformed_body_document, 480));
    lxb_dom_node_t *transformed_body = document_body_node(
        &transformed_body_document);
    stylesheet_enable_static_custom_element_fallback(
        &transformed_body_sheet);
    ComputedStyle transformed_body_style = style_for_node(
        &transformed_body_sheet, transformed_body, NULL);
    if (!(transformed_body_style.display == DISPLAY_NONE
          && transformed_body_style.transform_hides
          && transformed_body_style.has_transform
          && transformed_body_style.transform_scale_q14 == 0)) {
        fprintf(stderr,
                "staged geometry display=%d hidden=%d transform=%d scale=%u\n",
                transformed_body_style.display,
                transformed_body_style.transform_hides,
                transformed_body_style.has_transform,
                transformed_body_style.transform_scale_q14);
    }
    CHECK(transformed_body_style.display == DISPLAY_NONE
          && transformed_body_style.transform_hides
          && transformed_body_style.has_transform
          && transformed_body_style.transform_scale_q14 == 0);
    stylesheet_destroy(&transformed_body_sheet);
    document_destroy(&transformed_body_document);
    CHECK(budget.current == 0);

    puts("test: staged root recovery skips a large document head");
    const size_t staged_head_capacity = 48u * 1024u;
    char *staged_head_page = malloc(staged_head_capacity);
    CHECK(staged_head_page != NULL);
    size_t staged_head_used = (size_t) snprintf(
        staged_head_page, staged_head_capacity,
        "<!doctype html><style>html{display:none}</style><head>");
    for (size_t i = 0; i < 600u; i++) {
        int wrote = snprintf(
            staged_head_page + staged_head_used,
            staged_head_capacity - staged_head_used,
            "<meta name='fixture-%zu' content='bounded'>", i);
        CHECK(wrote > 0 && (size_t) wrote
              < staged_head_capacity - staged_head_used);
        staged_head_used += (size_t) wrote;
    }
    int staged_head_tail = snprintf(
        staged_head_page + staged_head_used,
        staged_head_capacity - staged_head_used,
        "</head><body><main><h1>Useful body after a large head</h1>"
        "<p>This complete server-rendered body must remain discoverable even "
        "when hundreds of metadata nodes precede it in the document head. "
        "The fallback scan skips that non-rendered subtree without growing "
        "its fixed work bound.</p></main></body>");
    CHECK(staged_head_tail > 0 && (size_t) staged_head_tail
          < staged_head_capacity - staged_head_used);
    staged_head_used += (size_t) staged_head_tail;
    PocDocument staged_head_document;
    Stylesheet staged_head_sheet;
    CHECK(document_parse(&staged_head_document, &budget, staged_head_page,
                         staged_head_used, 1024u)
          && stylesheet_build(&staged_head_sheet, &budget,
                              &staged_head_document, 480));
    lxb_dom_node_t *staged_head_body = document_body_node(
        &staged_head_document);
    lxb_dom_node_t *staged_head_html = staged_head_body == NULL
        ? NULL : staged_head_body->parent;
    CHECK(style_for_node(
              &staged_head_sheet, staged_head_html, NULL).display
              == DISPLAY_NONE);
    stylesheet_enable_static_custom_element_fallback(&staged_head_sheet);
    CHECK(style_for_node(
              &staged_head_sheet, staged_head_html, NULL).display
              == DISPLAY_BLOCK);
    stylesheet_destroy(&staged_head_sheet);
    document_destroy(&staged_head_document);
    free(staged_head_page);
    CHECK(budget.current == 0);

    puts("test: escaped CSS identifiers match literal DOM tokens");
    static const char escaped_identifier_page[] =
        "<!doctype html><style>div{padding-top:19px}"
        ".govuk-\\!-padding-top-0{padding-top:0}"
        "#escaped\\!id{margin-left:7px}"
        ".bg-\\[url\\(\\'https\\:\\/\\/example\\.com\\/a\\.png\\'\\)\\]"
        "{background-image:url(https://example.com/a.png)}"
        ".py-1\\.5{padding-top:.375rem;padding-bottom:.375rem}"
        ".rounded-\\[100px\\]{border-radius:100px}"
        ".outline{outline-style:solid}"
        ".outline-2{outline-width:2px}"
        ".outline-\\[rgb\\(70_31_140\\/60\\%\\)\\]"
        "{outline-color:rgb(70 31 140/60%)}"
        ".w-\\[clamp\\(min\\(250px\\,100\\%\\)\\,62svw\\,440px\\)\\]"
        "{width:clamp(min(250px,100%),62svw,440px)}"
        ".escaped-content:before{--tw-content:\\\"\\\";"
        "content:var(--tw-content)}"
        ".suffix-survives{height:19px}</style><body>"
        "<div id='escaped!id' class='govuk-!-padding-top-0'>ESCAPED</div>"
        "<div id='utility-pill' class='py-1.5 rounded-[100px] outline "
        "outline-2 outline-[rgb(70_31_140/60%)]'>SEARCH</div>"
        "<div id='escaped-comma' "
        "class='w-[clamp(min(250px,100%),62svw,440px)]'></div>"
        "<div id='escaped-suffix' class='suffix-survives'></div>"
        "</body>";
    PocDocument escaped_identifier_document;
    Stylesheet escaped_identifier_sheet;
    CHECK(document_parse(&escaped_identifier_document, &budget,
                         escaped_identifier_page,
                         strlen(escaped_identifier_page), 17)
          && stylesheet_build(&escaped_identifier_sheet, &budget,
                              &escaped_identifier_document, 480));
    lxb_dom_node_t *escaped_identifier = find_id(
        lxb_dom_interface_node(escaped_identifier_document.html),
        "escaped!id");
    lxb_dom_node_t *utility_pill = find_id(
        lxb_dom_interface_node(escaped_identifier_document.html),
        "utility-pill");
    lxb_dom_node_t *escaped_comma = find_id(
        lxb_dom_interface_node(escaped_identifier_document.html),
        "escaped-comma");
    lxb_dom_node_t *escaped_suffix = find_id(
        lxb_dom_interface_node(escaped_identifier_document.html),
        "escaped-suffix");
    ComputedStyle escaped_identifier_style = style_for_node(
        &escaped_identifier_sheet, escaped_identifier, NULL);
    ComputedStyle utility_pill_style = style_for_node(
        &escaped_identifier_sheet, utility_pill, NULL);
    ComputedStyle escaped_comma_style = style_for_node(
        &escaped_identifier_sheet, escaped_comma, NULL);
    ComputedStyle escaped_suffix_style = style_for_node(
        &escaped_identifier_sheet, escaped_suffix, NULL);
    int escaped_comma_width = 0;
    CHECK(escaped_identifier != NULL
          && escaped_identifier_style.padding.top == 0
          && escaped_identifier_style.margin.left == 7);
    CHECK(utility_pill != NULL);
    CHECK(utility_pill_style.padding.top == 6);
    CHECK(utility_pill_style.padding.bottom == 6);
    CHECK(style_border_radius_corner(
              stylesheet_border_radius_code(
                  &escaped_identifier_sheet, &utility_pill_style), 0) == 100);
    CHECK(computed_style_outline_width(&utility_pill_style) == 2);
    CHECK(computed_style_outline_style(&utility_pill_style)
          == STYLE_OUTLINE_SOLID);
    CHECK(utility_pill_style.outline_color == 0x461f8c);
    CHECK(utility_pill_style.outline_alpha == 153);
    CHECK(escaped_comma != NULL && escaped_comma_style.has_width
          && style_length_resolve(&escaped_identifier_sheet,
                                  escaped_comma_style.width, 480,
                                  &escaped_comma_width)
          && escaped_comma_width == 298);
    CHECK(escaped_suffix != NULL && escaped_suffix_style.has_height
          && escaped_suffix_style.height == 19);
    stylesheet_destroy(&escaped_identifier_sheet);
    document_destroy(&escaped_identifier_document);
    CHECK(budget.current == 0);

    puts("test: live DOM bridge and batched relayout");
    static const char mutation_page[] =
        "<!doctype html><title>Mutation</title>"
        "<style>#root{place-items:center end;place-content:end center;flex-direction:row-reverse;flex-wrap:wrap-reverse;margin:auto}#added{display:block;color:#123456;align-self:baseline;align-content:space-around;order:-7;min-width:20%;max-width:80%;min-height:25%;max-height:75%}</style>"
        "<body><div id=root class=outer>OLD</div><script>"
        "const stream=new ReadableStream({start(controller){controller.close();}});"
        "stream.pipeThrough(new TextEncoderStream());"
        "const streamNames=Reflect.ownKeys(ReadableStream.prototype).map(String).sort().join(','),streamOk=typeof ReadableStream.prototype.pipeTo==='function'&&streamNames==='Symbol(Symbol.asyncIterator),Symbol(Symbol.toStringTag),cancel,constructor,getReader,locked,pipeThrough,pipeTo,tee,values'&&Object.prototype.toString.call(new ReadableStream({start(c){c.close()}}))==='[object ReadableStream]'&&Function.prototype.toString.call(ReadableStream).includes('[native code]')&&Function.prototype.toString.call(ReadableStream.prototype.getReader).includes('[native code]')&&typeof globalThis.__tilefinchCreateBufferedReadableByteStream==='undefined';"
        "const lockStream=new ReadableStream({start(controller){controller.close();}}),lockReader=lockStream.getReader();let secondReaderError='';try{lockStream.getReader();}catch(error){secondReaderError=error.name;}lockReader.releaseLock();const cancelResponse=new Response('cancel');cancelResponse.body.cancel();const streamStateOk=secondReaderError==='TypeError'&&!lockStream.locked&&cancelResponse.bodyUsed;"
        "localStorage.setItem('theme','dark');"
        "localStorage.alpha='one';localStorage.setItem('beta','two');"
        "document.body.setAttribute('data-storage-manager',navigator.storage instanceof StorageManager&&typeof navigator.storage.estimate==='function'?'opaque':'bad');"
        "document.body.setAttribute('data-keyboard',navigator.keyboard instanceof Keyboard&&navigator.keyboard===navigator.keyboard&&Object.prototype.toString.call(navigator.keyboard)==='[object Keyboard]'?'empty':'bad');"
        "Promise.all([navigator.getBattery(),isSecureContext?navigator.gpu.requestAdapter():Promise.resolve(null)]).then(values=>{const battery=values[0],ok=battery instanceof BatteryManager&&battery instanceof EventTarget&&battery.charging===true&&battery.chargingTime===0&&battery.dischargingTime===Infinity&&battery.level===1&&values[1]===null&&navigator.connection instanceof NetworkInformation&&navigator.connection instanceof EventTarget&&navigator.connection.type==='wifi'&&navigator.connection.downlinkMax===11&&navigator.connection.effectiveType==='3g'&&navigator.connection.rtt===300&&navigator.connection.downlink===1.5&&navigator.connection.saveData===false;document.body.setAttribute('data-platform-status',ok?'honest':'bad');});"
        "const storageKeys=[];for(let i=0;i<localStorage.length;i++)"
        "storageKeys.push(localStorage.key(i));"
        "const storageEnumerable=Object.keys(localStorage),storageOk="
        "localStorage.alpha==='one'&&localStorage.getItem('alpha')==='one'"
        "&&localStorage.length===3&&storageKeys.includes('theme')"
        "&&storageKeys.includes('alpha')&&storageKeys.includes('beta')"
        "&&storageEnumerable.includes('alpha')"
        "&&storageEnumerable.includes('beta')"
        "&&!storageEnumerable.includes('getItem')"
        "&&localStorage instanceof Storage;delete localStorage.alpha;"
        "localStorage.removeItem('beta');"
        "const readonlyEvent=new Event('original'),eventReadonlyBefore=[readonlyEvent.type,readonlyEvent.bubbles,readonlyEvent.cancelable,readonlyEvent.composed,readonlyEvent.defaultPrevented].join(',');readonlyEvent.type='forged';readonlyEvent.bubbles=true;readonlyEvent.cancelable=true;readonlyEvent.composed=true;readonlyEvent.defaultPrevented=true;const eventReadonlyOk=eventReadonlyBefore==='original,false,false,false,false'&&[readonlyEvent.type,readonlyEvent.bubbles,readonlyEvent.cancelable,readonlyEvent.composed,readonlyEvent.defaultPrevented].join(',')===eventReadonlyBefore;readonlyEvent.initEvent('initialized',true,true);readonlyEvent.preventDefault();const eventInitOk=readonlyEvent.type==='initialized'&&readonlyEvent.bubbles&&readonlyEvent.cancelable&&readonlyEvent.defaultPrevented;"
        "const startupOk=eventReadonlyOk&&eventInitOk&&matchMedia('(max-width:480px)').matches&&matchMedia('(orientation:landscape) and (hover:none) and (pointer:coarse)').matches&&!matchMedia('(min-width:481px)').matches&&screen.orientation.type==='landscape-primary'&&screen.orientation.angle===0&&'oninput' in document&&'onclick' in document.createElement('button')&&document.hasFocus()===true;"
        "const randomBytes=crypto.getRandomValues(new Uint8Array(32));"
        "performance.mark('startup');const heapMemory=performance.memory,heapMemoryProto=Object.getPrototypeOf(heapMemory),perfOk=performance.getEntriesByName('startup').length===1&&PerformanceObserver.supportedEntryTypes.includes('resource')&&Object.prototype.toString.call(heapMemory)==='[object MemoryInfo]'&&heapMemory!==performance.memory&&Object.getOwnPropertyNames(heapMemory).length===0&&Object.getOwnPropertyNames(heapMemoryProto).join(',')==='totalJSHeapSize,usedJSHeapSize,jsHeapSizeLimit'&&heapMemory.constructor===Object&&Number.isFinite(heapMemory.jsHeapSizeLimit)&&Number.isFinite(heapMemory.totalJSHeapSize)&&Number.isFinite(heapMemory.usedJSHeapSize)&&heapMemory.jsHeapSizeLimit>=heapMemory.totalJSHeapSize&&heapMemory.totalJSHeapSize>=heapMemory.usedJSHeapSize&&heapMemory.usedJSHeapSize>0;"
        "const svg=document.createElementNS('http://www.w3.org/2000/svg','svg');"
        "const blob=new Blob(['PSP'],{type:'text/plain'});const blobURL=URL.createObjectURL(blob);const workerBlob=new Blob(['self.ready=true;'],{type:'text/javascript'});const workerURL=URL.createObjectURL(workerBlob);const worker=new Worker(workerURL);const builtinSource=Function.prototype.toString;let createObjectURLConstruct='',revokeObjectURLConstruct='',revokeSymbol='';try{Reflect.construct(URL.createObjectURL,[])}catch(error){createObjectURLConstruct=error.name}try{Reflect.construct(URL.revokeObjectURL,[])}catch(error){revokeObjectURLConstruct=error.name}try{URL.revokeObjectURL(Symbol())}catch(error){revokeSymbol=error.name}const blobURLStaticShapeOk=!Object.prototype.hasOwnProperty.call(URL.createObjectURL,'prototype')&&!Object.prototype.hasOwnProperty.call(URL.revokeObjectURL,'prototype')&&createObjectURLConstruct==='TypeError'&&revokeObjectURLConstruct==='TypeError'&&revokeSymbol==='TypeError';const blobOk=blob.size===3&&blob.type==='text/plain'&&Object.getOwnPropertyNames(blob).length===0&&blob._bytes===undefined&&blobURL.startsWith('blob:https://')&&worker instanceof Worker&&worker instanceof EventTarget&&Object.prototype.toString.call(worker)==='[object Worker]'&&Object.getPrototypeOf(Worker.prototype)===EventTarget.prototype&&Object.getOwnPropertyNames(worker).length===0&&Blob.name==='Blob'&&URL.createObjectURL.name==='createObjectURL'&&URL.revokeObjectURL.name==='revokeObjectURL'&&blobURLStaticShapeOk&&builtinSource.call(Blob).includes('[native code]')&&builtinSource.call(Blob.prototype.slice).includes('[native code]')&&builtinSource.call(MutationObserver).includes('[native code]')&&builtinSource.call(PerformanceObserver.prototype.observe).includes('[native code]')&&builtinSource.call(Worker).includes('[native code]')&&builtinSource.call(Worker.prototype.postMessage).includes('[native code]');worker.terminate();URL.revokeObjectURL(workerURL);URL.revokeObjectURL(blobURL);"
        "let revokeOmitted='';try{URL.revokeObjectURL()}catch(error){revokeOmitted=error.name}const blobURLUUID=/^blob:https:\\/\\/[^/]+\\/[0-9a-f]{8}-[0-9a-f]{4}-4[0-9a-f]{3}-[89ab][0-9a-f]{3}-[0-9a-f]{12}$/.test(blobURL)&&/^blob:https:\\/\\/[^/]+\\/[0-9a-f]{8}-[0-9a-f]{4}-4[0-9a-f]{3}-[89ab][0-9a-f]{3}-[0-9a-f]{12}$/.test(workerURL)&&blobURL!==workerURL&&revokeOmitted==='TypeError';"
        "const interfaceHost=document.createElement('div');document.body.appendChild(interfaceHost);const shadow=interfaceHost.attachShadow({mode:'closed'});shadow.innerHTML='<div id=shadow-probe><span class=child></span></div>';const shadowProbe=shadow.querySelector('#shadow-probe'),shadowMarkupOk=shadow.nodeType===Node.DOCUMENT_FRAGMENT_NODE&&shadow.host===interfaceHost&&shadowProbe!==null&&shadow.getElementById('shadow-probe')===shadowProbe&&shadowProbe.querySelector('.child')!==null&&document.getElementById('shadow-probe')===null;const openHost=document.createElement('div');document.body.appendChild(openHost);const openShadow=openHost.attachShadow({mode:'open'});openShadow.innerHTML='<div id=open-shadow-probe></div>';const openShadowProbe=openShadow.querySelector('#open-shadow-probe'),openShadowMarkupOk=openHost.shadowRoot===openShadow&&openShadowProbe!==null&&openShadow.getElementById('open-shadow-probe')===openShadowProbe&&document.getElementById('open-shadow-probe')===null;const frame=document.createElement('iframe');frame.id='shadow-frame';frame.style.cssText='width:300px;height:65px';frame.setAttribute('sandbox','allow-same-origin');shadow.appendChild(frame);const shadowFrameRect=frame.getBoundingClientRect(),shadowHostRect=interfaceHost.getBoundingClientRect();const iterator=document.createNodeIterator(interfaceHost,NodeFilter.SHOW_ELEMENT|NodeFilter.SHOW_TEXT);const nativeSource=Function.prototype.toString;const prototypeQueriesOk=[Document.prototype,DocumentFragment.prototype,Element.prototype].every(proto=>typeof proto.querySelector==='function'&&typeof proto.querySelectorAll==='function'&&nativeSource.call(proto.querySelector).includes('[native code]')&&nativeSource.call(proto.querySelectorAll).includes('[native code]'));const frameEval=frame.contentWindow.eval;globalThis.__frameElementProbe=frame;const opaqueFrame=document.createElement('iframe');opaqueFrame.setAttribute('sandbox','allow-scripts');document.body.appendChild(opaqueFrame);const frameElementOk=window.frameElement===null&&frame.contentWindow.frameElement===frame&&frameEval('frameElement===parent.__frameElementProbe')&&opaqueFrame.contentWindow.frameElement===null;delete globalThis.__frameElementProbe;frame.contentWindow.frameOnly=40;delete globalThis.frameEvalLeak;const directFrameEval=frameEval('frameOnly+2')===42;frameEval('frameEvalLeak=7');const isolatedFrameEval=frame.contentWindow.frameEvalLeak===7&&globalThis.frameEvalLeak===undefined;frameEval('function persistentFrameFunction(){return 39} var persistentFrameVar=3');const persistentFrameDeclarations=frameEval('persistentFrameFunction()+persistentFrameVar')===42;frameEval('function outerFrameFn(){\\n  function nestedFrameFn(){return 1}\\n  var nestedFrameVar=2;\\n  return nestedFrameFn()+nestedFrameVar}\\nconst frameConfig={a:41};\\nclass FrameKind{}\\nlet frameLetValue=outerFrameFn();');const frameOwn=name=>Object.prototype.hasOwnProperty.call(frame.contentWindow,name);const nestedFrameNotLeaked=frameOwn('outerFrameFn')&&!frameOwn('nestedFrameFn')&&!frameOwn('nestedFrameVar')&&frame.contentWindow.nestedFrameFn===undefined;const lexicalFrameDeclarations=frameEval('typeof frameConfig')==='undefined'&&frameEval('typeof FrameKind')==='undefined'&&frameEval('typeof frameLetValue')==='undefined'&&frameEval('const frameOnce=5;frameOnce*2')===10&&frameEval('typeof frameOnce')==='undefined';frame.contentDocument.title='Child title';const frameThisAndDocument=frameEval('this===window&&document.title===\"Child title\"');const frameImplementation=frame.contentDocument.implementation,frameMadeDocument=frameImplementation.createHTMLDocument('Made');frame.contentDocument.write('<p id=frame-write>ok</p>');frame.contentDocument.close();const frameDocumentApis=frameImplementation instanceof DOMImplementation&&frame.contentDocument.implementation===frameImplementation&&frameMadeDocument.title==='Made'&&frame.contentDocument.getElementById('frame-write')?.textContent==='ok'&&nativeSource.call(DOMImplementation).includes('[native code]')&&nativeSource.call(DOMImplementation.prototype.createHTMLDocument).includes('[native code]');const staleFrame=document.body.appendChild(document.createElement('iframe')),staleWindow=staleFrame.contentWindow,eventShape=new Event('tilefinch-shape');staleFrame.remove();let stalePostOk=staleFrame.contentWindow===null;try{staleWindow.postMessage({probe:true},'*');}catch(_){stalePostOk=false;}dispatchEvent(eventShape);const eventPrototypeOk=['composedPath','preventDefault','stopPropagation','stopImmediatePropagation'].every(name=>typeof Event.prototype[name]==='function'&&!Object.prototype.hasOwnProperty.call(eventShape,name));const interfaceBits=[interfaceHost instanceof HTMLDivElement,interfaceHost.nodeType===Node.ELEMENT_NODE,frame instanceof HTMLIFrameElement,shadow instanceof ShadowRoot,shadowMarkupOk,openShadowMarkupOk,shadow.getElementById('shadow-frame')===frame,frame.parentNode===shadow,frame.parentElement===null,shadowFrameRect.width===300,shadowFrameRect.height>=65,frame.isConnected,frame.contentDocument instanceof Document&&frame.contentDocument!==document,Object.prototype.toString.call(frame.contentWindow)==='[object Window]',Object.prototype.toString.call(frame.contentDocument)==='[object HTMLDocument]','eval' in frame.contentWindow,typeof frameEval==='function',frameEval('21*2')===42,frameElementOk,directFrameEval,isolatedFrameEval,persistentFrameDeclarations,nestedFrameNotLeaked,lexicalFrameDeclarations,frameThisAndDocument,frameDocumentApis,stalePostOk,staleWindow.frameElement===null,nativeSource.call(frameEval).includes('[native code]'),prototypeQueriesOk,eventPrototypeOk,interfaceHost.shadowRoot===null,iterator.nextNode()!==null,interfaceHost.isConnected,interfaceHost.getBoundingClientRect().width>0,document.scripts.length>0,document.styleSheets.length>0],interfaceOk=interfaceBits.every(Boolean);"
        "const positionFirst=document.createElement('i'),positionSecond=document.createElement('i'),positionDetached=document.createElement('i');interfaceHost.append(positionFirst,positionSecond);const disconnectedForward=positionFirst.compareDocumentPosition(positionDetached),disconnectedReverse=positionDetached.compareDocumentPosition(positionFirst);let invalidPositionThrew=false;try{positionFirst.compareDocumentPosition({});}catch(error){invalidPositionThrew=error instanceof TypeError;}const positionOk=Node.DOCUMENT_POSITION_DISCONNECTED===1&&Node.prototype.DOCUMENT_POSITION_CONTAINED_BY===16&&positionFirst.compareDocumentPosition(positionFirst)===0&&interfaceHost.compareDocumentPosition(positionFirst)===(Node.DOCUMENT_POSITION_FOLLOWING|Node.DOCUMENT_POSITION_CONTAINED_BY)&&positionFirst.compareDocumentPosition(interfaceHost)===(Node.DOCUMENT_POSITION_PRECEDING|Node.DOCUMENT_POSITION_CONTAINS)&&positionFirst.compareDocumentPosition(positionSecond)===Node.DOCUMENT_POSITION_FOLLOWING&&positionSecond.compareDocumentPosition(positionFirst)===Node.DOCUMENT_POSITION_PRECEDING&&(disconnectedForward&(Node.DOCUMENT_POSITION_DISCONNECTED|Node.DOCUMENT_POSITION_IMPLEMENTATION_SPECIFIC))===(Node.DOCUMENT_POSITION_DISCONNECTED|Node.DOCUMENT_POSITION_IMPLEMENTATION_SPECIFIC)&&(disconnectedForward&6)!==0&&(disconnectedReverse&6)!==0&&(disconnectedForward&6)!==(disconnectedReverse&6)&&invalidPositionThrew;"
        "const queryHost=document.createElement('div');queryHost.innerHTML='<span id=qa></span><i><span id=qb></span></i>';document.body.appendChild(queryHost);const connectedList=queryHost.querySelectorAll('span'),scopedList=queryHost.querySelectorAll(':scope > span'),snapshotList=queryHost.querySelectorAll('span'),detachedQuery=document.createElement('div');detachedQuery.innerHTML='<span id=qd></span>';const detachedList=detachedQuery.querySelectorAll('span'),queryFragment=document.createDocumentFragment(),fragmentSpan=document.createElement('span');fragmentSpan.id='qf';queryFragment.appendChild(fragmentSpan);const fragmentList=queryFragment.querySelectorAll('span'),movingId=document.createElement('div');movingId.id='moving-query-probe';document.body.appendChild(movingId);const movingIdFound=document.body.querySelector('#moving-query-probe')===movingId;movingId.remove();const movingIdRemoved=document.body.querySelector('#moving-query-probe')===null;document.body.appendChild(movingId);const movingIdRestored=document.body.querySelector('#moving-query-probe')===movingId;queryHost.appendChild(document.createElement('span'));let iteratedIds='',forEachIds='';for(const node of connectedList)iteratedIds+=node.id;connectedList.forEach(node=>forEachIds+=node.id);const selectorFailures=['','div,',':tilefinch-unknown-pseudo','[data-open=1]'].map(selector=>{try{queryHost.querySelectorAll(selector);return false}catch(error){return error instanceof DOMException&&error.name==='SyntaxError'}});const nodeListOk=connectedList instanceof NodeList&&!Array.isArray(connectedList)&&Object.prototype.toString.call(connectedList)==='[object NodeList]'&&connectedList.length===2&&snapshotList.length===2&&connectedList.item(0.9)===connectedList[0]&&connectedList.item(4294967296)===connectedList[0]&&connectedList.item(99)===null&&iteratedIds==='qaqb'&&forEachIds==='qaqb'&&[...connectedList.keys()].join(',')==='0,1'&&[...connectedList.entries()][1][1].id==='qb'&&scopedList instanceof NodeList&&!Array.isArray(scopedList)&&scopedList.length===1&&scopedList[0].id==='qa'&&detachedList instanceof NodeList&&detachedList[0].id==='qd'&&fragmentList instanceof NodeList&&fragmentList[0].id==='qf'&&movingIdFound&&movingIdRemoved&&movingIdRestored&&selectorFailures.every(Boolean);"
        "interfaceHost.style.setProperty('--CaseSensitive','kept');interfaceHost.style.cssFloat='left';interfaceHost.style.placeItems='center end';interfaceHost.style.placeSelf='start end';interfaceHost.style.placeContent='end center';const cssomNameOk=interfaceHost.style.getPropertyValue('--CaseSensitive')==='kept'&&interfaceHost.style.getPropertyValue('float')==='left'&&interfaceHost.style.alignItems==='center'&&interfaceHost.style.justifyItems==='end'&&interfaceHost.style.placeItems==='center end'&&interfaceHost.style.alignSelf==='start'&&interfaceHost.style.justifySelf==='end'&&interfaceHost.style.placeSelf==='start end'&&interfaceHost.style.alignContent==='end'&&interfaceHost.style.justifyContent==='center'&&interfaceHost.style.placeContent==='end center';"
        "const mutationShapeObserver=new MutationObserver(()=>{}),mutationShapeOk=Object.getOwnPropertyNames(mutationShapeObserver).length===0&&Object.prototype.toString.call(mutationShapeObserver)==='[object MutationObserver]'&&Object.prototype.toString.call(new PerformanceObserver(()=>{}))==='[object PerformanceObserver]';const xhrProbe=new XMLHttpRequest,xhrPrototypeNames=Object.getOwnPropertyNames(XMLHttpRequest.prototype),xhrUpload=xhrProbe.upload,xhrReadonlyNames=['readyState','status','statusText','response','responseURL','responseXML','upload'],xhrReadonlyDescriptors=xhrReadonlyNames.every(name=>{const descriptor=Object.getOwnPropertyDescriptor(XMLHttpRequest.prototype,name);return typeof descriptor?.get==='function'&&descriptor.set===undefined});let xhrBrandChecks=0,xhrBrandRejects=0;for(const name of [...xhrReadonlyNames,'timeout','withCredentials','onreadystatechange']){const descriptor=Object.getOwnPropertyDescriptor(XMLHttpRequest.prototype,name);for(const kind of ['get','set'])if(typeof descriptor?.[kind]==='function'){xhrBrandChecks++;try{descriptor[kind].call(xhrUpload,kind==='set'?0:undefined)}catch(error){if(error instanceof TypeError)xhrBrandRejects++}}}const xhrBrandOk=xhrBrandChecks===13&&xhrBrandRejects===xhrBrandChecks;xhrProbe.status=299;xhrProbe.readyState=4;xhrProbe.upload={};let xhrStrictReadonly='';try{(()=>{'use strict';xhrProbe.status=299})()}catch(error){xhrStrictReadonly=error.name}const xhrShapeOk=XMLHttpRequest.name==='XMLHttpRequest'&&Object.prototype.toString.call(xhrProbe)==='[object XMLHttpRequest]'&&xhrProbe instanceof EventTarget&&Object.getPrototypeOf(XMLHttpRequest.prototype)===XMLHttpRequestEventTarget.prototype&&xhrProbe.upload===xhrUpload&&xhrProbe.upload instanceof XMLHttpRequestUpload&&xhrProbe.upload instanceof EventTarget&&xhrProbe.status===0&&xhrProbe.readyState===0&&xhrReadonlyDescriptors&&xhrBrandOk&&xhrStrictReadonly==='TypeError'&&['readyState','response','responseText','responseType','responseURL','responseXML','status','statusText','timeout','upload','withCredentials','onreadystatechange'].every(name=>xhrPrototypeNames.includes(name))&&!xhrPrototypeNames.some(name=>name[0]==='_'||name==='emit')&&Function.prototype.toString.call(XMLHttpRequest).includes('[native code]')&&Function.prototype.toString.call(XMLHttpRequest.prototype.open).includes('[native code]')&&Function.prototype.toString.call(XMLHttpRequestEventTarget.prototype.addEventListener).includes('[native code]');"
        "let navigatorConstructed=false,uaDataConstructed=false,gpuConstructed=false,wgslConstructed=false,pluginsConstructed=false,mimeTypesConstructed=false,clipboardConstructed=false,storageManagerConstructed=false,keyboardConstructed=false,keyboardMapConstructed=false;try{new Navigator}catch(_){navigatorConstructed=true}try{new NavigatorUAData}catch(_){uaDataConstructed=true}try{new GPU}catch(_){gpuConstructed=true}try{new WGSLLanguageFeatures}catch(_){wgslConstructed=true}try{new PluginArray}catch(_){pluginsConstructed=true}try{new MimeTypeArray}catch(_){mimeTypesConstructed=true}try{new Clipboard}catch(_){clipboardConstructed=true}try{new StorageManager}catch(_){storageManagerConstructed=true}try{new Keyboard}catch(_){keyboardConstructed=true}try{new KeyboardLayoutMap}catch(_){keyboardMapConstructed=true}const navigatorIdentityOwn=Object.getOwnPropertyNames(navigator).some(name=>['userAgent','appCodeName','appName','appVersion','language','languages','platform','product','productSub','vendor','vendorSub','maxTouchPoints','cookieEnabled','onLine','hardwareConcurrency','deviceMemory','userAgentData','gpu','plugins','mimeTypes','pdfViewerEnabled','webdriver','javaEnabled','getGamepads','clipboard','storage','keyboard','connection','getBattery','permissions','sendBeacon'].includes(name)),navigatorShapeOk=navigator instanceof Navigator&&Object.prototype.toString.call(navigator)==='[object Navigator]'&&!navigatorIdentityOwn&&Object.getPrototypeOf(navigator)===Navigator.prototype&&clientInformation===navigator&&navigator.appCodeName==='Mozilla'&&navigator.appName==='Netscape'&&navigator.product==='Gecko'&&navigator.vendor===''&&navigator.webdriver===false&&navigator.pdfViewerEnabled===false&&navigator.javaEnabled()===false&&navigator.plugins instanceof PluginArray&&navigator.mimeTypes instanceof MimeTypeArray&&navigator.plugins.length===0&&navigator.mimeTypes.length===0&&navigator.plugins.item(0)===null&&navigator.mimeTypes.namedItem('application/pdf')===null&&Object.prototype.toString.call(navigator.plugins)==='[object PluginArray]'&&Object.prototype.toString.call(navigator.mimeTypes)==='[object MimeTypeArray]'&&navigator.clipboard instanceof Clipboard&&Object.prototype.toString.call(navigator.clipboard)==='[object Clipboard]'&&navigator.storage instanceof StorageManager&&navigator.storage===navigator.storage&&Object.prototype.toString.call(navigator.storage)==='[object StorageManager]'&&navigator.keyboard instanceof Keyboard&&navigator.keyboard===navigator.keyboard&&Object.prototype.toString.call(navigator.keyboard)==='[object Keyboard]'&&navigator.userAgentData instanceof NavigatorUAData&&Object.prototype.toString.call(navigator.userAgentData)==='[object NavigatorUAData]'&&navigatorConstructed&&uaDataConstructed&&pluginsConstructed&&mimeTypesConstructed&&clipboardConstructed&&storageManagerConstructed&&keyboardConstructed&&keyboardMapConstructed;const platformStatusShapeOk=navigator.connection===navigator.connection&&navigator.connection instanceof NetworkInformation&&Object.prototype.toString.call(navigator.connection)==='[object NetworkInformation]'&&navigator.permissions===navigator.permissions&&navigator.permissions instanceof Permissions&&Object.prototype.toString.call(navigator.permissions)==='[object Permissions]'&&typeof navigator.getBattery==='function';const gpuEntryOk=!isSecureContext?navigator.gpu===undefined:navigator.gpu===navigator.gpu&&navigator.gpu instanceof GPU&&Object.prototype.toString.call(navigator.gpu)==='[object GPU]'&&Object.getOwnPropertyNames(navigator.gpu).length===0&&navigator.gpu.wgslLanguageFeatures instanceof WGSLLanguageFeatures&&Object.prototype.toString.call(navigator.gpu.wgslLanguageFeatures)==='[object WGSLLanguageFeatures]'&&navigator.gpu.wgslLanguageFeatures.size===0&&[...navigator.gpu.wgslLanguageFeatures].length===0&&navigator.gpu.getPreferredCanvasFormat()==='bgra8unorm'&&gpuConstructed&&wgslConstructed;const capabilitiesOk=navigatorShapeOk&&platformStatusShapeOk&&gpuEntryOk&&typeof RTCPeerConnection==='undefined'&&typeof RTCDataChannel==='undefined';"
        "const encoder=new TextEncoder,encodedReplacement=encoder.encode(String.fromCharCode(0xd800)),largeEncoded=encoder.encode('x'.repeat(240*1024)),intoTarget=new Uint8Array(4),intoResult=encoder.encodeInto('A€B',intoTarget);const streamingDecoder=new TextDecoder,streamFirst=streamingDecoder.decode(new Uint8Array([0xe2,0x82]),{stream:true}),streamSecond=streamingDecoder.decode(new Uint8Array([0xac]));let fatalEncoding='',nbspEncoding='',verticalTabEncoding='',boundedEncoding='';try{new TextDecoder('utf-8',{fatal:true}).decode(new Uint8Array([0xc0]));}catch(error){fatalEncoding=error.name;}try{new TextDecoder(String.fromCharCode(0xa0)+'windows-1252')}catch(error){nbspEncoding=error.name;}try{new TextDecoder(String.fromCharCode(0x0b)+'windows-1252')}catch(error){verticalTabEncoding=error.name;}try{new TextDecoder('windows-1252').decode(new Uint8Array(1024*1024+1))}catch(error){boundedEncoding=error.name;}const latinDecoder=new TextDecoder('iso-8859-1'),latinText=latinDecoder.decode(new Uint8Array([0x41,0x80,0x81,0xa3])),fatalLatin=new TextDecoder('windows-1252',{fatal:true}).decode(new Uint8Array([0x8d,0x9d]));const encodingOk=encodedReplacement.join(',')==='239,191,189'&&largeEncoded.length===240*1024&&largeEncoded[0]===120&&largeEncoded[largeEncoded.length-1]===120&&globalThis.__tilefinchEncodeUtf8===undefined&&intoResult.read===2&&intoResult.written===4&&intoTarget.join(',')==='65,226,130,172'&&streamFirst===''&&streamSecond==='€'&&new TextDecoder().decode(new Uint8Array([0xef,0xbb,0xbf,65]))==='A'&&new TextDecoder('utf8',{ignoreBOM:true}).decode(new Uint8Array([0xef,0xbb,0xbf,65]))==='﻿A'&&new TextDecoder().decode(new Uint8Array([0xc0,0xaf])).length===2&&fatalEncoding==='TypeError'&&nbspEncoding==='RangeError'&&verticalTabEncoding==='RangeError'&&boundedEncoding==='RangeError'&&new TextDecoder(String.fromCharCode(0x20,0x09)+'iso-8859-1'+String.fromCharCode(0x0d,0x0a)).encoding==='windows-1252'&&latinDecoder.encoding==='windows-1252'&&latinText.length===4&&latinText.charCodeAt(0)===65&&latinText.charCodeAt(1)===0x20ac&&latinText.charCodeAt(2)===0x81&&latinText.charCodeAt(3)===0xa3&&fatalLatin.charCodeAt(0)===0x8d&&fatalLatin.charCodeAt(1)===0x9d&&new TextDecoder('us-ascii').decode(new Uint8Array([0x80]))==='€';"
        "const successfulBase64=atob(btoa('PSP\\0'))==='PSP\\0'&&atob('UFM')==='PS'&&atob('UFM=')==='PS';let invalidBase64Name='',latin1Name='';try{atob('!');}catch(error){invalidBase64Name=error.name;}try{btoa('\\u0100');}catch(error){latin1Name=error.name;}const base64Ok=successfulBase64&&invalidBase64Name==='InvalidCharacterError'&&latin1Name==='InvalidCharacterError';"
        "const abortController=new AbortController,abortSignal=abortController.signal;let abortSeen=false;abortSignal.addEventListener('abort',()=>abortSeen=true,{once:true});abortController.abort();const recursiveSignal=new AbortController().signal,recursiveCalls=[],onceAbort=()=>{recursiveCalls.push('once');recursiveSignal.dispatchEvent(new Event('abort'))};recursiveSignal.addEventListener('abort',onceAbort,{once:true});recursiveSignal.addEventListener('abort',{handleEvent(){recursiveCalls.push('object')}});recursiveSignal.dispatchEvent(new Event('abort'));const removalSignal=new AbortController().signal,removalCalls=[],removedAbort=()=>removalCalls.push('removed');removalSignal.addEventListener('abort',()=>{removalCalls.push('first');removalSignal.removeEventListener('abort',removedAbort)});removalSignal.addEventListener('abort',removedAbort);removalSignal.dispatchEvent(new Event('abort'));const falsySignal=AbortSignal.any([AbortSignal.abort(0)]),privateController=new AbortController,privateSignal=privateController.signal,fakeSignalTarget=new EventTarget;let falsyThrown='none',badTimeout='',signalConstructor='',borrowedSignal='',borrowedController='',fakeSignalError='',fakeSignalTouched=0;try{falsySignal.throwIfAborted()}catch(error){falsyThrown=error}try{AbortSignal.timeout(-1)}catch(error){badTimeout=error.name}try{new AbortSignal}catch(error){signalConstructor=error.name}try{AbortSignal.prototype.throwIfAborted.call({})}catch(error){borrowedSignal=error.name}try{AbortController.prototype.abort.call({})}catch(error){borrowedController=error.name}try{fakeSignalTarget.addEventListener('fake',()=>{},{signal:{get aborted(){fakeSignalTouched++;return false},addEventListener(){}}})}catch(error){fakeSignalError=error.name}privateController.signal='forged';privateSignal.aborted=true;privateSignal.reason='forged';const abortOk=abortSignal instanceof EventTarget&&abortSignal.aborted&&abortSeen&&abortSignal.reason instanceof DOMException&&abortSignal.reason.name==='AbortError'&&recursiveCalls.join(',')==='once,object,object'&&removalCalls.join(',')==='first'&&falsySignal.aborted&&falsySignal.reason===0&&falsyThrown===0&&badTimeout==='RangeError'&&signalConstructor==='TypeError'&&borrowedSignal==='TypeError'&&borrowedController==='TypeError'&&fakeSignalError==='TypeError'&&fakeSignalTouched===0&&privateController.signal===privateSignal&&!privateSignal.aborted&&privateSignal.reason===undefined&&!Object.prototype.hasOwnProperty.call(privateController,'signal')&&!Object.prototype.hasOwnProperty.call(privateSignal,'aborted');"
        "const headerProbe=new Headers(new Map([['z-last','1'],['a-first','2'],['z-last','3']])),headerOrder=[...headerProbe.keys()].join(','),headerValues=[...headerProbe.values()].join(','),generatedHeaders=new Headers((function*(){yield ['x-one','1'];yield ['x-two','2']})()),tabHeaders=new Headers({'x-tab':'\\talpha\\t beta\\t'});let illegalHeader='',badHeaderPair='';try{Headers.prototype.get.call({},{toString(){return 'a-first'}})}catch(error){illegalHeader=error.name}try{new Headers((function*(){yield ['one']})())}catch(error){badHeaderPair=error.name}const headersOk=!Object.prototype.hasOwnProperty.call(headerProbe,'map')&&headerOrder==='a-first,z-last'&&headerValues==='2,3'&&[...headerProbe][0][0]==='a-first'&&headerProbe.get('Z-LAST')==='3'&&generatedHeaders.get('x-one')==='1'&&generatedHeaders.get('x-two')==='2'&&tabHeaders.get('x-tab')==='alpha\\t beta'&&illegalHeader==='TypeError'&&badHeaderPair==='TypeError';"
        "const template=document.createElement('template');template.innerHTML='<template for=target><b>update</b></template><template data-assistant-presentation-flush></template>';const templateClone=template.cloneNode(true),clonedTarget=templateClone.content.querySelector('template[for=target]'),flushTemplate=template.content.querySelector('template[data-assistant-presentation-flush]'),fragmentProbe=document.createDocumentFragment(),fragmentText=document.createTextNode('fragment');fragmentProbe.appendChild(fragmentText);const fragmentHost=document.createElement('div');fragmentHost.appendChild(fragmentProbe);const equalProbe=document.createElement('p');equalProbe.textContent='equal';const templateOk=template.children.length===0&&template.content.querySelector('template[for=target]')!==null&&template.content.querySelectorAll('template[for],template[data-assistant-presentation-flush]').length===2&&flushTemplate.matches('template[data-assistant-presentation-flush]')&&clonedTarget.content.querySelector('b').textContent==='update'&&equalProbe.isEqualNode(equalProbe.cloneNode(true))&&fragmentProbe.childNodes.length===0&&fragmentHost.textContent==='fragment';"
        "let detachedCanvasScans=0;const savedQuerySelectorAll=Element.prototype.querySelectorAll;Element.prototype.querySelectorAll=function(...args){detachedCanvasScans++;return savedQuerySelectorAll.apply(this,args);};const parsedDocument=new DOMParser().parseFromString('<p id=parsed>One &amp; <b>two</b></p>','text/html'),xmlDocument=new DOMParser().parseFromString('<x/>','application/xml'),badXml=new DOMParser().parseFromString('<x>','application/xml');Element.prototype.querySelectorAll=savedQuerySelectorAll;const parsedElement=parsedDocument.getElementById('parsed'),domParserBits=[detachedCanvasScans===0,parsedDocument instanceof Document,parsedDocument.nodeType===Node.DOCUMENT_NODE,parsedDocument.defaultView===null,parsedDocument.contentType==='text/html',parsedDocument.documentElement.textContent==='One & two',parsedElement?.querySelector('b').textContent==='two',xmlDocument instanceof XMLDocument&&xmlDocument.documentElement?.localName==='x',badXml.documentElement?.localName==='parsererror'],domParserOk=domParserBits.every(Boolean);"
        "const workDocument=document.implementation.createHTMLDocument('');workDocument.documentElement.innerHTML='<style id=\"adopted-style\">#adopted-probe{color:rgb(1,2,3)}</style>';const adoptedStyle=workDocument.getElementById('adopted-style');document.head.appendChild(adoptedStyle);const createdDocumentOk=adoptedStyle instanceof HTMLStyleElement&&adoptedStyle.ownerDocument===document&&adoptedStyle.parentElement===document.head&&adoptedStyle.textContent.includes('#adopted-probe');"
        "const moveA=document.createElement('div'),moveB=document.createElement('div'),moveOne=document.createElement('i'),moveTwo=document.createElement('i'),moveThree=document.createElement('i');moveOne.id='move-one';moveTwo.id='move-two';moveThree.id='move-three';moveA.appendChild(moveOne);moveA.appendChild(moveTwo);moveB.appendChild(moveOne);const crossAppendOk=moveA.firstChild===moveTwo&&moveB.firstChild===moveOne;moveA.insertBefore(moveTwo,moveTwo);moveA.appendChild(moveThree);moveA.appendChild(moveTwo);const reorderOk=moveA.firstChild===moveThree&&moveA.lastChild===moveTwo;const orphanReference=document.createElement('i');let invalidInsertThrew=false;try{moveA.insertBefore(moveOne,orphanReference);}catch(_){invalidInsertThrew=true;}const invalidInsertPreserved=moveOne.parentElement===moveB&&moveA.firstChild===moveThree;moveA.insertBefore(moveOne,moveTwo);const crossInsertOk=moveB.childNodes.length===0&&moveA.childNodes.length===3&&moveA.childNodes[0]===moveThree&&moveA.childNodes[1]===moveOne&&moveA.childNodes[2]===moveTwo;const preinsertOk=crossAppendOk&&reorderOk&&invalidInsertThrew&&invalidInsertPreserved&&crossInsertOk;"
        "const platformOk=streamOk&&streamStateOk&&storageOk&&localStorage.length===1&&capabilitiesOk&&mutationShapeOk&&xhrShapeOk&&cssomNameOk&&encodingOk&&base64Ok&&abortOk&&headersOk&&templateOk&&domParserOk&&createdDocumentOk&&preinsertOk&&positionOk&&nodeListOk&&randomBytes.some(value=>value!==0)&&crypto.randomUUID().length===36&&svg.namespaceURI.includes('svg')&&perfOk&&blobOk&&blobURLUUID&&interfaceOk&&top===window&&parent===window;"
        "const url=new URL('../next?q=one+two#part','https://example.test/a/b');url.searchParams.set('extra','yes');"
        "const recordParams=new URLSearchParams({conversationState:'{\\\"messages\\\":[]}',count:0});const sequenceParams=new URLSearchParams([['first','one'],['first','two']]);"
        "const malformedParams=new URLSearchParams('bad=%E0%A4%A&literal=%&plus=a+b'),lone=String.fromCharCode(0xd800),loneParams=new URLSearchParams([[lone,lone]]),valueParams=new URLSearchParams('a=1&a=2&a=1'),liveParams=new URLSearchParams('first=1&second=2'),liveKeys=liveParams.keys(),liveFirst=liveKeys.next().value;liveParams.append('third','3');const liveRest=[...liveKeys].join(','),stableURL=new URL('https://example.test/old?a=1'),stableParams=stableURL.searchParams,directURL=new URL('https://example.test/path?old=1'),directParams=directURL.searchParams,componentURL=new URL('https://old.test:444/a?x=1#old'),componentParams=componentURL.searchParams;valueParams.delete('a','1');stableURL.href='https://example.test/new?b=2';directURL.search='?new=two words#part';componentURL.pathname='next path?literal';componentURL.hash='new hash';componentURL.hostname='Example.TEST';componentURL.port='443';componentURL.host='other.test:8443';componentURL.protocol='http';const componentHref=componentURL.href;componentURL.host='bad host';componentURL.port='99999';const urlOk=url.pathname==='/next'&&url.searchParams.get('q')==='one two'&&url.search.includes('extra=yes')&&String(new URL('.',url))==='https://example.test/'&&recordParams.toString()==='conversationState=%7B%22messages%22%3A%5B%5D%7D&count=0'&&sequenceParams.getAll('first').join(',')==='one,two'&&malformedParams.get('bad')==='�%A'&&malformedParams.get('literal')==='%'&&malformedParams.get('plus')==='a b'&&loneParams.toString()==='%EF%BF%BD=%EF%BF%BD'&&valueParams.getAll('a').join(',')==='2'&&!valueParams.has('a','1')&&valueParams.has('a','2')&&liveFirst==='first'&&liveRest==='second,third'&&stableURL.searchParams===stableParams&&stableParams.get('a')===null&&stableParams.get('b')==='2'&&directURL.searchParams===directParams&&directURL.search==='?new=two%20words%23part'&&directParams.get('old')===null&&directParams.get('new')==='two words#part'&&directURL.href==='https://example.test/path?new=two%20words%23part'&&componentURL.searchParams===componentParams&&componentParams.get('x')==='1'&&componentHref==='http://other.test:8443/next%20path%3Fliteral?x=1#new%20hash'&&componentURL.href===componentHref;"
        "const submitForm=document.createElement('form'),submitInput=document.createElement('input'),uncheckedInput=document.createElement('input'),submitButton=document.createElement('button');submitForm.action='/submit';submitInput.name='message';submitInput.value='hello';uncheckedInput.name='ignored';uncheckedInput.type='checkbox';submitButton.type='submit';submitForm.appendChild(submitInput);submitForm.appendChild(uncheckedInput);submitForm.appendChild(submitButton);document.body.appendChild(submitForm);const formData=new FormData(submitForm);formData.set('message','updated');formData.append('extra','yes');const formDataOk=submitForm.action.endsWith('/submit')&&submitForm.elements.namedItem('message')===submitInput&&formData.get('message')==='updated'&&!formData.has('ignored')&&[...formData].length===2;let submitterOk=false;submitForm.addEventListener('submit',event=>{submitterOk=event.submitter===submitButton;event.preventDefault();});submitButton.click();"
        "const documentObserver=new MutationObserver(records=>{if(records.some(record=>Array.from(record.addedNodes).some(node=>node.id==='document-observer-probe')))document.body.setAttribute('data-document-observer','yes');});documentObserver.observe(document,{childList:true,subtree:true});const documentObserverProbe=document.createElement('i');documentObserverProbe.id='document-observer-probe';document.body.appendChild(documentObserverProbe);"
        "const root=document.getElementById('root');"
        "root.addEventListener('ping',()=>root.setAttribute('data-hit','yes'));"
        "root.dispatchEvent(new Event('ping'));"
        "document.addEventListener('DOMContentLoaded',()=>{"
        " const added=document.createElement('p'); added.id='added'; added.className='item'; added.setAttribute('data-kind','live');"
        " added.textContent='LIVE DOM'; root.appendChild(added);"
        " const fragment=document.createElement('div');fragment.innerHTML='<b id=fragment>FRAGMENT</b>';root.appendChild(fragment);"
        " added.style.color='#123456';added.style.setProperty('--probe','kept');"
        " added.style.setProperty('--shadow','rgb(1, 2, 3) 4px 5px 6px');"
        " added.style.textShadow='var(--shadow)';"
        " const addedStyle=getComputedStyle(added);const selectorOk=document.querySelectorAll('#root > .item[data-kind=live]').length===1&&added.closest('.outer')===root&&added.parentElement===root&&addedStyle.color==='rgb(18, 52, 86)'&&fragment.querySelector('#fragment').textContent==='FRAGMENT'&&fragment.innerHTML.includes('<b id=\"fragment\">');"
        " globalThis.pocSummary=added.textContent+':'+root.getAttribute('data-hit')+':'+(startupOk&&urlOk&&platformOk&&formDataOk&&submitterOk?'ok':'bad-'+[startupOk,urlOk,platformOk,formDataOk,submitterOk].map(Number).join('')+'-platform='+[streamOk,streamStateOk,capabilitiesOk,cssomNameOk,encodingOk,base64Ok,abortOk,templateOk,domParserOk,preinsertOk,positionOk,randomBytes.some(value=>value!==0),svg.namespaceURI.includes('svg'),perfOk,blobOk,interfaceOk,top===window,parent===window].map(Number).join('')+'-storage='+[localStorage.alpha,localStorage.length,storageKeys.join(','),storageEnumerable.join(','),localStorage instanceof Storage].join('/')+'-parser='+domParserBits.map(Number).join('')+'-interface='+interfaceBits.map(Number).join(''))+':'+(selectorOk?'selectors':'bad');"
        "});</script></body>";
    PocDocument mutated;
    CHECK(document_parse(&mutated, &budget, mutation_page,
                         strlen(mutation_page), 29));
    ScriptResult mutation_scripts;
    /* The combined standards fixture intentionally exercises the entire
       bootstrap in one realm.  This small test-only reserve keeps additions
       from turning unrelated API assertions into a hard heap-boundary test. */
    bool mutation_ok = scripts_run_document(&mutated, &budget,
                                            4 * MIB + 448 * 1024,
                                            1000, &mutation_scripts);
    if (!mutation_ok) {
        fprintf(stderr, "mutation runtime failed: %s\n",
                mutation_scripts.error);
    }
    if (strcmp(mutation_scripts.summary,
               "LIVE DOM:yes:ok:selectors") != 0) {
        fprintf(stderr,
                "mutation summary: \"%s\" success=%s scripts=%zu "
                "events=%zu mutations=%zu relayout=%s error=\"%s\"\n",
                mutation_scripts.summary,
                mutation_scripts.success ? "yes" : "no",
                mutation_scripts.scripts_evaluated,
                mutation_scripts.events_dispatched,
                mutation_scripts.dom_mutations,
                mutation_scripts.relayout_required ? "yes" : "no",
                mutation_scripts.error);
    }
    CHECK(mutation_ok);
    size_t storage_manager_state_length = 0;
    const char *storage_manager_state = document_attribute(
        document_body_node(&mutated), "data-storage-manager",
        &storage_manager_state_length);
    CHECK(storage_manager_state != NULL
          && storage_manager_state_length == 6
          && memcmp(storage_manager_state, "opaque", 6) == 0);
    size_t keyboard_state_length = 0;
    const char *keyboard_state = document_attribute(
        document_body_node(&mutated), "data-keyboard",
        &keyboard_state_length);
    CHECK(keyboard_state != NULL && keyboard_state_length == 5
          && memcmp(keyboard_state, "empty", 5) == 0);
    size_t platform_status_length = 0;
    const char *platform_status = document_attribute(
        document_body_node(&mutated), "data-platform-status",
        &platform_status_length);
    CHECK(platform_status != NULL && platform_status_length == 6
          && memcmp(platform_status, "honest", 6) == 0);
    CHECK(mutation_scripts.success && mutation_scripts.relayout_required
          && mutation_scripts.dom_mutations >= 4
          && mutation_scripts.events_dispatched >= 2
          && mutation_scripts.performance_now_calls >= 1
          /* Canvas, Worker, DOM traversal, shadow ownership, secondary
             documents (DOMParser), form collections (form.elements),
             layout-less geometry (a measurement before layout), constraint
             validation (the submit button's click validates the form),
             detached documents (template contents' owner), WebGPU
             (navigator.gpu), frame content (an iframe), FileReader and
             WebSocket (the Worker realm's shared constructors) and the text
             of style values (cssText) are each admitted on first use by this
             interface probe. */
          && mutation_scripts.bootstrap_lazy_module_loads == 14
          && mutation_scripts.bootstrap_lazy_module_failures == 0
          && mutated.body_text == NULL
          && strcmp(mutation_scripts.summary,
                    "LIVE DOM:yes:ok:selectors") == 0
          && strstr(document_body_text(&mutated), "LIVE DOM") != NULL);
    lxb_dom_node_t *mutated_root = find_id(
        lxb_dom_interface_node(mutated.html), "root");
    size_t hit_length = 0;
    const char *hit = document_attribute(mutated_root, "data-hit", &hit_length);
    CHECK(hit != NULL && hit_length == 3 && memcmp(hit, "yes", 3) == 0);
    size_t observer_length = 0;
    const char *observer_seen = document_attribute(
        document_body_node(&mutated), "data-document-observer",
        &observer_length);
    CHECK(observer_seen != NULL && observer_length == 3
          && memcmp(observer_seen, "yes", 3) == 0);
    Stylesheet mutation_sheet;
    LayoutDocument mutation_layout;
    CHECK(stylesheet_build(&mutation_sheet, &budget, &mutated, 480)
          && layout_build(&mutation_layout, &budget, &mutated,
                          &mutation_sheet, NULL, NULL, 480)
          && command_x(&mutation_layout, "LIVE") >= 0
          && command_x(&mutation_layout, "DOM") >
             command_x(&mutation_layout, "LIVE"));
    ScriptResult computed_style_result;
    /* 3 MiB: this realm only needs room for the bootstrap plus a small
       script; 2 MiB stopped fitting once the bootstrap gained the HTML
       element interfaces (2026-10). Bootstrap growth is guarded directly
       by tilefinch-bootstrap-footprint-tests. */
    ScriptRuntime *computed_style_runtime = script_runtime_create_deferred(
        &mutated, &budget, 3 * MIB, 1000, "https://example.test/",
        NULL, &computed_style_result);
    CHECK(computed_style_runtime != NULL);
    script_runtime_set_stylesheet(computed_style_runtime, &mutation_sheet);
    CHECK(script_runtime_evaluate_diagnostic(
              computed_style_runtime,
              "const value=getComputedStyle(document.getElementById('added'));"
              "globalThis.pocSummary=value.alignSelf+':'+value.alignContent+':'+value.order+"
              "':'+value.minWidth+':'+value.maxWidth+':'+"
              "value.minHeight+':'+value.maxHeight+':'+"
              "value.getPropertyValue('--probe')+':'+value.textShadow+':'+"
              "getComputedStyle(document.getElementById('root')).alignItems+"
              "':'+getComputedStyle(document.getElementById('root')).justifyItems+"
              "':'+getComputedStyle(document.getElementById('root')).placeItems+"
              "':'+getComputedStyle(document.getElementById('root')).placeContent+"
              "':'+getComputedStyle(document.getElementById('root')).flexDirection+"
              "':'+getComputedStyle(document.getElementById('root')).flexWrap+"
              "':'+getComputedStyle(document.getElementById('root')).marginTop+"
              "':'+getComputedStyle(document.getElementById('root')).marginRight+"
              "':'+getComputedStyle(document.getElementById('root')).marginBottom+"
              "':'+getComputedStyle(document.getElementById('root')).marginLeft",
              "https://example.test/computed-style.js",
              &computed_style_result)
          && strcmp(computed_style_result.summary,
                    "baseline:space-around:-7:20%:80%:25%:75%:kept:"
                    "rgb(1, 2, 3) 4px 5px 6px:center:end:center end:end center:"
                    "row-reverse:wrap-reverse:auto:auto:auto:auto") == 0);
    script_runtime_destroy(computed_style_runtime);
    layout_destroy(&mutation_layout);
    stylesheet_destroy(&mutation_sheet);
    document_destroy(&mutated);
    CHECK(budget.current == 0);

    puts("test: Worker bootstrap keeps compiler private and binds one policy URL");
    /* The page's poisons go in through the test seam so the browser's own
       script sees them, as it would without the interface snapshot: the
       Worker start-up must coerce the URL once and call none of them. */
    static const char worker_boundary_page[] =
        "<!doctype html><body></body>";
    PocDocument worker_boundary_document;
    CHECK(document_parse(
        &worker_boundary_document, &budget, worker_boundary_page,
        strlen(worker_boundary_page), 8));
    static const char worker_boundary_csp[] =
        "content-security-policy: worker-src https://worker-boundary.test\n";
    CHECK(tilefinch_csp_parse_response_headers(
        &worker_boundary_document.content_security_policy,
        "https://worker-boundary.test/", worker_boundary_csp,
        sizeof(worker_boundary_csp) - 1u, false));
    ScriptResult worker_boundary_result = {0};
    ScriptRuntime *worker_boundary_runtime = script_runtime_create_deferred(
        &worker_boundary_document, &budget, 4 * MIB, 1000,
        "https://worker-boundary.test/", NULL, &worker_boundary_result);
    bool worker_boundary_evaluated = worker_boundary_runtime != NULL
          && script_runtime_evaluate_diagnostic(
              worker_boundary_runtime,
              "(()=>{const NativeWeakMap=WeakMap,NativeString=String,"
              "nativeMapGet=Map.prototype.get,nativeWeakMapGet="
              "WeakMap.prototype.get,NativeDecoder=TextDecoder,"
              "nativeDecode=TextDecoder.prototype.decode,nativeFromCodePoint="
              "String.fromCodePoint;"
              "let poisonCalls=0,sensitiveCalls=0,mapCalls=0,weakCalls=0,"
              "decoderCalls=0,fromCodePointCalls=0,leaked,coercions=0;"
              "const patch=__tilefinchTestBrowserPatch;"
              "patch(globalThis,'WeakMap',function(){poisonCalls++;leaked="
              "globalThis.__tilefinchRunWorker;return new NativeWeakMap()});"
              "const blob=new Blob([new Uint8Array([255])]);"
              "const blobURL=URL.createObjectURL(blob),copy="
              "__tilefinchBlobBytes(blob),first=copy[0];copy[0]=0;"
              "const copySafe=__tilefinchBlobBytes(blob)[0]===first;"
              "const changingURL={toString(){coercions++;return blobURL}};"
              "const poisonObject={toString(){return "
              "'https://worker-boundary.test/allowed.js'},"
              "startsWith(){return true},slice(){return ''}};"
              "patch(globalThis,'String',value=>{"
              "if(value===changingURL){sensitiveCalls++;return poisonObject}"
              "if(value===poisonObject){sensitiveCalls++;return blobURL}"
              "return NativeString(value)});"
              "patch(Map.prototype,'get',function(){mapCalls++;return null});"
              "patch(NativeWeakMap.prototype,'get',function(){weakCalls++;"
              "return null});"
              "patch(NativeDecoder.prototype,'decode',function(){decoderCalls++;"
              "return \"postMessage('POLICY-BYPASS')\"});"
              "patch(globalThis,'TextDecoder',class{decode(){decoderCalls++;"
              "return \"postMessage('POLICY-BYPASS')\"}});"
              "patch(NativeString,'fromCodePoint',function(){"
              "fromCodePointCalls++;return \"postMessage('POLICY-BYPASS')\"});"
              "const worker=new Worker(changingURL);"
              "patch(globalThis,'WeakMap',NativeWeakMap);"
              "patch(globalThis,'String',NativeString);"
              "patch(Map.prototype,'get',nativeMapGet);"
              "patch(NativeWeakMap.prototype,'get',nativeWeakMapGet);"
              "patch(globalThis,'TextDecoder',NativeDecoder);"
              "patch(NativeDecoder.prototype,'decode',nativeDecode);"
              "patch(NativeString,'fromCodePoint',nativeFromCodePoint);"
              "const done=kind=>{pocSummary=kind+':' +coercions+':'"
              "+poisonCalls+':'+sensitiveCalls+':'+mapCalls+':'"
              "+weakCalls+':'+decoderCalls+':'+fromCodePointCalls+':'"
              "+copySafe+':'+typeof leaked;"
              "worker.terminate();URL.revokeObjectURL(blobURL)};"
              "worker.onmessage=event=>done(event.data);"
              "worker.onerror=()=>done('POLICY-BLOCKED')})()",
              "<worker-boundary>", &worker_boundary_result);
    if (!worker_boundary_evaluated) {
        fprintf(stderr, "worker boundary error=\"%s\" context=\"%s\"\n",
                worker_boundary_result.error,
                worker_boundary_result.error_source_context);
    }
    CHECK(worker_boundary_evaluated);
    for (size_t worker_turn = 0; worker_turn < 12; worker_turn++) {
        CHECK(script_runtime_advance(
            worker_boundary_runtime, worker_turn, 8,
            &worker_boundary_result));
    }
    if (strcmp(worker_boundary_result.summary,
               "POLICY-BLOCKED:1:0:0:0:0:0:0:true:undefined") != 0) {
        fprintf(stderr, "worker boundary summary=\"%s\" error=\"%s\"\n",
                worker_boundary_result.summary, worker_boundary_result.error);
    }
    CHECK(strcmp(worker_boundary_result.summary,
                 "POLICY-BLOCKED:1:0:0:0:0:0:0:true:undefined") == 0
          /* Worker, and the FileReader, WebSocket, and WebGPU modules the
             worker realm's FileReader, WebSocket, and navigator.gpu are built
             from */
          && worker_boundary_result.bootstrap_lazy_module_loads == 4
          && worker_boundary_result.bootstrap_lazy_module_failures == 0);
    script_runtime_destroy(worker_boundary_runtime);
    document_destroy(&worker_boundary_document);
    CHECK(budget.current == 0);

    puts("test: bounded Worker startup is asynchronous and hides page globals");
    static const char worker_lifecycle_page[] =
        "<!doctype html><body></body>";
    PocDocument worker_lifecycle_document;
    CHECK(document_parse(
        &worker_lifecycle_document, &budget, worker_lifecycle_page,
        strlen(worker_lifecycle_page), 8));
    ScriptResult worker_lifecycle_result = {0};
    ScriptRuntime *worker_lifecycle_runtime = script_runtime_create_deferred(
        &worker_lifecycle_document, &budget, 4 * MIB, 1000,
        "https://worker-lifecycle.test/", NULL, &worker_lifecycle_result);
    bool worker_lifecycle_evaluated = worker_lifecycle_runtime != NULL
          && script_runtime_evaluate_diagnostic(
              worker_lifecycle_runtime,
              "(()=>{let reports=[];const finish=value=>{reports.push(value);"
              "if(reports.length===3)pocSummary=reports.sort().join(':')};"
              "const terminatedURL=URL.createObjectURL(new Blob(["
              "\"postMessage('terminated-ran')\"]));const terminated="
              "new Worker(terminatedURL);terminated.onmessage=event=>"
              "finish(event.data);terminated.terminate();"
              "URL.revokeObjectURL(terminatedURL);"
              "const behaviorURL=URL.createObjectURL(new Blob(["
              "\"const sd=Object.getOwnPropertyDescriptor(WorkerGlobalScope.prototype,'self'),nd=Object.getOwnPropertyDescriptor(DedicatedWorkerGlobalScope.prototype,'name'),handlers=['onlanguagechange','onoffline','ononline','onrejectionhandled','onunhandledrejection'].every(key=>key in self&&self[key]===null),hooks=['__tilefinchRegisterWorkerXHR','__tilefinchRegisterWorkerFileReader','__tilefinchRegisterWorkerWebSocket','__tilefinchWorkerScriptURL'].every(key=>typeof self[key]==='undefined');postMessage([typeof document,typeof window,'document' in self,'window' in self,typeof __tilefinchRunWorker,typeof navigator,typeof location,typeof navigator.userAgent,location.href.startsWith('blob:'),Object.prototype.toString.call(navigator),Object.prototype.toString.call(location),Object.prototype.toString.call(self),self instanceof DedicatedWorkerGlobalScope,self instanceof WorkerGlobalScope,navigator instanceof WorkerNavigator,location instanceof WorkerLocation,navigator.constructor.name,location.constructor.name,this===self,this===globalThis,typeof speechSynthesis,typeof SpeechSynthesisUtterance,self.origin,self.isSecureContext,location.origin,sd.enumerable,sd.configurable,typeof sd.get,sd.set===undefined,sd.get.call(self)===self,handlers,name,nd.enumerable,nd.configurable,typeof nd.get,typeof nd.set,hooks]);\"]));"
              "const messageURL=URL.createObjectURL(new Blob(["
              "\"onmessage=e=>postMessage([e instanceof MessageEvent,e.isTrusted,e.origin,e.source===null,e.ports.length,e.data])\"]));"
              "const behavior=new Worker(behaviorURL,{name:'probe'});behavior.onmessage="
              "event=>{finish(event.data.join(','));behavior.terminate();"
              "const messaging=new Worker(messageURL);messaging.onmessage="
              "message=>{finish(['message-shape',message instanceof MessageEvent,"
              "message.isTrusted,message.currentTarget===messaging,"
              "message.target===messaging,message.eventPhase===Event.AT_TARGET,"
              "message.origin,message.source===null,message.ports.length,"
              "message.data.join(',')].join(','));messaging.terminate()};"
              "messaging.postMessage('payload');URL.revokeObjectURL(messageURL)};"
              "URL.revokeObjectURL(behaviorURL);const errorURL="
              "URL.createObjectURL(new Blob([\"throw new Error('boom')\"]));"
              "let synchronous=false;try{const failing=new Worker(errorURL);"
              "failing.onerror=event=>{const shape=event instanceof ErrorEvent"
              "&&event.currentTarget===failing&&event.target===failing"
              "&&event.eventPhase===Event.AT_TARGET&&event.cancelable"
              "&&event.error===null&&event.message==='boom';"
              "event.preventDefault();finish('async-error,'+shape);"
              "failing.terminate()}}"
              "catch(_){synchronous=true}URL.revokeObjectURL(errorURL);"
              "const lookup=Object.getOwnPropertyDescriptor(globalThis,"
              "'__tilefinchBlobForURL'),clone=Object.getOwnPropertyDescriptor("
              "globalThis,'__tilefinchCloneWorkerValue'),constructed="
              "new MessageEvent('message',{data:7,origin:'https://origin.test'}),"
              "boundedPorts=new MessageEvent('message',{ports:Array(20)}).ports;"
              "let messageShape=Object.prototype.toString.call(constructed)==="
              "'[object MessageEvent]'&&Object.getOwnPropertyNames(constructed)"
              ".join(',')==='isTrusted'&&Object.getOwnPropertyNames("
              "MessageEvent.prototype).join(',')==='data,origin,lastEventId,source,ports,userActivation,initMessageEvent,constructor'&&constructed.data===7"
              "&&constructed.origin==='https://origin.test'&&"
              "constructed.source===null&&constructed.ports.length===0;"
              "messageShape=messageShape&&Object.isFrozen(constructed.ports)"
              "&&boundedPorts.length===16&&Object.isFrozen(boundedPorts);"
              "pocSummary=synchronous?'sync-error':typeof "
              "__tilefinchRunWorker==='undefined'&&typeof "
              "__tilefinchQueueCheckpointContinuation==='undefined'&&"
              "lookup&&!lookup.writable&&"
              "!lookup.configurable&&clone&&!clone.writable&&!clone.configurable&&"
              "Object.getOwnPropertyNames(behavior).length===0&&messageShape&&"
              "globalThis.isSecureContext===true"
              "?'pending':'bridge-leaked'})()",
              "<worker-lifecycle>", &worker_lifecycle_result);
    if (!worker_lifecycle_evaluated) {
        fprintf(stderr, "worker lifecycle evaluation error=\"%s\"\n",
                worker_lifecycle_result.error);
    }
    CHECK(worker_lifecycle_evaluated);
    for (size_t worker_turn = 0; worker_turn < 4; worker_turn++) {
        CHECK(script_runtime_advance(
            worker_lifecycle_runtime, worker_turn, 8,
            &worker_lifecycle_result));
    }
    const char *expected_worker_lifecycle =
        "async-error,true:message-shape,true,true,true,true,true,,true,0,"
        "true,true,,true,0,payload:"
        "undefined,undefined,false,false,undefined,object,object,string,true,"
        "[object WorkerNavigator],[object WorkerLocation],"
              "[object DedicatedWorkerGlobalScope],true,true,true,true,"
              "WorkerNavigator,WorkerLocation,true,true,undefined,undefined,"
              "https://worker-lifecycle.test,true,"
              "https://worker-lifecycle.test,true,true,function,true,true,true,"
              "probe,true,true,function,function,true";
    bool worker_lifecycle_valid = strcmp(
            worker_lifecycle_result.summary, expected_worker_lifecycle) == 0
        /* Worker, FileReader, WebSocket and WebGPU (the worker realm's
           FileReader, WebSocket and navigator.gpu) */
        && worker_lifecycle_result.bootstrap_lazy_module_loads == 4
        && worker_lifecycle_result.bootstrap_lazy_module_failures == 0;
    if (!worker_lifecycle_valid)
        fprintf(stderr, "worker lifecycle summary=%s error=%s lazy=%zu/%zu\n",
                worker_lifecycle_result.summary,
                worker_lifecycle_result.error,
                worker_lifecycle_result.bootstrap_lazy_module_loads,
                worker_lifecycle_result.bootstrap_lazy_module_failures);
    CHECK(worker_lifecycle_valid);
    script_runtime_destroy(worker_lifecycle_runtime);
    document_destroy(&worker_lifecycle_document);
    CHECK(budget.current == 0);

    puts("test: SharedWorker is a refusing shell and Worker still runs");
    {
        PocDocument shared_document;
        CHECK(document_parse(
            &shared_document, &budget, worker_lifecycle_page,
            strlen(worker_lifecycle_page), 8));
        ScriptResult shared_result = {0};
        ScriptRuntime *shared_runtime = script_runtime_create_deferred(
            &shared_document, &budget, 4 * MIB, 1000,
            "https://shared-worker.test/", NULL, &shared_result);
        CHECK(shared_runtime != NULL);
        /* The shell answers feature detection and refuses construction
           without activating the Worker module. */
        CHECK(script_runtime_evaluate_diagnostic(
            shared_runtime,
            "(()=>{const shape=[typeof SharedWorker,!window.SharedWorker,"
            "SharedWorker.name,SharedWorker.length,"
            "Object.prototype.toString.call(SharedWorker.prototype),"
            "Function.prototype.toString.call(SharedWorker).includes("
            "'[native code]'),"
            "Object.getPrototypeOf(SharedWorker.prototype)==="
            "EventTarget.prototype];"
            "const refusal=construct=>{try{construct();return 'constructed'}"
            "catch(error){return (error instanceof DOMException?'dom:':'')"
            "+error.name+(error instanceof DOMException?':'+error.code:'')}};"
            "shape.push(refusal(()=>new SharedWorker('/shared.js')),"
            "refusal(()=>new SharedWorker(URL.createObjectURL("
            "new Blob(['onconnect=()=>{}'])),{name:'n'})),"
            "refusal(()=>new SharedWorker()),"
            "refusal(()=>SharedWorker('/shared.js')));"
            "pocSummary=shape.join(',')})()",
            "<shared-worker-shell>", &shared_result));
        const char *expected_shell =
            "function,false,SharedWorker,1,[object SharedWorker],true,true,"
            "dom:NotSupportedError:9,dom:NotSupportedError:9,TypeError,"
            "TypeError";
        if (strcmp(shared_result.summary, expected_shell) != 0)
            fprintf(stderr, "shared worker shell summary=%s error=%s\n",
                    shared_result.summary, shared_result.error);
        CHECK(strcmp(shared_result.summary, expected_shell) == 0
              && shared_result.bootstrap_lazy_module_loads == 0);
        /* A dedicated Worker still works next to it, and its realm does not
           see SharedWorker (the interface is exposed to Window only). */
        CHECK(script_runtime_evaluate_diagnostic(
            shared_runtime,
            "(()=>{const url=URL.createObjectURL(new Blob(["
            "\"onmessage=e=>postMessage(e.data+':'+typeof SharedWorker)\"]));"
            "const worker=new Worker(url);URL.revokeObjectURL(url);"
            "worker.onmessage=event=>{pocSummary='worker:'+event.data;"
            "worker.terminate()};worker.postMessage('ping');"
            "pocSummary='pending'})()",
            "<shared-worker-dedicated>", &shared_result));
        for (size_t turn = 0; turn < 8; turn++)
            CHECK(script_runtime_advance(shared_runtime, turn, 8,
                                         &shared_result));
        if (strcmp(shared_result.summary, "worker:ping:undefined") != 0)
            fprintf(stderr, "shared worker dedicated summary=%s error=%s\n",
                    shared_result.summary, shared_result.error);
        CHECK(strcmp(shared_result.summary, "worker:ping:undefined") == 0
              /* Worker, FileReader, WebSocket and WebGPU */
              && shared_result.bootstrap_lazy_module_loads == 4
              && shared_result.bootstrap_lazy_module_failures == 0);
        script_runtime_destroy(shared_runtime);
        document_destroy(&shared_document);
        CHECK(budget.current == 0);
    }

    puts("test: Worker startup refusal rolls back its bounded realm slot");
    CHECK(document_parse(
        &worker_lifecycle_document, &budget, worker_lifecycle_page,
        strlen(worker_lifecycle_page), 8));
    memset(&worker_lifecycle_result, 0, sizeof(worker_lifecycle_result));
    worker_lifecycle_runtime = script_runtime_create_deferred(
        &worker_lifecycle_document, &budget, 4 * MIB, 1000,
        "https://worker-start-refusal.test/", NULL,
        &worker_lifecycle_result);
    CHECK(worker_lifecycle_runtime != NULL
          && script_runtime_evaluate_diagnostic(
              worker_lifecycle_runtime,
              "(()=>{void Worker;const source=\"postMessage('started')\","
              "url=URL.createObjectURL(new Blob([source])),ids=[],idle=()=>{};"
              "for(let id;id=setTimeout(idle,100000);)ids.push(id);let refused=false;"
              "try{new Worker(url)}catch(error){refused=error&&error.name==="
              "'QuotaExceededError'}const rolledBack=__tilefinchRootCensus."
              "workers===0;for(const id of ids)clearTimeout(id);const worker="
              "new Worker(url);worker.onmessage=event=>{pocSummary=refused&&"
              "rolledBack&&event.data==='started'&&__tilefinchRootCensus."
              "workers===1?'worker-start-rollback-ok':'worker-start-rollback-"
              "failed';worker.terminate();URL.revokeObjectURL(url)}})()",
              "<worker-start-refusal>", &worker_lifecycle_result));
    for (size_t worker_turn = 0; worker_turn < 8; worker_turn++) {
        CHECK(script_runtime_advance(
            worker_lifecycle_runtime, worker_turn, 16,
            &worker_lifecycle_result));
    }
    if (strcmp(worker_lifecycle_result.summary,
               "worker-start-rollback-ok") != 0) {
        fprintf(stderr, "worker start rollback summary=%s error=%s\n",
                worker_lifecycle_result.summary,
                worker_lifecycle_result.error);
    }
    CHECK(strcmp(worker_lifecycle_result.summary,
                 "worker-start-rollback-ok") == 0);
    script_runtime_destroy(worker_lifecycle_runtime);
    document_destroy(&worker_lifecycle_document);
    CHECK(budget.current == 0);

    puts("test: Worker XHR uses its own URL and response-type semantics");
    CHECK(document_parse(
        &worker_lifecycle_document, &budget, worker_lifecycle_page,
        strlen(worker_lifecycle_page), 8));
    memset(&worker_lifecycle_result, 0, sizeof(worker_lifecycle_result));
    worker_lifecycle_runtime = script_runtime_create_deferred(
        &worker_lifecycle_document, &budget, 4 * MIB, 1000,
        "https://worker-xhr-semantics.test/", NULL,
        &worker_lifecycle_result);
    CHECK(worker_lifecycle_runtime != NULL
          && script_runtime_evaluate_diagnostic(
              worker_lifecycle_runtime,
              "(()=>{pocSummary='pending';const source=\"const descriptorOk="
              "(holder,name,value)=>{const d=Object.getOwnPropertyDescriptor("
              "holder,name);return !!d&&d.value===value&&d.enumerable&&!d."
              "writable&&!d.configurable},xhrConstants=[['UNSENT',0],['OPENED',"
              "1],['HEADERS_RECEIVED',2],['LOADING',3],['DONE',4]],readerConstants"
              "=[['EMPTY',0],['LOADING',1],['DONE',2]],xhr=new XMLHttpRequest;"
              "let relative=false;try{xhr.open('GET','child')}catch(error){"
              "relative=error&&error.name==='SyntaxError'}xhr.responseType="
              "'document';const constants=xhrConstants.every(([name,value])=>"
              "descriptorOk(XMLHttpRequest,name,value)&&descriptorOk("
              "XMLHttpRequest.prototype,name,value))&&readerConstants.every("
              "([name,value])=>descriptorOk(FileReader,name,value)&&descriptorOk("
              "FileReader.prototype,name,value)),reader=new FileReader;reader."
              "onloadend=()=>postMessage([relative,xhr.responseType,xhr instanceof"
              " XMLHttpRequest,Object.getPrototypeOf(XMLHttpRequest)===Function."
              "prototype,constants,reader.readyState===FileReader.DONE,reader."
              "result==='ok'].join(':'));reader.readAsText(new Blob(['ok']))\","
              "url=URL.createObjectURL(new Blob([source])),worker="
              "new Worker(url);worker.onmessage=event=>{pocSummary=event.data;"
              "worker.terminate();URL.revokeObjectURL(url)}})()",
              "<worker-xhr-semantics>", &worker_lifecycle_result));
    for (size_t worker_turn = 0; worker_turn < 16; worker_turn++) {
        CHECK(script_runtime_advance(
            worker_lifecycle_runtime, worker_turn, 16,
            &worker_lifecycle_result));
    }
    if (strcmp(worker_lifecycle_result.summary,
               "true::true:true:true:true:true") != 0) {
        fprintf(stderr, "worker XHR semantics summary=%s error=%s\n",
                worker_lifecycle_result.summary,
                worker_lifecycle_result.error);
    }
    CHECK(strcmp(worker_lifecycle_result.summary,
                 "true::true:true:true:true:true") == 0);
    script_runtime_destroy(worker_lifecycle_runtime);
    document_destroy(&worker_lifecycle_document);
    CHECK(budget.current == 0);

    puts("test: Worker-global error handling precedes owner escalation");
    PocDocument worker_local_error_document;
    CHECK(document_parse(
        &worker_local_error_document, &budget, worker_lifecycle_page,
        strlen(worker_lifecycle_page), 8));
    ScriptResult worker_local_error_result = {0};
    ScriptRuntime *worker_local_error_runtime = script_runtime_create_deferred(
        &worker_local_error_document, &budget, 4 * MIB, 1000,
        "https://worker-local-error.test/", NULL, &worker_local_error_result);
    CHECK(worker_local_error_runtime != NULL
          && script_runtime_evaluate_diagnostic(
              worker_local_error_runtime,
              "(()=>{pocSummary='pending';const source=`self.onerror="
              "(message,filename,line,column,error)=>{postMessage([message,"
              "filename===location.href,line,column,error instanceof Error,"
              "error&&error.message].join(':'));return true};setTimeout(()=>{"
              "throw new Error('local-boom')},0)`,url=URL.createObjectURL(new "
              "Blob([source])),worker=new Worker(url);worker.onerror=event=>{"
              "event.preventDefault();pocSummary='OWNER-ERROR'};"
              "worker.onmessage=event=>{pocSummary=event.data;worker.terminate();"
              "URL.revokeObjectURL(url)}})()",
              "<worker-local-error>", &worker_local_error_result));
    for (size_t local_error_turn = 0; local_error_turn < 8;
         local_error_turn++) {
        CHECK(script_runtime_advance(
            worker_local_error_runtime, 4, 16, &worker_local_error_result));
    }
    if (strncmp(worker_local_error_result.summary,
                "local-boom:true:0:0:true:local-boom", 35) != 0) {
        fprintf(stderr, "worker local error summary=%s error=%s\n",
                worker_local_error_result.summary,
                worker_local_error_result.error);
    }
    CHECK(strcmp(worker_local_error_result.summary,
                 "local-boom:true:0:0:true:local-boom") == 0);
    script_runtime_destroy(worker_local_error_runtime);
    document_destroy(&worker_local_error_document);
    CHECK(budget.current == 0);

    puts("test: Worker message-listener errors stay in the Worker realm");
    CHECK(document_parse(
        &worker_local_error_document, &budget, worker_lifecycle_page,
        strlen(worker_lifecycle_page), 8));
    memset(&worker_local_error_result, 0, sizeof(worker_local_error_result));
    worker_local_error_runtime = script_runtime_create_deferred(
        &worker_local_error_document, &budget, 4 * MIB, 1000,
        "https://worker-message-error.test/", NULL,
        &worker_local_error_result);
    CHECK(worker_local_error_runtime != NULL
          && script_runtime_evaluate_diagnostic(
              worker_local_error_runtime,
              "(()=>{pocSummary='pending';let windowErrors=0;"
              "globalThis.onerror=()=>{windowErrors++;return true};const source="
              "`self.onerror=(message,filename,line,column,error)=>{postMessage("
              "['scope',message,error instanceof Error,error&&error.message]."
              "join(':'));return true};onmessage=()=>{throw new Error("
              "'message-boom')}`;const url=URL.createObjectURL(new Blob([source])),"
              "worker=new Worker(url);worker.onerror=()=>{pocSummary="
              "'OWNER-ERROR'};worker.onmessage=event=>{pocSummary=event.data+':'"
              "+windowErrors;worker.terminate();URL.revokeObjectURL(url)};"
              "worker.postMessage('go')})()",
              "<worker-message-error>", &worker_local_error_result));
    for (size_t message_error_turn = 0; message_error_turn < 12;
         message_error_turn++) {
        CHECK(script_runtime_advance(
            worker_local_error_runtime, message_error_turn, 16,
            &worker_local_error_result));
    }
    if (strcmp(worker_local_error_result.summary,
               "scope:message-boom:true:message-boom:0") != 0) {
        fprintf(stderr, "worker message error summary=%s error=%s\n",
                worker_local_error_result.summary,
                worker_local_error_result.error);
    }
    CHECK(strcmp(worker_local_error_result.summary,
                 "scope:message-boom:true:message-boom:0") == 0);
    script_runtime_destroy(worker_local_error_runtime);
    document_destroy(&worker_local_error_document);
    CHECK(budget.current == 0);

    puts("test: Worker promise rejection events stay in the Worker realm");
    CHECK(document_parse(
        &worker_local_error_document, &budget, worker_lifecycle_page,
        strlen(worker_lifecycle_page), 8));
    memset(&worker_local_error_result, 0, sizeof(worker_local_error_result));
    worker_local_error_runtime = script_runtime_create_deferred(
        &worker_local_error_document, &budget, 4 * MIB, 1000,
        "https://worker-rejection.test/", NULL, &worker_local_error_result);
    CHECK(worker_local_error_runtime != NULL
          && script_runtime_evaluate_diagnostic(
              worker_local_error_runtime,
              "(()=>{pocSummary='pending';const source=`let rejected;"
              "onunhandledrejection=event=>{postMessage(['unhandled',"
              "event instanceof PromiseRejectionEvent,event.promise===rejected,"
              "event.reason].join(':'));event.preventDefault();setTimeout(()=>"
              "rejected.catch(()=>{}),0)};onrejectionhandled=event=>postMessage("
              "['handled',event instanceof PromiseRejectionEvent,"
              "event.promise===rejected,event.reason].join(':'));rejected="
              "Promise.reject('boom')`,url=URL.createObjectURL(new Blob([source])),"
              "values=[],worker=new Worker(url);worker.onmessage=event=>{values."
              "push(event.data);if(values.length===2){pocSummary=values.join('|');"
              "worker.terminate();URL.revokeObjectURL(url)}}})()",
              "<worker-rejection>", &worker_local_error_result));
    for (size_t rejection_turn = 0; rejection_turn < 12; rejection_turn++) {
        CHECK(script_runtime_advance(
            worker_local_error_runtime, rejection_turn, 16,
            &worker_local_error_result));
    }
    if (strcmp(worker_local_error_result.summary,
               "unhandled:true:true:boom|handled:true:true:boom") != 0)
        fprintf(stderr, "worker rejection summary=%s error=%s\n",
                worker_local_error_result.summary,
                worker_local_error_result.error);
    CHECK(strcmp(worker_local_error_result.summary,
                 "unhandled:true:true:boom|handled:true:true:boom") == 0);
    script_runtime_destroy(worker_local_error_runtime);
    document_destroy(&worker_local_error_document);
    CHECK(budget.current == 0);

    puts("test: Worker rejection reporting evicts old reported records");
    CHECK(document_parse(
        &worker_local_error_document, &budget, worker_lifecycle_page,
        strlen(worker_lifecycle_page), 8));
    memset(&worker_local_error_result, 0, sizeof(worker_local_error_result));
    worker_local_error_runtime = script_runtime_create_deferred(
        &worker_local_error_document, &budget, 4 * MIB, 1000,
        "https://worker-rejection-window.test/", NULL,
        &worker_local_error_result);
    CHECK(worker_local_error_runtime != NULL
          && script_runtime_evaluate_diagnostic(
              worker_local_error_runtime,
              "(()=>{pocSummary='pending';const source=`let count=0;"
              "onunhandledrejection=event=>{event.preventDefault();count++;"
              "if(count===20)postMessage(count);else setTimeout(()=>"
              "Promise.reject('boom-'+count),0)};Promise.reject('boom-0')`,"
              "url=URL.createObjectURL(new Blob([source])),worker=new Worker(url);"
              "worker.onmessage=event=>{pocSummary=event.data===20?"
              "'WORKER-REJECTION-WINDOW-OK':'WORKER-REJECTION-WINDOW-FAILED';"
              "worker.terminate();URL.revokeObjectURL(url)}})()",
              "<worker-rejection-window>", &worker_local_error_result));
    for (size_t rejection_turn = 0; rejection_turn < 48; rejection_turn++) {
        CHECK(script_runtime_advance(
            worker_local_error_runtime, rejection_turn, 16,
            &worker_local_error_result));
        if (strcmp(worker_local_error_result.summary,
                   "WORKER-REJECTION-WINDOW-OK") == 0) break;
    }
    if (strcmp(worker_local_error_result.summary,
               "WORKER-REJECTION-WINDOW-OK") != 0)
        fprintf(stderr, "worker rejection window summary=%s error=%s\n",
                worker_local_error_result.summary,
                worker_local_error_result.error);
    CHECK(strcmp(worker_local_error_result.summary,
                 "WORKER-REJECTION-WINDOW-OK") == 0);
    script_runtime_destroy(worker_local_error_runtime);
    document_destroy(&worker_local_error_document);
    CHECK(budget.current == 0);

    puts("test: Trusted Types policies are bounded and Worker-realm local");
    PocDocument trusted_types_document;
    CHECK(document_parse(
        &trusted_types_document, &budget, worker_lifecycle_page,
        strlen(worker_lifecycle_page), 8));
    ScriptResult trusted_types_result = {0};
    ScriptRuntime *trusted_types_runtime = script_runtime_create_deferred(
        &trusted_types_document, &budget, 4 * MIB, 1000,
        "https://trusted-types.test/", NULL, &trusted_types_result);
    CHECK(trusted_types_runtime != NULL
          && script_runtime_evaluate_diagnostic(
              trusted_types_runtime,
              "(()=>{let illegal=false,duplicate=false;try{new TrustedHTML}"
              "catch(e){illegal=e instanceof TypeError}const calls=[],p="
              "trustedTypes.createPolicy('main',{createHTML(value,suffix){"
              "calls.push(value+suffix);return value+suffix},createScript:"
              "()=>null,createScriptURL:value=>value});const html="
              "p.createHTML('<b>','!</b>'),script=p.createScript('ignored'),"
              "url=p.createScriptURL('https://trusted-types.test/a.js'),"
              "evalPolicy=trustedTypes.createPolicy('eval',{createScript:v=>v}),"
              "lexical=40,ordinary={toString(){calls.push('coerced');return'0'}},"
              "evalResult=eval(evalPolicy.createScript('lexical+2')),"
              "fake=Object.create(TrustedHTML.prototype),sameA="
              "trustedTypes.createPolicy('same',{createHTML:v=>v+'a'}),sameB="
              "trustedTypes.createPolicy('same',{createHTML:v=>v+'b'}),"
              "duplicatesAllowed=String(sameA.createHTML('x'))==='xa'&&"
              "String(sameB.createHTML('x'))==='xb',def="
              "trustedTypes.createPolicy('default',{createHTML:v=>v});"
              "try{trustedTypes.createPolicy('default',{})}catch(e){duplicate="
              "e instanceof TypeError}const workerSource=\"const p=trustedTypes."
              "createPolicy('default',{createHTML:v=>v+'!',createScript:v=>v}),"
              "v=p.createHTML('w'),lexical=40,evalResult="
              "eval(p.createScript('lexical+2'));"
              "postMessage([typeof trustedTypes,Object.prototype.toString.call("
              "trustedTypes),trustedTypes.defaultPolicy===p,"
              "trustedTypes.isHTML(v),String(v),Object.prototype.toString.call(v),"
              "typeof TrustedScriptURL,evalResult])\",workerURL=URL.createObjectURL("
              "new Blob([workerSource])),worker=new Worker(workerURL);"
              "worker.onmessage=e=>{const local=typeof trustedTypes==='object'"
              "&&Object.prototype.toString.call(trustedTypes)==="
              "'[object TrustedTypePolicyFactory]'&&illegal&&duplicate&&"
              "duplicatesAllowed&&evalResult===42&&eval(ordinary)===ordinary&&"
              "calls.join('')==='<b>!</b>'&&trustedTypes.isHTML(html)&&"
              "!trustedTypes.isHTML(fake)&&String(html)==='<b>!</b>'&&"
              "html.toJSON()==='<b>!</b>'&&String(script)===''&&"
              "trustedTypes.isScript(script)&&trustedTypes.isScriptURL(url)&&"
              "trustedTypes.emptyHTML.toJSON()===''&&"
              "trustedTypes.emptyScript.toJSON()===''&&"
              "trustedTypes.defaultPolicy===def&&trustedTypes.getPropertyType("
              "'script','src')==='TrustedScriptURL'&&trustedTypes.getPropertyType("
              "'div','innerHTML')==='TrustedHTML'&&trustedTypes.getAttributeType("
              "'button','onclick')==='TrustedScript'&&trustedTypes.getAttributeType("
              "'foo','bar')===null;const remote=e.data.join(',')==="
              "'object,[object TrustedTypePolicyFactory],true,true,w!,"
              "[object TrustedHTML],function,42';pocSummary=local&&remote?"
              "'TRUSTED-TYPES-OK':'TRUSTED-TYPES-FAILED:'+e.data.join(',');"
              "worker.terminate();URL.revokeObjectURL(workerURL)}})()",
              "<trusted-types>", &trusted_types_result));
    for (size_t worker_turn = 0; worker_turn < 6; worker_turn++) {
        CHECK(script_runtime_advance(
            trusted_types_runtime, worker_turn, 8,
            &trusted_types_result));
    }
    if (strcmp(trusted_types_result.summary, "TRUSTED-TYPES-OK") != 0) {
        fprintf(stderr, "trusted types summary=%s error=%s\n",
                trusted_types_result.summary, trusted_types_result.error);
    }
    CHECK(strcmp(trusted_types_result.summary, "TRUSTED-TYPES-OK") == 0);
    script_runtime_destroy(trusted_types_runtime);
    document_destroy(&trusted_types_document);
    CHECK(budget.current == 0);

    puts("test: Worker origin and secure-context state follow the creator");
    static const struct {
        const char *url;
        const char *expected;
        bool opaque;
    } worker_environment_cases[] = {
        {"http://worker-insecure.test/",
         "http://worker-insecure.test,false,http://worker-insecure.test",
         false},
        {"https://worker-opaque.test/", "null,true,null", true}
    };
    for (size_t worker_case = 0;
         worker_case < sizeof(worker_environment_cases)
                           / sizeof(worker_environment_cases[0]);
         worker_case++) {
        PocDocument worker_environment_document;
        CHECK(document_parse(
            &worker_environment_document, &budget, worker_lifecycle_page,
            strlen(worker_lifecycle_page), 8));
        ScriptResult worker_environment_result = {0};
        ScriptRuntime *worker_environment_runtime =
            script_runtime_create_deferred(
                &worker_environment_document, &budget, 4 * MIB, 1000,
                worker_environment_cases[worker_case].url, NULL,
                &worker_environment_result);
        MessageOpaqueProbe worker_environment_messages = {0};
        bool worker_environment_scope_ok =
            worker_environment_runtime != NULL
            && (!worker_environment_cases[worker_case].opaque
            || script_runtime_configure_messaging(
                worker_environment_runtime, true, false, true, true,
                count_test_message, &worker_environment_messages));
        bool worker_environment_evaluated =
            worker_environment_runtime != NULL && worker_environment_scope_ok
              && script_runtime_evaluate_diagnostic(
                  worker_environment_runtime,
                  "(()=>{pocSummary='pending';const url=URL.createObjectURL("
                  "new Blob([\"postMessage([origin,isSecureContext,"
                  "location.origin].join(','))\"])),worker=new Worker(url);"
                  "worker.onmessage=event=>{pocSummary=event.data;"
                  "worker.terminate();URL.revokeObjectURL(url)}})()",
                  "<worker-environment>", &worker_environment_result);
        if (!worker_environment_evaluated) {
            fprintf(stderr,
                    "worker environment setup url=%s error=%s context=%s\n",
                    worker_environment_cases[worker_case].url,
                    worker_environment_result.error,
                    worker_environment_result.error_source_context);
        }
        CHECK(worker_environment_evaluated);
        for (size_t worker_turn = 0; worker_turn < 4; worker_turn++) {
            CHECK(script_runtime_advance(
                worker_environment_runtime, worker_turn, 8,
                &worker_environment_result));
        }
        if (strcmp(worker_environment_result.summary,
                   worker_environment_cases[worker_case].expected) != 0) {
            fprintf(stderr,
                    "worker environment url=%s summary=%s error=%s\n",
                    worker_environment_cases[worker_case].url,
                    worker_environment_result.summary,
                    worker_environment_result.error);
        }
        CHECK(strcmp(worker_environment_result.summary,
                     worker_environment_cases[worker_case].expected) == 0);
        script_runtime_destroy(worker_environment_runtime);
        document_destroy(&worker_environment_document);
        CHECK(budget.current == 0);
    }

    puts("test: Worker preserves self and globalThis event handlers");
    PocDocument worker_handler_document;
    CHECK(document_parse(
        &worker_handler_document, &budget, worker_lifecycle_page,
        strlen(worker_lifecycle_page), 8));
    ScriptResult worker_handler_result = {0};
    ScriptRuntime *worker_handler_runtime = script_runtime_create_deferred(
        &worker_handler_document, &budget, 4 * MIB, 1000,
        "https://worker-handlers.test/", NULL, &worker_handler_result);
    CHECK(worker_handler_runtime != NULL
          && script_runtime_evaluate_diagnostic(
              worker_handler_runtime,
              "(()=>{pocSummary='pending';let replies=[];"
              "const done=value=>{replies.push(value);if(replies.length===2)"
              "pocSummary=replies.sort().join(':')};"
              "const selfURL=URL.createObjectURL(new Blob(["
              "\"var URL=self.URL;const TextDecoder=self.TextDecoder;"
              "self.onmessage=e=>self.postMessage('self-'+e.data)\"])),"
              "globalURL=URL.createObjectURL(new Blob(["
              "\"var Blob=globalThis.Blob;let Headers=globalThis.Headers;"
              "globalThis.onmessage=e=>globalThis.postMessage('global-'+e.data)\"])),"
              "a=new Worker(selfURL),b=new Worker(globalURL);"
              "a.onmessage=e=>done(e.data);b.onmessage=e=>done(e.data);"
              "a.postMessage(1);b.postMessage(2);"
              "setTimeout(()=>{a.terminate();b.terminate();"
              "URL.revokeObjectURL(selfURL);URL.revokeObjectURL(globalURL)},20)})()",
              "<worker-handler-bindings>", &worker_handler_result));
    for (size_t worker_turn = 0; worker_turn < 8; worker_turn++) {
        CHECK(script_runtime_advance(
            worker_handler_runtime, worker_turn * 10u, 8,
            &worker_handler_result));
    }
    if (strcmp(worker_handler_result.summary, "global-2:self-1") != 0)
        fprintf(stderr, "worker handler summary=%s error=%s\n",
                worker_handler_result.summary, worker_handler_result.error);
    CHECK(strcmp(worker_handler_result.summary, "global-2:self-1") == 0);
    script_runtime_destroy(worker_handler_runtime);
    document_destroy(&worker_handler_document);
    CHECK(budget.current == 0);

    puts("test: Worker close preserves its current microtask checkpoint");
    PocDocument worker_close_document;
    CHECK(document_parse(
        &worker_close_document, &budget, worker_lifecycle_page,
        strlen(worker_lifecycle_page), 8));
    ScriptResult worker_close_result = {0};
    ScriptRuntime *worker_close_runtime = script_runtime_create_deferred(
        &worker_close_document, &budget, 4 * MIB, 1000,
        "https://worker-close.test/", NULL, &worker_close_result);
    CHECK(worker_close_runtime != NULL
          && script_runtime_evaluate_diagnostic(
              worker_close_runtime,
              "(()=>{const replies=[];pocSummary='pending';"
              "const url=URL.createObjectURL(new Blob(["
              "\"queueMicrotask(()=>postMessage('micro'));"
              "Promise.resolve().then(()=>postMessage('promise'));close()\"])),"
              "worker=new Worker(url);worker.onmessage=event=>{"
              "replies.push(event.data);if(replies.length===2){"
              "pocSummary=replies.sort().join(',');worker.terminate();"
              "URL.revokeObjectURL(url)}}})()",
              "<worker-close-microtasks>", &worker_close_result));
    for (size_t worker_turn = 0; worker_turn < 8; worker_turn++) {
        CHECK(script_runtime_advance(
            worker_close_runtime, worker_turn, 8, &worker_close_result));
    }
    if (strcmp(worker_close_result.summary, "micro,promise") != 0) {
        fprintf(stderr, "worker close summary=%s error=%s\n",
                worker_close_result.summary, worker_close_result.error);
    }
    CHECK(strcmp(worker_close_result.summary, "micro,promise") == 0);
    script_runtime_destroy(worker_close_runtime);
    document_destroy(&worker_close_document);
    CHECK(budget.current == 0);

    puts("test: Worker exposes one worker-global identity without Window DOM");
    PocDocument worker_global_document;
    CHECK(document_parse(
        &worker_global_document, &budget, worker_lifecycle_page,
        strlen(worker_lifecycle_page), 8));
    ScriptResult worker_global_result = {0};
    ScriptRuntime *worker_global_runtime = script_runtime_create_deferred(
        &worker_global_document, &budget, 4 * MIB, 1000,
        "https://worker-global.test/", NULL, &worker_global_result);
    CHECK(worker_global_runtime != NULL
          && script_runtime_evaluate_diagnostic(
              worker_global_runtime,
              "(()=>{pocSummary='pending';const source=\"postMessage(["
              "self===globalThis,self.self===self,self.globalThis===self,"
              "typeof Window,typeof document,typeof self.Window,"
              "typeof self.document]"
              ".join(':'))\","
              "url=URL.createObjectURL(new Blob([source])),worker=new Worker(url);"
              "worker.onmessage=event=>{pocSummary=event.data;worker.terminate();"
              "URL.revokeObjectURL(url)}})()",
              "<worker-global-identity>", &worker_global_result));
    for (size_t worker_turn = 0; worker_turn < 4; worker_turn++) {
        CHECK(script_runtime_advance(
            worker_global_runtime, worker_turn, 8,
            &worker_global_result));
    }
    if (strcmp(worker_global_result.summary,
               "true:true:true:undefined:undefined:undefined:undefined")
        != 0) {
        fprintf(stderr, "worker global summary=%s error=%s\n",
                worker_global_result.summary,
                worker_global_result.error);
    }
    CHECK(strcmp(worker_global_result.summary,
                 "true:true:true:undefined:undefined:undefined:undefined")
          == 0);
    script_runtime_destroy(worker_global_runtime);
    document_destroy(&worker_global_document);
    CHECK(budget.current == 0);

    puts("test: Worker platform objects remain extensible");
    PocDocument worker_platform_extensible_document;
    CHECK(document_parse(
        &worker_platform_extensible_document, &budget, worker_lifecycle_page,
        strlen(worker_lifecycle_page), 8));
    ScriptResult worker_platform_extensible_result = {0};
    ScriptRuntime *worker_platform_extensible_runtime =
        script_runtime_create_deferred(
            &worker_platform_extensible_document, &budget, 4 * MIB, 1000,
            "https://worker-platform.test/", NULL,
            &worker_platform_extensible_result);
    CHECK(worker_platform_extensible_runtime != NULL
          && script_runtime_evaluate_diagnostic(
              worker_platform_extensible_runtime,
              "(()=>{pocSummary='pending';const source=\"'use strict';let "
              "nav='ok',loc='ok';try{navigator.probe=7;Object.defineProperty("
              "navigator,'probe2',{value:8})}catch(e){nav=e.name}try{"
              "location.probe=9;Object.defineProperty(location,'probe2',{"
              "value:10})}catch(e){loc=e.name}postMessage([Object.isExtensible("
              "navigator),navigator.probe,navigator.probe2,nav,Object."
              "isExtensible(location),location.probe,location.probe2,loc,"
              "Object.isFrozen(navigator.languages)].join(':'));close()\","
              "url=URL.createObjectURL(new Blob([source])),worker=new Worker(url);"
              "worker.onmessage=event=>{pocSummary=event.data;worker.terminate();"
              "URL.revokeObjectURL(url)}})()",
              "<worker-platform-extensible>",
              &worker_platform_extensible_result));
    for (size_t worker_turn = 0; worker_turn < 4; worker_turn++) {
        CHECK(script_runtime_advance(
            worker_platform_extensible_runtime, worker_turn, 8,
            &worker_platform_extensible_result));
    }
    if (strcmp(worker_platform_extensible_result.summary,
               "true:7:8:ok:true:9:10:ok:true") != 0) {
        fprintf(stderr, "worker platform extensible summary=%s error=%s\n",
                worker_platform_extensible_result.summary,
                worker_platform_extensible_result.error);
    }
    CHECK(strcmp(worker_platform_extensible_result.summary,
                 "true:7:8:ok:true:9:10:ok:true") == 0);
    script_runtime_destroy(worker_platform_extensible_runtime);
    document_destroy(&worker_platform_extensible_document);
    CHECK(budget.current == 0);

    puts("test: Worker platform accessors match Web IDL descriptors and brands");
    PocDocument worker_platform_accessor_document;
    CHECK(document_parse(
        &worker_platform_accessor_document, &budget, worker_lifecycle_page,
        strlen(worker_lifecycle_page), 8));
    ScriptResult worker_platform_accessor_result = {0};
    ScriptRuntime *worker_platform_accessor_runtime =
        script_runtime_create_deferred(
            &worker_platform_accessor_document, &budget, 4 * MIB, 1000,
            "https://worker-platform-accessor.test/", NULL,
            &worker_platform_accessor_result);
    CHECK(worker_platform_accessor_runtime != NULL
          && script_runtime_evaluate_diagnostic(
              worker_platform_accessor_runtime,
              "(()=>{pocSummary='pending';const source=\"'use strict';const "
              "find=(o,n)=>{for(let c=o;c;c=Object.getPrototypeOf(c)){const d="
              "Object.getOwnPropertyDescriptor(c,n);if(d)return d}},nd=Object."
              "getOwnPropertyDescriptor(WorkerNavigator.prototype,'userAgent'),"
              "ld=Object.getOwnPropertyDescriptor(WorkerLocation.prototype,"
              "'href'),sn=find(self,'navigator'),sl=find(self,'location');let "
              "nb='no-throw',lb='no-throw',tb='no-throw';try{nd.get.call({})}"
              "catch(e){nb=e.name}try{ld.get.call({})}catch(e){lb=e.name}try{"
              "WorkerLocation.prototype.toString.call({href:'fake:'})}catch(e)"
              "{tb=e.name}postMessage([nd.enumerable,nd.configurable,typeof "
              "nd.get,nd.set===undefined,ld.enumerable,ld.configurable,typeof "
              "ld.get,ld.set===undefined,nb,lb,tb,sn.enumerable,sn.configurable,"
              "sn.writable,typeof sn.get,sl.enumerable,sl.configurable,sl."
              "writable,typeof sl.get,navigator.appCodeName,navigator.appName,"
              "navigator.appVersion===navigator.userAgent.slice(8),navigator."
              "product].join(':'));close()\",url=URL."
              "createObjectURL(new Blob([source])),worker=new Worker(url);"
              "worker.onmessage=event=>{pocSummary=event.data;worker.terminate();"
              "URL.revokeObjectURL(url)}})()",
              "<worker-platform-accessors>",
              &worker_platform_accessor_result));
    for (size_t worker_turn = 0; worker_turn < 4; worker_turn++) {
        CHECK(script_runtime_advance(
            worker_platform_accessor_runtime, worker_turn, 8,
            &worker_platform_accessor_result));
    }
    const char *expected_worker_platform_accessors =
        "true:true:function:true:true:true:function:true:TypeError:TypeError:"
        "TypeError:true:true::function:true:true::function:Mozilla:Netscape:"
        "true:Gecko";
    if (strcmp(worker_platform_accessor_result.summary,
               expected_worker_platform_accessors) != 0) {
        fprintf(stderr, "worker platform accessor summary=%s error=%s\n",
                worker_platform_accessor_result.summary,
                worker_platform_accessor_result.error);
    }
    CHECK(strcmp(worker_platform_accessor_result.summary,
                 expected_worker_platform_accessors) == 0);
    script_runtime_destroy(worker_platform_accessor_runtime);
    document_destroy(&worker_platform_accessor_document);
    CHECK(budget.current == 0);

    puts("test: Worker does not inherit arbitrary owner globals");
    PocDocument worker_isolation_document;
    CHECK(document_parse(
        &worker_isolation_document, &budget, worker_lifecycle_page,
        strlen(worker_lifecycle_page), 8));
    ScriptResult worker_isolation_result = {0};
    ScriptRuntime *worker_isolation_runtime = script_runtime_create_deferred(
        &worker_isolation_document, &budget, 4 * MIB, 1000,
        "https://worker-isolation.test/", NULL, &worker_isolation_result);
    CHECK(worker_isolation_runtime != NULL
          && script_runtime_evaluate_diagnostic(
              worker_isolation_runtime,
              "(()=>{pocSummary='pending';globalThis.ownerOnlySentinel=42;"
              "const source=\"postMessage([typeof ownerOnlySentinel,"
              "'ownerOnlySentinel' in self,typeof Event,typeof MessageEvent,"
              "typeof DOMException,typeof AbortController,typeof console,"
              "typeof setTimeout,typeof fetch].join(':'))\","
              "url=URL.createObjectURL(new Blob([source])),worker=new Worker(url);"
              "worker.onmessage=event=>{pocSummary=event.data;worker.terminate();"
              "URL.revokeObjectURL(url);delete globalThis.ownerOnlySentinel}})()",
              "<worker-owner-isolation>", &worker_isolation_result));
    for (size_t worker_turn = 0; worker_turn < 4; worker_turn++) {
        CHECK(script_runtime_advance(
            worker_isolation_runtime, worker_turn, 8,
            &worker_isolation_result));
    }
    if (strcmp(worker_isolation_result.summary,
               "undefined:false:function:function:function:function:object:"
               "function:function") != 0) {
        fprintf(stderr, "worker isolation summary=%s error=%s\n",
                worker_isolation_result.summary,
                worker_isolation_result.error);
    }
    CHECK(strcmp(worker_isolation_result.summary,
                 "undefined:false:function:function:function:function:object:"
                 "function:function") == 0);
    script_runtime_destroy(worker_isolation_runtime);
    document_destroy(&worker_isolation_document);
    CHECK(budget.current == 0);

    puts("test: Worker encoding APIs use worker-realm buffer brands");
    PocDocument worker_encoding_document;
    CHECK(document_parse(
        &worker_encoding_document, &budget, worker_lifecycle_page,
        strlen(worker_lifecycle_page), 8));
    ScriptResult worker_encoding_result = {0};
    ScriptRuntime *worker_encoding_runtime = script_runtime_create_deferred(
        &worker_encoding_document, &budget, 4 * MIB, 1000,
        "https://worker-encoding.test/", NULL, &worker_encoding_result);
    CHECK(worker_encoding_runtime != NULL
          && script_runtime_evaluate_diagnostic(
              worker_encoding_runtime,
              "(()=>{pocSummary='pending';const source=\"let encoded=false,"
              "decoded='',into='',streamed='',direct='';try{const encoder=new TextEncoder(),bytes="
              "encoder.encode('A');encoded=bytes instanceof Uint8Array&&bytes"
              "[0]===65;const target=new Uint8Array(1),result=encoder.encodeInto"
              "('A',target);into=[result.read,result.written,target[0]].join(',');"
              "encoder.encode=()=>{throw new Error('must not call encode')};"
              "const zero=encoder.encodeInto('A'.repeat(262145),new Uint8Array(0)),"
              "astralTarget=new Uint8Array(4),astral=encoder.encodeInto("
              "String.fromCodePoint(0x1f600),astralTarget);direct=[zero.read,"
              "zero.written,astral.read,astral.written,Array.from(astralTarget)."
              "join('.')].join(',');"
              "decoded=new TextDecoder().decode(new Uint8Array([65]).buffer);"
              "const streaming=new TextDecoder(),first=streaming.decode(new "
              "Uint8Array([226]),{stream:true}),middle=streaming.decode(undefined,"
              "{stream:true}),last=streaming.decode(new Uint8Array([130,172]));"
              "streamed=first+middle+last}catch(error){decoded='error:'+error.name}"
              "new Blob([new Uint8Array([65]).buffer]).text().then(blobText=>{"
              "postMessage([encoded,decoded,into,streamed,blobText,direct].join(':'));"
              "close()})\",url=URL.createObjectURL(new "
              "Blob([source])),worker=new Worker(url);worker.onmessage=event=>{"
              "pocSummary=event.data;worker.terminate();URL.revokeObjectURL(url)}})()",
              "<worker-encoding-brands>", &worker_encoding_result));
    for (size_t worker_turn = 0; worker_turn < 6; worker_turn++) {
        CHECK(script_runtime_advance(
            worker_encoding_runtime, worker_turn, 8,
            &worker_encoding_result));
    }
    if (strcmp(worker_encoding_result.summary,
               "true:A:1,1,65:€:A:0,0,2,4,240.159.152.128") != 0) {
        fprintf(stderr, "worker encoding summary=%s error=%s\n",
                worker_encoding_result.summary, worker_encoding_result.error);
    }
    CHECK(strcmp(worker_encoding_result.summary,
                 "true:A:1,1,65:€:A:0,0,2,4,240.159.152.128") == 0);
    script_runtime_destroy(worker_encoding_runtime);
    document_destroy(&worker_encoding_document);
    CHECK(budget.current == 0);

    puts("test: Worker fetch body APIs return worker-realm values");
    PocDocument worker_fetch_realm_document;
    CHECK(document_parse(
        &worker_fetch_realm_document, &budget, worker_lifecycle_page,
        strlen(worker_lifecycle_page), 8));
    ScriptResult worker_fetch_realm_result = {0};
    ScriptRuntime *worker_fetch_realm_runtime = script_runtime_create_deferred(
        &worker_fetch_realm_document, &budget, 4 * MIB, 1000,
        "https://worker-fetch-realm.test/", NULL,
        &worker_fetch_realm_result);
    CHECK(worker_fetch_realm_runtime != NULL
          && script_runtime_evaluate_diagnostic(
              worker_fetch_realm_runtime,
              "(()=>{pocSummary='pending';const source=\"(async()=>{const "
              "response=new Response('{\\\"record\\\":{}}'),jsonPending="
              "response.json(),json=await jsonPending,pair=new Headers({x:'y'})"
              ".entries().next().value,bufferPending=new Response(new Uint8Array"
              "([65])).arrayBuffer(),buffer=await bufferPending,request=new Request"
              "('https://worker-fetch-realm.test/',{method:'POST',body:'{}'}),"
              "requestPending=request.json(),requestJson=await requestPending;"
              "postMessage([jsonPending instanceof Promise,json instanceof Object,"
              "json.record instanceof Object,pair instanceof Array,bufferPending "
              "instanceof Promise,buffer instanceof ArrayBuffer,new Uint8Array"
              "(buffer)[0]===65,requestPending instanceof Promise,requestJson "
              "instanceof Object].join(':'));close()})().catch(error=>postMessage"
              "('error:'+error.name+':'+error.message))\",url=URL.createObjectURL"
              "(new Blob([source])),worker=new Worker(url);worker.onmessage=event=>{"
              "pocSummary=event.data;worker.terminate();URL.revokeObjectURL(url)}})()",
              "<worker-fetch-realm-values>", &worker_fetch_realm_result));
    for (size_t worker_turn = 0; worker_turn < 8; worker_turn++) {
        CHECK(script_runtime_advance(
            worker_fetch_realm_runtime, worker_turn, 8,
            &worker_fetch_realm_result));
    }
    const char *worker_fetch_realm_expected =
        "true:true:true:true:true:true:true:true:true";
    if (strcmp(worker_fetch_realm_result.summary,
               worker_fetch_realm_expected) != 0) {
        fprintf(stderr, "worker fetch realm summary=%s error=%s\n",
                worker_fetch_realm_result.summary,
                worker_fetch_realm_result.error);
    }
    CHECK(strcmp(worker_fetch_realm_result.summary,
                 worker_fetch_realm_expected) == 0);
    script_runtime_destroy(worker_fetch_realm_runtime);
    document_destroy(&worker_fetch_realm_document);
    CHECK(budget.current == 0);

    puts("test: Worker messages use the messaging task source");
    PocDocument worker_message_task_document;
    CHECK(document_parse(
        &worker_message_task_document, &budget, worker_lifecycle_page,
        strlen(worker_lifecycle_page), 8));
    ScriptResult worker_message_task_result = {0};
    ScriptRuntime *worker_message_task_runtime = script_runtime_create_deferred(
        &worker_message_task_document, &budget, 4 * MIB, 1000,
        "https://worker-message-task.test/", NULL,
        &worker_message_task_result);
    CHECK(worker_message_task_runtime != NULL
          && script_runtime_evaluate_diagnostic(
              worker_message_task_runtime,
              "(()=>{pocSummary='pending';const source=\"postMessage('ready');"
              "onmessage=()=>postMessage('echo')\",url=URL.createObjectURL(new "
              "Blob([source])),worker=new Worker(url),order=[],finish=()=>{if("
              "order.length!==2)return;pocSummary=order.join(',');worker.terminate();"
              "URL.revokeObjectURL(url)};worker.onmessage=event=>{if(event.data==="
              "'ready'){let depth=0;const nest=()=>{if(depth++<7){setTimeout(nest,"
              "0);return}setTimeout(()=>{order.push('timer');finish()},0);worker."
              "postMessage('go')};nest();return}order.push('message');finish()}})()",
              "<worker-message-task-source>", &worker_message_task_result));
    for (size_t worker_turn = 0; worker_turn < 24; worker_turn++) {
        CHECK(script_runtime_advance(
            worker_message_task_runtime, worker_turn, 8,
            &worker_message_task_result));
    }
    if (strcmp(worker_message_task_result.summary, "message,timer") != 0) {
        fprintf(stderr, "worker message task summary=%s error=%s\n",
                worker_message_task_result.summary,
                worker_message_task_result.error);
    }
    CHECK(strcmp(worker_message_task_result.summary, "message,timer") == 0);
    script_runtime_destroy(worker_message_task_runtime);
    document_destroy(&worker_message_task_document);
    CHECK(budget.current == 0);

    puts("test: Worker structured clone creates own data properties");
    PocDocument worker_clone_property_document;
    CHECK(document_parse(
        &worker_clone_property_document, &budget, worker_lifecycle_page,
        strlen(worker_lifecycle_page), 8));
    ScriptResult worker_clone_property_result = {0};
    ScriptRuntime *worker_clone_property_runtime =
        script_runtime_create_deferred(
            &worker_clone_property_document, &budget, 4 * MIB, 1000,
            "https://worker-clone-property.test/", NULL,
            &worker_clone_property_result);
    CHECK(worker_clone_property_runtime != NULL
          && script_runtime_evaluate_diagnostic(
              worker_clone_property_runtime,
              "(()=>{pocSummary='pending';let ownerSetterHits=0;"
              "Object.defineProperty(Object.prototype,'workerTrap',{"
              "configurable:true,set(){ownerSetterHits++}});"
              "const source=\"let workerSetterHits=0;"
              "Object.defineProperty(Object.prototype,'ownerTrap',{"
              "configurable:true,set(){workerSetterHits++}});"
              "const shared={ready:true},out={a:shared,b:shared};out.self=out;"
              "Object.defineProperty(out,'workerTrap',{configurable:true,"
              "enumerable:true,writable:true,value:{ready:true}});"
              "Object.defineProperty(out,'__proto__',{configurable:true,"
              "enumerable:true,writable:true,value:{marker:true}});"
              "postMessage({kind:'probe',out});onmessage=e=>{const v=e.data;"
              "const ok=workerSetterHits===0&&"
              "Object.prototype.hasOwnProperty.call(v,'ownerTrap')&&"
              "v.ownerTrap.ready&&Object.prototype.hasOwnProperty.call(v,'__proto__')"
              "&&v.__proto__.marker&&Object.getPrototypeOf(v)===Object.prototype"
              "&&v.a===v.b&&v.self===v;postMessage({kind:'done',ok})}\","
              "url=URL.createObjectURL(new Blob([source])),worker=new Worker(url);"
              "worker.onmessage=e=>{if(e.data.kind==='probe'){const v=e.data.out;"
              "const ok=ownerSetterHits===0&&"
              "Object.prototype.hasOwnProperty.call(v,'workerTrap')&&"
              "v.workerTrap.ready&&Object.prototype.hasOwnProperty.call(v,'__proto__')"
              "&&v.__proto__.marker&&Object.getPrototypeOf(v)===Object.prototype"
              "&&v.a===v.b&&v.self===v;const shared={ready:true},reply={a:shared,b:shared};"
              "reply.self=reply;Object.defineProperty(reply,'ownerTrap',{"
              "configurable:true,enumerable:true,writable:true,value:{ready:true}});"
              "Object.defineProperty(reply,'__proto__',{configurable:true,"
              "enumerable:true,writable:true,value:{marker:true}});"
              "if(ok)worker.postMessage(reply);else finish(false)}else finish(e.data.ok)};"
              "const finish=ok=>{delete Object.prototype.workerTrap;worker.terminate();"
              "URL.revokeObjectURL(url);pocSummary=ok?'CLONE-PROPERTIES-OK':"
              "'CLONE-PROPERTIES-BAD'}})()",
              "<worker-clone-properties>", &worker_clone_property_result));
    for (size_t worker_turn = 0; worker_turn < 8; worker_turn++) {
        CHECK(script_runtime_advance(
            worker_clone_property_runtime, worker_turn, 8,
            &worker_clone_property_result));
    }
    if (strcmp(worker_clone_property_result.summary,
               "CLONE-PROPERTIES-OK") != 0) {
        fprintf(stderr, "worker clone property summary=%s error=%s\n",
                worker_clone_property_result.summary,
                worker_clone_property_result.error);
    }
    CHECK(strcmp(worker_clone_property_result.summary,
                 "CLONE-PROPERTIES-OK") == 0);
    script_runtime_destroy(worker_clone_property_runtime);
    document_destroy(&worker_clone_property_document);
    CHECK(budget.current == 0);

    puts("test: Worker structured clone flattens custom data prototypes");
    PocDocument worker_custom_clone_document;
    CHECK(document_parse(
        &worker_custom_clone_document, &budget, worker_lifecycle_page,
        strlen(worker_lifecycle_page), 8));
    ScriptResult worker_custom_clone_result = {0};
    ScriptRuntime *worker_custom_clone_runtime =
        script_runtime_create_deferred(
            &worker_custom_clone_document, &budget, 4 * MIB, 1000,
            "https://worker-custom-clone.test/", NULL,
            &worker_custom_clone_result);
    CHECK(worker_custom_clone_runtime != NULL
          && script_runtime_evaluate_diagnostic(
              worker_custom_clone_runtime,
              "(()=>{pocSummary='pending';let reads=0;class Packet{constructor(){"
              "const buffer=new ArrayBuffer(8);this.left=new Uint8Array(buffer,0,4);"
              "this.right=new Uint8Array(buffer,4,4);this.left[0]=7;this.self=this;"
              "Object.defineProperty(this,'once',{enumerable:true,get(){reads++;"
              "return 11}})}}const source=`onmessage=e=>{const v=e.data,ok="
              "Object.getPrototypeOf(v)===Object.prototype&&v.self===v&&"
              "v.left.buffer===v.right.buffer&&v.left[0]===7&&v.once===11;"
              "class Reply{constructor(){this.ok=ok;this.self=this}}"
              "postMessage(new Reply())}`,url=URL.createObjectURL("
              "new Blob([source])),worker=new Worker(url),finish=(value)=>{"
              "worker.terminate();URL.revokeObjectURL(url);pocSummary=value};"
              "worker.onmessage=e=>{const v=e.data;finish(reads===1&&v.ok"
              "&&v.self===v&&Object.getPrototypeOf(v)===Object.prototype"
              "?'CLONE-CUSTOM-OK':'CLONE-CUSTOM-BAD')};try{worker.postMessage("
              "new Packet())}catch(error){finish('CLONE-CUSTOM-REJECTED:'"
              "+error.name)}})()",
              "<worker-custom-clone>", &worker_custom_clone_result));
    for (size_t worker_turn = 0; worker_turn < 8; worker_turn++) {
        CHECK(script_runtime_advance(
            worker_custom_clone_runtime, worker_turn, 8,
            &worker_custom_clone_result));
    }
    if (strcmp(worker_custom_clone_result.summary,
               "CLONE-CUSTOM-OK") != 0) {
        fprintf(stderr, "worker custom clone summary=%s error=%s\n",
                worker_custom_clone_result.summary,
                worker_custom_clone_result.error);
    }
    CHECK(strcmp(worker_custom_clone_result.summary,
                 "CLONE-CUSTOM-OK") == 0);
    script_runtime_destroy(worker_custom_clone_runtime);
    document_destroy(&worker_custom_clone_document);
    CHECK(budget.current == 0);

    puts("test: Worker structured clone ignores user toStringTag accessors");
    PocDocument worker_clone_tag_document;
    CHECK(document_parse(
        &worker_clone_tag_document, &budget, worker_lifecycle_page,
        strlen(worker_lifecycle_page), 8));
    ScriptResult worker_clone_tag_result = {0};
    ScriptRuntime *worker_clone_tag_runtime = script_runtime_create_deferred(
        &worker_clone_tag_document, &budget, 4 * MIB, 1000,
        "https://worker-clone-tag.test/", NULL, &worker_clone_tag_result);
    CHECK(worker_clone_tag_runtime != NULL
          && script_runtime_evaluate_diagnostic(
              worker_clone_tag_runtime,
              "(()=>{pocSummary='pending';let reads=0;class Packet{constructor(){"
              "this.answer=42}get [Symbol.toStringTag](){reads++;return 'Packet'}}"
              "const source=`onmessage=e=>postMessage({plain:"
              "Object.getPrototypeOf(e.data)===Object.prototype,answer:e.data.answer})`,"
              "url=URL.createObjectURL(new Blob([source])),worker=new Worker(url),"
              "finish=value=>{worker.terminate();URL.revokeObjectURL(url);"
              "pocSummary=value};worker.onmessage=e=>finish(reads===0&&e.data.plain"
              "&&e.data.answer===42?'CLONE-TAG-OK':'CLONE-TAG-BAD');"
              "try{worker.postMessage(new Packet())}catch(error){"
              "finish('CLONE-TAG-REJECTED:'+error.name+':'+reads)}})()",
              "<worker-clone-tag>", &worker_clone_tag_result));
    for (size_t worker_turn = 0; worker_turn < 8; worker_turn++) {
        CHECK(script_runtime_advance(
            worker_clone_tag_runtime, worker_turn, 8,
            &worker_clone_tag_result));
    }
    if (strcmp(worker_clone_tag_result.summary, "CLONE-TAG-OK") != 0) {
        fprintf(stderr, "worker clone tag summary=%s error=%s\n",
                worker_clone_tag_result.summary,
                worker_clone_tag_result.error);
    }
    CHECK(strcmp(worker_clone_tag_result.summary, "CLONE-TAG-OK") == 0);
    script_runtime_destroy(worker_clone_tag_runtime);
    document_destroy(&worker_clone_tag_document);
    CHECK(budget.current == 0);

    puts("test: Worker structured clone rejects Proxy without traps");
    CHECK(document_parse(
        &worker_clone_tag_document, &budget, worker_lifecycle_page,
        strlen(worker_lifecycle_page), 8));
    memset(&worker_clone_tag_result, 0, sizeof(worker_clone_tag_result));
    worker_clone_tag_runtime = script_runtime_create_deferred(
        &worker_clone_tag_document, &budget, 4 * MIB, 1000,
        "https://worker-clone-proxy.test/", NULL,
        &worker_clone_tag_result);
    CHECK(worker_clone_tag_runtime != NULL
          && script_runtime_evaluate_diagnostic(
              worker_clone_tag_runtime,
              "(()=>{let traps=0,name='none';const proxy=new Proxy({answer:42},"
              "{getPrototypeOf(){traps++;return Object.prototype},ownKeys(){"
              "traps++;return ['answer']},get(){traps++;return 42}});try{"
              "structuredClone(proxy)}catch(error){name=error.name}pocSummary="
              "name==='DataCloneError'&&traps===0?'CLONE-PROXY-OK':"
              "'CLONE-PROXY-BAD:'+name+':'+traps})()",
              "<worker-clone-proxy>", &worker_clone_tag_result));
    CHECK(strcmp(worker_clone_tag_result.summary, "CLONE-PROXY-OK") == 0);
    script_runtime_destroy(worker_clone_tag_runtime);
    document_destroy(&worker_clone_tag_document);
    CHECK(budget.current == 0);

    puts("test: Worker messages preserve undefined separately from null");
    PocDocument worker_undefined_document;
    CHECK(document_parse(
        &worker_undefined_document, &budget, worker_lifecycle_page,
        strlen(worker_lifecycle_page), 8));
    ScriptResult worker_undefined_result = {0};
    ScriptRuntime *worker_undefined_runtime = script_runtime_create_deferred(
        &worker_undefined_document, &budget, 4 * MIB, 1000,
        "https://worker-undefined.test/", NULL, &worker_undefined_result);
    CHECK(worker_undefined_runtime != NULL
          && script_runtime_evaluate_diagnostic(
              worker_undefined_runtime,
              "(()=>{pocSummary='pending';const source=`let stage=0;"
              "postMessage(undefined);onmessage=e=>{if(stage++===0)"
              "postMessage(e.data===undefined?null:'bad-undefined');else "
              "postMessage(e.data===null?'ok':'bad-null')}`,url="
              "URL.createObjectURL(new Blob([source])),worker=new Worker(url);"
              "let stage=0;worker.onmessage=e=>{if(stage++===0){if(e.data!=="
              "undefined){pocSummary='BAD-OUTBOUND';return}worker.postMessage("
              "undefined)}else if(stage===2){if(e.data!==null){pocSummary="
              "'BAD-NULL';return}worker.postMessage(null)}else{pocSummary="
              "e.data==='ok'?'WORKER-UNDEFINED-OK':'WORKER-UNDEFINED-BAD';"
              "worker.terminate();URL.revokeObjectURL(url)}}})()",
              "<worker-undefined>", &worker_undefined_result));
    for (size_t worker_turn = 0; worker_turn < 10; worker_turn++) {
        CHECK(script_runtime_advance(
            worker_undefined_runtime, worker_turn, 8,
            &worker_undefined_result));
    }
    if (strcmp(worker_undefined_result.summary,
               "WORKER-UNDEFINED-OK") != 0) {
        fprintf(stderr, "worker undefined summary=%s error=%s\n",
                worker_undefined_result.summary,
                worker_undefined_result.error);
    }
    CHECK(strcmp(worker_undefined_result.summary,
                 "WORKER-UNDEFINED-OK") == 0);
    script_runtime_destroy(worker_undefined_runtime);
    document_destroy(&worker_undefined_document);
    CHECK(budget.current == 0);

    puts("test: Crypto interfaces are branded and Worker-local");
    PocDocument worker_crypto_document;
    CHECK(document_parse(
        &worker_crypto_document, &budget, worker_lifecycle_page,
        strlen(worker_lifecycle_page), 8));
    ScriptResult worker_crypto_result = {0};
    ScriptRuntime *worker_crypto_runtime = script_runtime_create_deferred(
        &worker_crypto_document, &budget, 4 * MIB, 1000,
        "https://worker-crypto.test/", NULL, &worker_crypto_result);
    CHECK(worker_crypto_runtime != NULL
          && script_runtime_evaluate_diagnostic(
              worker_crypto_runtime,
              "(()=>{pocSummary='pending';let constructors=0,illegal=0;"
              "try{new Crypto}catch(e){if(e instanceof TypeError)constructors++}"
              "try{new SubtleCrypto}catch(e){if(e instanceof TypeError)constructors++}"
              "try{Crypto.prototype.getRandomValues.call({},new Uint8Array(1))}"
              "catch(e){if(e instanceof TypeError)illegal++}"
              "const illegalPromise=SubtleCrypto.prototype.digest.call({},'SHA-256',"
              "new Uint8Array());let digestRejected=false;illegalPromise.then(()=>{},"
              "error=>{digestRejected=error instanceof TypeError});"
              "const ownerOk=crypto instanceof Crypto&&crypto.subtle instanceof SubtleCrypto"
              "&&Object.prototype.toString.call(crypto)==='[object Crypto]'"
              "&&Object.prototype.toString.call(crypto.subtle)==='[object SubtleCrypto]'"
              "&&constructors===2&&illegal===1&&illegalPromise instanceof Promise;"
              "crypto.ownerOnly=1;const source=\""
              "const bytes=new Uint8Array(4);crypto.getRandomValues(bytes);"
              "const raw=new ArrayBuffer(6),all=new Uint8Array(raw);"
              "all.set([1,2,3,4,5,6]);Promise.all(["
              "crypto.subtle.digest('SHA-256',raw),"
              "crypto.subtle.digest('SHA-256',all),"
              "crypto.subtle.digest('SHA-256',new DataView(raw,1,4)),"
              "crypto.subtle.digest('SHA-256',new Uint8Array(raw,1,4))"
              "]).then(hashes=>{const same=(a,b)=>{a=new Uint8Array(a);"
              "b=new Uint8Array(b);return a.length===b.length&&"
              "a.every((v,i)=>v===b[i])};postMessage(["
              "crypto instanceof Crypto,crypto.subtle instanceof SubtleCrypto,"
              "Object.prototype.toString.call(crypto)==='[object Crypto]',"
              "Object.prototype.toString.call(crypto.subtle)==='[object SubtleCrypto]',"
              "!('ownerOnly' in crypto),bytes.some(Boolean),"
              "hashes.every(hash=>hash instanceof ArrayBuffer),"
              "hashes.every(hash=>Object.getPrototypeOf(hash)===ArrayBuffer.prototype),"
              "hashes.every(hash=>hash.byteLength===32),"
              "same(hashes[0],hashes[1]),same(hashes[2],hashes[3])"
              "].map(Number).join(''))},error=>postMessage('ERR-'+"
              "error.name+'-'+String(error.message)))\","
              "url=URL.createObjectURL(new Blob([source])),worker=new Worker(url);"
              "worker.onmessage=e=>{delete crypto.ownerOnly;pocSummary=ownerOk&&"
              "digestRejected&&"
              "e.data==='11111111111'?'WORKER-CRYPTO-OK':'WORKER-CRYPTO-BAD-'+"
              "String(e.data);worker.terminate();"
              "URL.revokeObjectURL(url)}})()",
              "<worker-crypto-interfaces>", &worker_crypto_result));
    for (size_t worker_turn = 0; worker_turn < 8; worker_turn++) {
        CHECK(script_runtime_advance(
            worker_crypto_runtime, worker_turn, 8, &worker_crypto_result));
    }
    if (strcmp(worker_crypto_result.summary, "WORKER-CRYPTO-OK") != 0) {
        fprintf(stderr, "worker crypto summary=%s error=%s\n",
                worker_crypto_result.summary, worker_crypto_result.error);
    }
    CHECK(strcmp(worker_crypto_result.summary, "WORKER-CRYPTO-OK") == 0);
    script_runtime_destroy(worker_crypto_runtime);
    document_destroy(&worker_crypto_document);
    CHECK(budget.current == 0);

    puts("test: SubtleCrypto digest supports SHA-1, SHA-384 and SHA-512");
    PocDocument digest_document;
    CHECK(document_parse(
        &digest_document, &budget, worker_lifecycle_page,
        strlen(worker_lifecycle_page), 8));
    ScriptResult digest_result = {0};
    ScriptRuntime *digest_runtime = script_runtime_create_deferred(
        &digest_document, &budget, 4 * MIB, 1000,
        "https://digest.test/", NULL, &digest_result);
    /* FIPS 180 "abc" vectors, the empty SHA-1 vector, case-insensitive and
       object-form names, and an unsupported algorithm. */
    CHECK(digest_runtime != NULL
          && script_runtime_evaluate_diagnostic(
              digest_runtime,
              "(()=>{pocSummary='pending';const abc=new TextEncoder()"
              ".encode('abc'),hex=b=>Array.from(new Uint8Array(b),"
              "v=>v.toString(16).padStart(2,'0')).join('');"
              "const md5=crypto.subtle.digest('MD5',abc).then(()=>'resolved',"
              "e=>e.name);Promise.all([crypto.subtle.digest('SHA-1',abc),"
              "crypto.subtle.digest('sha-1',new Uint8Array()),"
              "crypto.subtle.digest('SHA-256',abc),"
              "crypto.subtle.digest({name:'SHA-384'},abc),"
              "crypto.subtle.digest('Sha-512',abc.buffer),md5])"
              ".then(r=>{const want=["
              "'a9993e364706816aba3e25717850c26c9cd0d89d',"
              "'da39a3ee5e6b4b0d3255bfef95601890afd80709',"
              "'ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad',"
              "'cb00753f45a35e8bb5a03d699ac65007272c32ab0eded163'+"
              "'1a8b605a43ff5bed8086072ba1e7cc2358baeca134c825a7',"
              "'ddaf35a193617abacc417349ae20413112e6fa4e89a97ea20a9eeee64b55d39a'+"
              "'2192992a274fc1a836ba3c23a3feebbd454d4423643ce80e2a9ac94fa54ca49f'];"
              "const bad=want.findIndex((w,i)=>hex(r[i])!==w);"
              "pocSummary=bad<0&&r[5]==='NotSupportedError'?'DIGEST-OK':"
              "'DIGEST-BAD-'+bad+'-'+r[5]},e=>pocSummary='DIGEST-'+e.name+'-'+"
              "String(e.message))})()",
              "<subtle-digest-algorithms>", &digest_result));
    for (size_t digest_turn = 0; digest_turn < 4; digest_turn++) {
        CHECK(script_runtime_advance(
            digest_runtime, digest_turn, 4, &digest_result));
    }
    if (strcmp(digest_result.summary, "DIGEST-OK") != 0) {
        fprintf(stderr, "digest summary=%s error=%s\n",
                digest_result.summary, digest_result.error);
    }
    CHECK(strcmp(digest_result.summary, "DIGEST-OK") == 0);
    script_runtime_destroy(digest_runtime);
    document_destroy(&digest_document);
    CHECK(budget.current == 0);

    puts("test: Worker clock is isolated from the owner performance object");
    PocDocument worker_clock_document;
    CHECK(document_parse(
        &worker_clock_document, &budget, worker_lifecycle_page,
        strlen(worker_lifecycle_page), 8));
    ScriptResult worker_clock_result = {0};
    script_runtime_configure_deterministic_replay(true, 0x434c4f434bull);
    ScriptRuntime *worker_clock_runtime = script_runtime_create_deferred(
        &worker_clock_document, &budget, 4 * MIB, 1000,
        "https://worker-clock.test/", NULL, &worker_clock_result);
    CHECK(worker_clock_runtime != NULL
          && script_runtime_evaluate_diagnostic(
              worker_clock_runtime,
              "(()=>{pocSummary='pending';const source="
              "\"postMessage({kind:'first',time:performance.now()});"
              "onmessage=()=>setTimeout(()=>postMessage({kind:'second',"
              "time:performance.now()}),5)\",url=URL.createObjectURL("
              "new Blob([source])),worker=new Worker(url);let first=0;"
              "worker.onmessage=e=>{if(e.data.kind==='first'){first=e.data.time;"
              "Object.defineProperty(performance,'now',{configurable:true,"
              "writable:true,value:()=>0});worker.postMessage('again')}else{"
              "delete performance.now;"
              "pocSummary=e.data.time>first?'WORKER-CLOCK-OK':"
              "'WORKER-CLOCK-BAD';worker.terminate();URL.revokeObjectURL(url)}}})()",
              "<worker-clock-isolation>", &worker_clock_result));
    for (size_t worker_turn = 0; worker_turn < 12; worker_turn++) {
        CHECK(script_runtime_advance(
            worker_clock_runtime, 2, 8, &worker_clock_result));
    }
    if (strcmp(worker_clock_result.summary, "WORKER-CLOCK-OK") != 0) {
        fprintf(stderr, "worker clock summary=%s error=%s\n",
                worker_clock_result.summary, worker_clock_result.error);
    }
    CHECK(strcmp(worker_clock_result.summary, "WORKER-CLOCK-OK") == 0
          && worker_clock_result.root_workers == 0u
          && worker_clock_result.root_worker_starts == 1u
          && worker_clock_result.root_worker_start_completions == 1u
          && worker_clock_result.root_worker_start_failures == 0u
          && worker_clock_result.root_worker_timer_callbacks == 1u
          && worker_clock_result.root_worker_pending_timers == 0u
          && worker_clock_result.root_worker_inbound_queued == 1u
          && worker_clock_result.root_worker_inbound_delivered == 1u
          && worker_clock_result.root_worker_inbound_dropped == 0u
          && worker_clock_result.root_worker_outbound_queued == 2u
          && worker_clock_result.root_worker_outbound_delivered == 2u
          && worker_clock_result.root_worker_outbound_dropped == 0u
          && worker_clock_result.root_worker_terminations == 1u
          && worker_clock_result.root_worker_last_termination_reason == 1u
          && worker_clock_result.root_worker_last_task_ms > 0);
    script_runtime_destroy(worker_clock_runtime);
    script_runtime_configure_deterministic_replay(false, 0);
    document_destroy(&worker_clock_document);
    CHECK(budget.current == 0);

    puts("test: event callbacks use intrinsic invocation and one handle lookup");
    PocDocument event_callback_document;
    CHECK(document_parse(
        &event_callback_document, &budget, worker_lifecycle_page,
        strlen(worker_lifecycle_page), 8));
    ScriptResult event_callback_result = {0};
    ScriptRuntime *event_callback_runtime = script_runtime_create_deferred(
        &event_callback_document, &budget, 4 * MIB, 1000,
        "https://event-callback.test/", NULL, &event_callback_result);
    CHECK(event_callback_runtime != NULL
          && script_runtime_evaluate_diagnostic(
              event_callback_runtime,
              "(()=>{pocSummary='pending';let poisonedReads=0,functionRuns=0,"
              "handleReads=0,objectRuns=0,propertyRuns=0;const poisoned=function(){functionRuns++};"
              "Object.defineProperties(poisoned,{call:{get(){poisonedReads++;"
              "throw Error('call getter used')}},apply:{get(){poisonedReads++;"
              "throw Error('apply getter used')}}});addEventListener('probe',"
              "poisoned);dispatchEvent(new Event('probe'));const listener={get "
              "handleEvent(){handleReads++;return handleReads===1?function(){"
              "if(this===listener)objectRuns++}:undefined}};addEventListener("
              "'object-probe',listener);dispatchEvent(new Event('object-probe'));"
              "dispatchEvent(new Event('object-probe'));const propertyPoisoned="
              "function(){propertyRuns++};Object.defineProperty(propertyPoisoned,"
              "'call',{get(){poisonedReads++;throw Error('property call getter used')}});"
              "onmessage=propertyPoisoned;dispatchEvent(new MessageEvent('message'));"
              "onmessage=null;const url=URL."
              "createObjectURL(new Blob([\"postMessage('ready');close()\"])),"
              "worker=new Worker(url);worker.addEventListener('message',poisoned);"
              "worker.addEventListener('message',()=>{pocSummary=[poisonedReads,"
              "functionRuns,handleReads,objectRuns,propertyRuns].join(':');worker.terminate();"
              "URL.revokeObjectURL(url)})})()",
              "<event-callback-intrinsics>", &event_callback_result));
    for (size_t callback_turn = 0; callback_turn < 6; callback_turn++) {
        CHECK(script_runtime_advance(
            event_callback_runtime, callback_turn, 8,
            &event_callback_result));
    }
    if (strcmp(event_callback_result.summary, "0:2:2:1:1") != 0) {
        fprintf(stderr, "event callback summary=%s error=%s uncaught=%zu\n",
                event_callback_result.summary, event_callback_result.error,
                event_callback_result.uncaught_callback_errors);
    }
    CHECK(strcmp(event_callback_result.summary, "0:2:2:1:1") == 0);
    script_runtime_destroy(event_callback_runtime);
    document_destroy(&event_callback_document);
    CHECK(budget.current == 0);

    puts("test: page and Worker intervals can cancel their active callback");
    PocDocument interval_cancel_document;
    CHECK(document_parse(
        &interval_cancel_document, &budget, worker_lifecycle_page,
        strlen(worker_lifecycle_page), 8));
    ScriptResult interval_cancel_result = {0};
    ScriptRuntime *interval_cancel_runtime = script_runtime_create_deferred(
        &interval_cancel_document, &budget, 4 * MIB, 1000,
        "https://interval-cancel.test/", NULL, &interval_cancel_result);
    CHECK(interval_cancel_runtime != NULL
          && script_runtime_evaluate_diagnostic(
              interval_cancel_runtime,
              "(()=>{pocSummary='pending';let a=0,b=0,aid=0,bid=0;"
              "aid=setInterval(()=>{a++;clearInterval(aid)},1);"
              "bid=setInterval(()=>{b++;clearTimeout(bid)},1);"
              "const source=\"let a=0,b=0,aid=0,bid=0;"
              "aid=setInterval(()=>{a++;clearInterval(aid)},1);"
              "bid=setInterval(()=>{b++;clearTimeout(bid)},1);"
              "setTimeout(()=>postMessage(a+','+b),6)\","
              "url=URL.createObjectURL(new Blob([source])),worker=new Worker(url);"
              "worker.onmessage=event=>{const workerCounts=event.data;"
              "worker.terminate();URL.revokeObjectURL(url);"
              "setTimeout(()=>{pocSummary=[a,b,workerCounts,"
              "__tilefinchSchedulerSnapshot()[2]].join(':')},10)}})()",
              "<active-interval-cancel>", &interval_cancel_result));
    for (size_t interval_turn = 0; interval_turn < 12; interval_turn++) {
        CHECK(script_runtime_advance(
            interval_cancel_runtime, 5, 16, &interval_cancel_result));
    }
    if (strcmp(interval_cancel_result.summary, "1:1:1,1:0") != 0) {
        fprintf(stderr, "active interval cancel summary=%s error=%s\n",
                interval_cancel_result.summary, interval_cancel_result.error);
    }
    CHECK(strcmp(interval_cancel_result.summary, "1:1:1,1:0") == 0);
    script_runtime_destroy(interval_cancel_runtime);
    document_destroy(&interval_cancel_document);
    CHECK(budget.current == 0);

    puts("test: Worker timer cancellation is isolated from owner timers");
    PocDocument worker_timer_isolation_document;
    CHECK(document_parse(
        &worker_timer_isolation_document, &budget, worker_lifecycle_page,
        strlen(worker_lifecycle_page), 8));
    ScriptResult worker_timer_isolation_result = {0};
    ScriptRuntime *worker_timer_isolation_runtime =
        script_runtime_create_deferred(
            &worker_timer_isolation_document, &budget, 4 * MIB, 1000,
            "https://worker-timer-isolation.test/", NULL,
            &worker_timer_isolation_result);
    CHECK(worker_timer_isolation_runtime != NULL
          && script_runtime_evaluate_diagnostic(
              worker_timer_isolation_runtime,
              "(()=>{pocSummary='pending';let fired=0;const ownerTimer="
              "setTimeout(()=>{fired=1},4),source=\"onmessage=e=>{"
              "clearTimeout(e.data);clearInterval(e.data);"
              "postMessage('cleared')}\",url=URL.createObjectURL("
              "new Blob([source])),worker=new Worker(url);worker.onmessage=()=>{"
              "setTimeout(()=>{pocSummary=fired===1?"
              "'WORKER-TIMER-ISOLATION-OK':'WORKER-TIMER-ISOLATION-BAD';"
              "worker.terminate();URL.revokeObjectURL(url)},8)};"
              "worker.postMessage(ownerTimer)})()",
              "<worker-timer-isolation>", &worker_timer_isolation_result));
    for (size_t timer_isolation_turn = 0; timer_isolation_turn < 12;
         timer_isolation_turn++) {
        CHECK(script_runtime_advance(
            worker_timer_isolation_runtime, 4, 16,
            &worker_timer_isolation_result));
    }
    if (strcmp(worker_timer_isolation_result.summary,
               "WORKER-TIMER-ISOLATION-OK") != 0) {
        fprintf(stderr, "worker timer isolation summary=%s error=%s\n",
                worker_timer_isolation_result.summary,
                worker_timer_isolation_result.error);
    }
    CHECK(strcmp(worker_timer_isolation_result.summary,
                 "WORKER-TIMER-ISOLATION-OK") == 0);
    script_runtime_destroy(worker_timer_isolation_runtime);
    document_destroy(&worker_timer_isolation_document);
    CHECK(budget.current == 0);

    puts("test: Worker timers invoke callbacks through a captured intrinsic");
    PocDocument worker_timer_intrinsic_document;
    CHECK(document_parse(
        &worker_timer_intrinsic_document, &budget, worker_lifecycle_page,
        strlen(worker_lifecycle_page), 8));
    ScriptResult worker_timer_intrinsic_result = {0};
    ScriptRuntime *worker_timer_intrinsic_runtime =
        script_runtime_create_deferred(
            &worker_timer_intrinsic_document, &budget, 4 * MIB, 1000,
            "https://worker-timer-intrinsic.test/", NULL,
            &worker_timer_intrinsic_result);
    CHECK(worker_timer_intrinsic_runtime != NULL
          && script_runtime_evaluate_diagnostic(
              worker_timer_intrinsic_runtime,
              "(()=>{pocSummary='pending';const source=`const callback="
              "function(a,b){postMessage(this===self&&a===7&&b===9?'OK':'BAD')};"
              "Object.defineProperty(callback,'apply',{get(){throw Error('poison')}});"
              "setTimeout(callback,0,7,9)`,url=URL.createObjectURL(new "
              "Blob([source])),worker=new Worker(url);worker.onmessage=event=>{"
              "pocSummary='WORKER-TIMER-INTRINSIC-'+event.data;worker.terminate();"
              "URL.revokeObjectURL(url)}})()",
              "<worker-timer-intrinsic>", &worker_timer_intrinsic_result));
    for (size_t timer_intrinsic_turn = 0; timer_intrinsic_turn < 8;
         timer_intrinsic_turn++) {
        CHECK(script_runtime_advance(
            worker_timer_intrinsic_runtime, 4, 16,
            &worker_timer_intrinsic_result));
    }
    if (strcmp(worker_timer_intrinsic_result.summary,
               "WORKER-TIMER-INTRINSIC-OK") != 0) {
        fprintf(stderr, "worker timer intrinsic summary=%s error=%s\n",
                worker_timer_intrinsic_result.summary,
                worker_timer_intrinsic_result.error);
    }
    CHECK(strcmp(worker_timer_intrinsic_result.summary,
                 "WORKER-TIMER-INTRINSIC-OK") == 0);
    script_runtime_destroy(worker_timer_intrinsic_runtime);
    document_destroy(&worker_timer_intrinsic_document);
    CHECK(budget.current == 0);

    puts("test: Worker string timers compile in their own global scope");
    CHECK(document_parse(
        &worker_timer_intrinsic_document, &budget, worker_lifecycle_page,
        strlen(worker_lifecycle_page), 8));
    memset(&worker_timer_intrinsic_result, 0,
           sizeof(worker_timer_intrinsic_result));
    worker_timer_intrinsic_runtime = script_runtime_create_deferred(
        &worker_timer_intrinsic_document, &budget, 4 * MIB, 1000,
        "https://worker-string-timer.test/", NULL,
        &worker_timer_intrinsic_result);
    CHECK(worker_timer_intrinsic_runtime != NULL
          && script_runtime_evaluate_diagnostic(
              worker_timer_intrinsic_runtime,
              "(()=>{pocSummary='pending';const source=\"self.marker='worker';"
              "setTimeout(\\\"postMessage([this===self,marker,typeof document]"
              ".join(':'))\\\",0)\",url=URL.createObjectURL(new Blob([source])),"
              "worker=new Worker(url);worker.onmessage=event=>{pocSummary="
              "event.data;worker.terminate();URL.revokeObjectURL(url)}})()",
              "<worker-string-timer>", &worker_timer_intrinsic_result));
    for (size_t string_timer_turn = 0; string_timer_turn < 8;
         string_timer_turn++) {
        CHECK(script_runtime_advance(
            worker_timer_intrinsic_runtime, 4, 16,
            &worker_timer_intrinsic_result));
    }
    CHECK(strcmp(worker_timer_intrinsic_result.summary,
                 "true:worker:undefined") == 0);
    script_runtime_destroy(worker_timer_intrinsic_runtime);
    document_destroy(&worker_timer_intrinsic_document);
    CHECK(budget.current == 0);

    puts("test: postMessage after Worker termination is a silent no-op");
    CHECK(document_parse(
        &worker_timer_intrinsic_document, &budget, worker_lifecycle_page,
        strlen(worker_lifecycle_page), 8));
    memset(&worker_timer_intrinsic_result, 0,
           sizeof(worker_timer_intrinsic_result));
    worker_timer_intrinsic_runtime = script_runtime_create_deferred(
        &worker_timer_intrinsic_document, &budget, 4 * MIB, 1000,
        "https://worker-terminated-post.test/", NULL,
        &worker_timer_intrinsic_result);
    CHECK(worker_timer_intrinsic_runtime != NULL
          && script_runtime_evaluate_diagnostic(
              worker_timer_intrinsic_runtime,
              "(()=>{const url=URL.createObjectURL(new Blob(['0'])),worker="
              "new Worker(url);worker.terminate();let threw=false;try{worker."
              "postMessage({value:1})}catch(_){threw=true}pocSummary=!threw&&"
              "__tilefinchRootCensus.workers===0?'WORKER-TERMINATED-POST-OK':"
              "'WORKER-TERMINATED-POST-BAD';URL.revokeObjectURL(url)})()",
              "<worker-terminated-post>", &worker_timer_intrinsic_result));
    CHECK(strcmp(worker_timer_intrinsic_result.summary,
                 "WORKER-TERMINATED-POST-OK") == 0);
    script_runtime_destroy(worker_timer_intrinsic_runtime);
    document_destroy(&worker_timer_intrinsic_document);
    CHECK(budget.current == 0);

    puts("test: page and Worker timers use Web IDL long delays");
    PocDocument timer_delay_document;
    CHECK(document_parse(
        &timer_delay_document, &budget, worker_lifecycle_page,
        strlen(worker_lifecycle_page), 8));
    ScriptResult timer_delay_result = {0};
    ScriptRuntime *timer_delay_runtime = script_runtime_create_deferred(
        &timer_delay_document, &budget, 4 * MIB, 1000,
        "https://timer-delay.test/", NULL, &timer_delay_result);
    CHECK(timer_delay_runtime != NULL
          && script_runtime_evaluate_diagnostic(
              timer_delay_runtime,
              "(()=>{pocSummary='pending';let immediate=0,delayed=0,"
              "intervals=0,coercions=0;const coercer={valueOf(){coercions++;"
              "return '2.9'}};for(const delay of [NaN,Infinity,-Infinity,-1,"
              "2147483648,4294967296])setTimeout(()=>immediate++,delay);"
              "setTimeout(()=>delayed++,1.9);setTimeout(()=>delayed++,'2.9');"
              "setTimeout(()=>delayed++,coercer);let interval=0;"
              "interval=setInterval(()=>{intervals++;clearInterval(interval)},"
              "Infinity);const source=\"let immediate=0,delayed=0,intervals=0,"
              "coercions=0,coercer={valueOf(){coercions++;return '2.9'}};"
              "for(const delay of [NaN,Infinity,-Infinity,-1,2147483648,"
              "4294967296])setTimeout(()=>immediate++,delay);"
              "setTimeout(()=>delayed++,1.9);setTimeout(()=>delayed++,'2.9');"
              "setTimeout(()=>delayed++,coercer);let interval=0;"
              "interval=setInterval(()=>{intervals++;clearInterval(interval)},"
              "Infinity);setTimeout(()=>postMessage([immediate,delayed,"
              "intervals,coercions].join(',')),6)\",url=URL.createObjectURL("
              "new Blob([source])),worker=new Worker(url);worker.onmessage="
              "event=>{worker.terminate();URL.revokeObjectURL(url);"
              "setTimeout(()=>{pocSummary=[immediate,delayed,intervals,"
              "coercions,event.data].join(':')},10)}})()",
              "<timer-delay-conversion>", &timer_delay_result));
    for (size_t timer_delay_turn = 0; timer_delay_turn < 12;
         timer_delay_turn++) {
        CHECK(script_runtime_advance(
            timer_delay_runtime, 5, 32, &timer_delay_result));
    }
    if (strcmp(timer_delay_result.summary, "6:3:1:1:6,3,1,1") != 0) {
        fprintf(stderr, "timer delay summary=%s error=%s\n",
                timer_delay_result.summary, timer_delay_result.error);
    }
    CHECK(strcmp(timer_delay_result.summary, "6:3:1:1:6,3,1,1") == 0);
    script_runtime_destroy(timer_delay_runtime);
    document_destroy(&timer_delay_document);
    CHECK(budget.current == 0);

    puts("test: Worker importScripts is synchronous and fails visibly");
    PocDocument worker_import_document;
    CHECK(document_parse(
        &worker_import_document, &budget, worker_lifecycle_page,
        strlen(worker_lifecycle_page), 8));
    ScriptResult worker_import_result = {0};
    ScriptRuntime *worker_import_runtime = script_runtime_create_deferred(
        &worker_import_document, &budget, 4 * MIB, 1000,
        "https://worker-import.test/", NULL, &worker_import_result);
    CHECK(worker_import_runtime != NULL
          && script_runtime_evaluate_diagnostic(
              worker_import_runtime,
              "(()=>{pocSummary='pending';const dependency="
              "URL.createObjectURL(new Blob([\"globalThis.imported='loaded'\"])),"
              "missing=URL.createObjectURL(new Blob(['0']));"
              "URL.revokeObjectURL(missing);const source='importScripts('+"
              "JSON.stringify(dependency)+');let failure=\\\"none\\\";try{'"
              "+'importScripts('+JSON.stringify(missing)+')}catch(error){'"
              "+'failure=error.name}postMessage(globalThis.imported+\\\":\\\"+failure)',"
              "url=URL.createObjectURL(new Blob([source])),worker=new Worker(url);"
              "worker.onmessage=event=>{pocSummary=event.data;worker.terminate();"
              "URL.revokeObjectURL(url);URL.revokeObjectURL(dependency)}})()",
              "<worker-import-scripts>", &worker_import_result));
    for (size_t worker_turn = 0; worker_turn < 8; worker_turn++) {
        CHECK(script_runtime_advance(
            worker_import_runtime, worker_turn, 8,
            &worker_import_result));
    }
    if (strcmp(worker_import_result.summary, "loaded:NetworkError") != 0)
        fprintf(stderr, "worker import summary=%s error=%s\n",
                worker_import_result.summary, worker_import_result.error);
    CHECK(strcmp(worker_import_result.summary, "loaded:NetworkError") == 0);
    script_runtime_destroy(worker_import_runtime);
    document_destroy(&worker_import_document);
    CHECK(budget.current == 0);

    puts("test: a blob Worker imports absolute URLs, not relative ones");
    CHECK(document_parse(
        &worker_import_document, &budget, worker_lifecycle_page,
        strlen(worker_lifecycle_page), 8));
    memset(&worker_import_result, 0, sizeof(worker_import_result));
    worker_import_runtime = script_runtime_create_deferred(
        &worker_import_document, &budget, 4 * MIB, 1000,
        "https://worker-import.test/", NULL, &worker_import_result);
    /* The absolute import must reach the script fetch (which the injected
       failure answers without the network) instead of failing to resolve
       against the blob: worker URL; the relative one cannot resolve. */
    fetch_inject_failure_once(FETCH_INJECT_TLS);
    CHECK(worker_import_runtime != NULL
          && script_runtime_evaluate_diagnostic(
              worker_import_runtime,
              "(()=>{pocSummary='pending';const source='const r=[];for(const u of'"
              "+'[\"https://worker-import.test/lib.js\",\"lib.js\"])'"
              "+'try{importScripts(u);r.push(\"loaded\")}catch(e){r.push(e.name)}'"
              "+'postMessage(r.join(\":\"))',"
              "url=URL.createObjectURL(new Blob([source])),worker=new Worker(url);"
              "worker.onmessage=event=>{pocSummary=event.data;worker.terminate();"
              "URL.revokeObjectURL(url)}})()",
              "<worker-import-absolute>", &worker_import_result));
    for (size_t worker_turn = 0; worker_turn < 8; worker_turn++) {
        CHECK(script_runtime_advance(
            worker_import_runtime, worker_turn, 8,
            &worker_import_result));
    }
    fetch_inject_failure_once(FETCH_INJECT_NONE);
    if (strcmp(worker_import_result.summary, "NetworkError:SyntaxError") != 0)
        fprintf(stderr, "worker absolute import summary=%s error=%s\n",
                worker_import_result.summary, worker_import_result.error);
    CHECK(strcmp(worker_import_result.summary,
                 "NetworkError:SyntaxError") == 0);
    script_runtime_destroy(worker_import_runtime);
    document_destroy(&worker_import_document);
    CHECK(budget.current == 0);

    puts("test: network Worker URLs enter asynchronous fetch and fail visibly");
    CHECK(document_parse(
        &worker_import_document, &budget, worker_lifecycle_page,
        strlen(worker_lifecycle_page), 8));
    memset(&worker_import_result, 0, sizeof(worker_import_result));
    worker_import_runtime = script_runtime_create_deferred(
        &worker_import_document, &budget, 4 * MIB, 1000,
        "https://worker-network.test/page/", NULL,
        &worker_import_result);
    /* The script fetch must fail without the network. Left to the live
       transport it failed only once the host resolver answered for
       worker-network.test, which took two to four of the 16 turns in
       210 loaded runs but depends on the resolver, not on this code. The
       injected failure completes the request in the scheduler at enqueue;
       it still reaches the page only through the asynchronous delivery
       path, on a later turn, which is what this test is about. */
    fetch_inject_failure_once(FETCH_INJECT_TLS);
    CHECK(worker_import_runtime != NULL
          && script_runtime_evaluate_diagnostic(
              worker_import_runtime,
              "(()=>{pocSummary='pending';let constructed=false;const worker="
              "new Worker('missing-worker.js');constructed=true;worker.onerror="
              "event=>{event.preventDefault();pocSummary=constructed&&event."
              "filename==='https://worker-network.test/page/missing-worker.js'"
              "?'WORKER-NETWORK-ASYNC-OK':'WORKER-NETWORK-ASYNC-BAD';worker."
              "terminate()}})()",
              "<worker-network-async>", &worker_import_result)
          && strcmp(worker_import_result.summary, "pending") == 0);
    for (size_t worker_turn = 0; worker_turn < 16; worker_turn++) {
        CHECK(script_runtime_advance(
            worker_import_runtime, worker_turn, 16,
            &worker_import_result));
    }
    fetch_inject_failure_once(FETCH_INJECT_NONE);
    if (strcmp(worker_import_result.summary,
               "WORKER-NETWORK-ASYNC-OK") != 0) {
        fprintf(stderr, "worker network summary=%s error=%s\n",
                worker_import_result.summary, worker_import_result.error);
    }
    CHECK(strcmp(worker_import_result.summary,
                 "WORKER-NETWORK-ASYNC-OK") == 0);
    script_runtime_destroy(worker_import_runtime);
    document_destroy(&worker_import_document);
    CHECK(budget.current == 0);

    puts("test: classic and module Workers preserve source grammar");
    CHECK(document_parse(
        &worker_import_document, &budget, worker_lifecycle_page,
        strlen(worker_lifecycle_page), 8));
    memset(&worker_import_result, 0, sizeof(worker_import_result));
    worker_import_runtime = script_runtime_create_deferred(
        &worker_import_document, &budget, 4 * MIB, 1000,
        "https://worker-source-grammar.test/", NULL,
        &worker_import_result);
    bool worker_source_grammar_started = worker_import_runtime != NULL
          && script_runtime_evaluate_diagnostic(
              worker_import_runtime,
              "(()=>{pocSummary='pending';const literal=\"import.meta "
              "import('x') export {}\",classicURL=URL.createObjectURL(new Blob("
              "[\"const literal=\\\"\"+literal+\"\\\";/* import.meta export {} "
              "*/postMessage(literal)\"])),moduleURL=URL.createObjectURL(new "
              "Blob([\"export {};let blocked=false;try{importScripts()}catch(error)"
              "{blocked=error instanceof TypeError}postMessage([this===undefined,"
              "import.meta.url===location.href,blocked].join(':'))\"]));const values=[];"
              "let invalidType=false,invalidCredentials=false;try{new Worker("
              "classicURL,{type:'invalid'})}catch(error){invalidType=error "
              "instanceof TypeError}try{new Worker(classicURL,{type:'module',"
              "credentials:'cross-site'})}catch(error){invalidCredentials="
              "error instanceof TypeError}const finish=value=>{"
              "values.push(value);if(values.length!==2)return;pocSummary=invalidType"
              "&&invalidCredentials&&values.includes(literal)&&values.includes("
              "'true:true:true')?"
              "'WORKER-SOURCE-GRAMMAR-OK':['WORKER-SOURCE-GRAMMAR-BAD',"
              "invalidType,invalidCredentials,values.join('|')].join(':');classic."
              "terminate();moduleWorker.terminate();URL.revokeObjectURL(classicURL);"
              "URL.revokeObjectURL(moduleURL)};const classic=new Worker(classicURL),"
              "moduleWorker=new Worker(moduleURL,{type:'module'});classic.onmessage="
              "event=>finish(event.data);moduleWorker.onmessage=event=>finish(event.data)"
              "})()",
              "<worker-source-grammar>", &worker_import_result);
    if (!worker_source_grammar_started)
        fprintf(stderr, "worker source grammar start error=%s\n",
                worker_import_result.error);
    CHECK(worker_source_grammar_started);
    for (size_t worker_turn = 0; worker_turn < 12; worker_turn++) {
        CHECK(script_runtime_advance(
            worker_import_runtime, worker_turn, 16,
            &worker_import_result));
    }
    if (strcmp(worker_import_result.summary,
               "WORKER-SOURCE-GRAMMAR-OK") != 0)
        fprintf(stderr, "worker source grammar summary=%s error=%s\n",
                worker_import_result.summary, worker_import_result.error);
    CHECK(strcmp(worker_import_result.summary,
                 "WORKER-SOURCE-GRAMMAR-OK") == 0);
    script_runtime_destroy(worker_import_runtime);
    document_destroy(&worker_import_document);
    CHECK(budget.current == 0);

    puts("test: Worker owns a branded Performance timeline");
    PocDocument worker_performance_document;
    CHECK(document_parse(
        &worker_performance_document, &budget, worker_lifecycle_page,
        strlen(worker_lifecycle_page), 8));
    ScriptResult worker_performance_result = {0};
    ScriptRuntime *worker_performance_runtime = script_runtime_create_deferred(
        &worker_performance_document, &budget, 4 * MIB, 1000,
        "https://worker-performance.test/", NULL,
        &worker_performance_result);
    CHECK(worker_performance_runtime != NULL
          && script_runtime_evaluate_diagnostic(
              worker_performance_runtime,
              "(()=>{pocSummary='pending';performance.clearMarks();"
              "performance.mark('owner-only');const ownerOrigin=performance.timeOrigin,"
              "source=\"onmessage=event=>{const incoming=event.data instanceof Uint16Array&&event.data[0]===513,localClone=structuredClone(new Uint8Array([7])),local=localClone instanceof Uint8Array&&localClone[0]===7,ownBefore=Object.getOwnPropertyNames(performance);let rejected=false;try{Performance.prototype.now.call({})}catch(error){rejected=error&&error.name==='TypeError'}const interfaceShape=performance instanceof EventTarget&&typeof Performance.prototype.now==='function'&&rejected&&performance.toJSON().timeOrigin===performance.timeOrigin,observer=new PerformanceObserver(()=>{});observer.observe({entryTypes:['mark']});performance.mark('worker-only');performance.probe=1;const observed=observer.takeRecords().some(e=>e.name==='worker-only');performance.mark('late',{startTime:20});performance.mark('early-a',{startTime:10});performance.mark('early-b',{startTime:10});const ordered=performance.getEntriesByType('mark').filter(e=>e.name!=='worker-only').map(e=>e.name).join(',')==='early-a,early-b,late'&&observer.takeRecords().filter(e=>e.name!=='worker-only').map(e=>e.name).join(',')==='early-a,early-b,late',resourceURL=URL.createObjectURL(new Blob(['ok']));fetch(resourceURL).then(response=>{const resource=performance.getEntriesByType('resource').find(e=>e.name===resourceURL);postMessage({tag:Object.prototype.toString.call(performance),instance:performance instanceof Performance,constructorName:Performance.name,origin:performance.timeOrigin,now:performance.now(),ownBefore,hasMemory:'memory' in performance,timing:typeof performance.timing,navigation:typeof performance.navigation,entryTypes:PerformanceObserver.supportedEntryTypes.join(','),entryNames:performance.getEntries().map(e=>e.entryType+':'+e.name).join(','),isolated:performance.getEntriesByName('owner-only').length===0&&performance.getEntriesByName('worker-only').length===1,interfaceShape,ordered,observed,resource:!!resource&&resource.initiatorType==='fetch'&&resource.responseStatus===200,incoming,local,bytes:localClone,navigatorAPIs:[typeof navigator.connection,typeof navigator.permissions,typeof navigator.storage,typeof navigator.gpu].join(','),networkType:navigator.connection.type,networkMax:navigator.connection.downlinkMax});URL.revokeObjectURL(resourceURL)})}\","
              "url=URL.createObjectURL(new Blob([source])),worker=new Worker(url);"
              "worker.onmessage=event=>{const value=event.data;"
              "pocSummary=performance instanceof Performance"
              "&&Object.prototype.toString.call(performance)==='[object Performance]'"
              "&&performance.probe===undefined&&value.tag==='[object Performance]'"
              "&&value.instance&&value.constructorName==='Performance'"
              "&&value.ownBefore.length===0&&!value.hasMemory"
              "&&value.timing==='undefined'&&value.navigation==='undefined'"
              "&&value.entryTypes==='mark,measure,resource'"
              "&&value.isolated&&value.interfaceShape&&value.ordered"
              "&&value.observed&&value.resource"
              "&&value.incoming&&value.local&&value.bytes instanceof Uint8Array"
              "&&value.bytes[0]===7"
              "&&!value.entryNames.split(',').some(value=>"
              "value.startsWith('navigation:')||value.startsWith('paint:'))"
              "&&performance.getEntriesByName('worker-only').length===0"
              "&&performance.getEntriesByName('owner-only').length===1"
              "&&value.navigatorAPIs==='object,object,object,object'"
              "&&value.networkType==='wifi'&&value.networkMax===11"
              "&&Number.isFinite(value.origin)&&value.origin>=ownerOrigin"
              "&&Number.isFinite(value.now)&&value.now>=0"
              "?'WORKER-PERFORMANCE-OK':'WORKER-PERFORMANCE-FAILED:'"
              "+JSON.stringify({ownerInstance:performance instanceof Performance,"
              "ownerTag:Object.prototype.toString.call(performance),"
              "ownerProbe:performance.probe,value,ownerOrigin});"
              "worker.terminate();URL.revokeObjectURL(url)};"
              "worker.postMessage(new Uint16Array([513]))})()",
              "<worker-performance>", &worker_performance_result));
    for (size_t worker_turn = 0; worker_turn < 4; worker_turn++) {
        CHECK(script_runtime_advance(
            worker_performance_runtime, worker_turn, 8,
            &worker_performance_result));
    }
    if (strcmp(worker_performance_result.summary,
               "WORKER-PERFORMANCE-OK") != 0) {
        fprintf(stderr, "worker performance summary=%s error=%s\n",
                worker_performance_result.summary,
                worker_performance_result.error);
    }
    CHECK(strcmp(worker_performance_result.summary,
                 "WORKER-PERFORMANCE-OK") == 0);
    script_runtime_destroy(worker_performance_runtime);
    document_destroy(&worker_performance_document);
    CHECK(budget.current == 0);

    puts("test: Worker FileReaderSync and nested Worker lifecycle are bounded");
    CHECK(document_parse(
        &worker_performance_document, &budget, worker_lifecycle_page,
        strlen(worker_lifecycle_page), 8));
    memset(&worker_performance_result, 0,
           sizeof(worker_performance_result));
    worker_performance_runtime = script_runtime_create_deferred(
        &worker_performance_document, &budget, 4 * MIB, 1000,
        "https://worker-nested.test/", NULL,
        &worker_performance_result);
    CHECK(worker_performance_runtime != NULL
          && script_runtime_evaluate_diagnostic(
              worker_performance_runtime,
              "(()=>{pocSummary='pending';const outerSource=`const reader=new "
              "FileReaderSync(),blob=new Blob(['AB'],{type:'text/plain'}),bytes="
              "new Uint8Array(reader.readAsArrayBuffer(blob)),text=reader."
              "readAsText(blob),data=reader.readAsDataURL(blob),childURL=URL."
              "createObjectURL(new Blob([\"postMessage('child')\"])),child=new "
              "Worker(childURL);child.onmessage=event=>{postMessage([event.data,"
              "bytes[0],bytes[1],text,data].join(':'));URL.revokeObjectURL("
              "childURL)}`,outerURL=URL.createObjectURL(new Blob([outerSource])),"
              "outer=new Worker(outerURL);outer.onmessage=event=>{const good="
              "event.data==='child:65:66:AB:data:text/plain;base64,QUI=';outer."
              "terminate();URL.revokeObjectURL(outerURL);const finalURL=URL."
              "createObjectURL(new Blob([\"postMessage('final')\"])),finalWorker="
              "new Worker(finalURL);finalWorker.onmessage=last=>{pocSummary=good&&"
              "last.data==='final'?'WORKER-NESTED-SYNC-OK':'WORKER-NESTED-SYNC-"
              "BAD';finalWorker.terminate();URL.revokeObjectURL(finalURL)}}})()",
              "<worker-nested-sync>", &worker_performance_result));
    for (size_t worker_turn = 0; worker_turn < 20; worker_turn++) {
        CHECK(script_runtime_advance(
            worker_performance_runtime, worker_turn, 16,
            &worker_performance_result));
    }
    if (strcmp(worker_performance_result.summary,
               "WORKER-NESTED-SYNC-OK") != 0) {
        fprintf(stderr, "worker nested/sync summary=%s error=%s\n",
                worker_performance_result.summary,
                worker_performance_result.error);
    }
    CHECK(strcmp(worker_performance_result.summary,
                 "WORKER-NESTED-SYNC-OK") == 0);
    script_runtime_destroy(worker_performance_runtime);
    document_destroy(&worker_performance_document);
    CHECK(budget.current == 0);

    puts("test: Worker structured clone preserves Blob and File values");
    CHECK(document_parse(
        &worker_performance_document, &budget, worker_lifecycle_page,
        strlen(worker_lifecycle_page), 8));
    memset(&worker_performance_result, 0,
           sizeof(worker_performance_result));
    worker_performance_runtime = script_runtime_create_deferred(
        &worker_performance_document, &budget, 4 * MIB, 1000,
        "https://worker-blob-clone.test/", NULL,
        &worker_performance_result);
    CHECK(worker_performance_runtime != NULL
          && script_runtime_evaluate_diagnostic(
              worker_performance_runtime,
              "(()=>{pocSummary='pending';const source=\"onmessage=event=>{"
              "const {blob,file}=event.data;Promise.all([blob.text(),file.text()])"
              ".then(text=>postMessage({blob,file,text,local:blob instanceof Blob"
              "&&file instanceof File}))}\",url=URL.createObjectURL(new Blob(["
              "source])),worker=new Worker(url);worker.onmessage=event=>{const v="
              "event.data;pocSummary=v.local&&v.blob instanceof Blob&&v.file "
              "instanceof File&&v.blob.type==='text/plain'&&v.file.type==="
              "'text/custom'&&v.file.name==='a/b.txt'&&v.file.lastModified===42"
              "&&v.text.join(',')==='blob,file'?'WORKER-BLOB-CLONE-OK':"
              "'WORKER-BLOB-CLONE-BAD';worker.terminate();URL.revokeObjectURL("
              "url)};worker.postMessage({blob:new Blob(['blob'],{type:'text/plain'"
              "}),file:new File(['file'],'a/b.txt',{type:'text/custom',"
              "lastModified:42})})})()",
              "<worker-blob-clone>", &worker_performance_result));
    for (size_t worker_turn = 0; worker_turn < 12; worker_turn++) {
        CHECK(script_runtime_advance(
            worker_performance_runtime, worker_turn, 16,
            &worker_performance_result));
    }
    if (strcmp(worker_performance_result.summary,
               "WORKER-BLOB-CLONE-OK") != 0) {
        fprintf(stderr, "worker blob clone summary=%s error=%s\n",
                worker_performance_result.summary,
                worker_performance_result.error);
    }
    CHECK(strcmp(worker_performance_result.summary,
                 "WORKER-BLOB-CLONE-OK") == 0);
    script_runtime_destroy(worker_performance_runtime);
    document_destroy(&worker_performance_document);
    CHECK(budget.current == 0);

    puts("test: Worker ArrayBuffer transfers detach transactionally");
    CHECK(document_parse(
        &worker_performance_document, &budget, worker_lifecycle_page,
        strlen(worker_lifecycle_page), 8));
    memset(&worker_performance_result, 0,
           sizeof(worker_performance_result));
    worker_performance_runtime = script_runtime_create_deferred(
        &worker_performance_document, &budget, 4 * MIB, 1000,
        "https://worker-transfer.test/", NULL,
        &worker_performance_result);
    CHECK(worker_performance_runtime != NULL
          && script_runtime_evaluate_diagnostic(
              worker_performance_runtime,
              "(()=>{pocSummary='pending';const duplicate=new ArrayBuffer(1);"
              "let duplicateRejected=false;try{structuredClone({duplicate},{"
              "transfer:[duplicate,duplicate]})}catch(error){duplicateRejected="
              "error&&error.name==='DataCloneError'}const duplicateIntact="
              "duplicate.byteLength===1,local=structuredClone({duplicate},{"
              "transfer:[duplicate]}),localOK=duplicate.byteLength===0&&local."
              "duplicate.byteLength===1;const source=\"onmessage=event=>{const "
              "incoming=new Uint8Array(event.data.buffer),back=new Uint8Array([7,"
              "8]).buffer,ok=incoming[0]===3&&incoming[1]===4;postMessage({ok,back},"
              "[back]);queueMicrotask(()=>postMessage('detached:'+back.byteLength))"
              "}\",url=URL.createObjectURL(new Blob([source])),worker=new Worker("
              "url),outgoing=new Uint8Array([3,4]).buffer;let objectOK=false,"
              "detachedOK=false;const finish=()=>{if(!objectOK||!detachedOK)return;"
              "pocSummary=duplicateRejected&&duplicateIntact&&localOK&&outgoing."
              "byteLength===0?'WORKER-TRANSFER-OK':'WORKER-TRANSFER-BAD';worker."
              "terminate();URL.revokeObjectURL(url)};worker.onmessage=event=>{if("
              "typeof event.data==='string'){detachedOK=event.data==='detached:0'}"
              "else objectOK=event.data.ok&&event.data.back instanceof ArrayBuffer"
              "&&new Uint8Array(event.data.back).join(',')==='7,8';finish()};worker."
              "postMessage({buffer:outgoing},{transfer:[outgoing]})})()",
              "<worker-transfer>", &worker_performance_result));
    for (size_t worker_turn = 0; worker_turn < 12; worker_turn++) {
        CHECK(script_runtime_advance(
            worker_performance_runtime, worker_turn, 16,
            &worker_performance_result));
    }
    if (strcmp(worker_performance_result.summary,
               "WORKER-TRANSFER-OK") != 0) {
        fprintf(stderr, "worker transfer summary=%s error=%s\n",
                worker_performance_result.summary,
                worker_performance_result.error);
    }
    CHECK(strcmp(worker_performance_result.summary,
                 "WORKER-TRANSFER-OK") == 0);
    script_runtime_destroy(worker_performance_runtime);
    document_destroy(&worker_performance_document);
    CHECK(budget.current == 0);

    puts("test: MessagePort uses the shared EventTarget listener contract");
    CHECK(document_parse(
        &worker_performance_document, &budget, worker_lifecycle_page,
        strlen(worker_lifecycle_page), 8));
    memset(&worker_performance_result, 0,
           sizeof(worker_performance_result));
    worker_performance_runtime = script_runtime_create_deferred(
        &worker_performance_document, &budget, 4 * MIB, 1000,
        "https://message-port-events.test/", NULL,
        &worker_performance_result);
    CHECK(worker_performance_runtime != NULL
          && script_runtime_evaluate_diagnostic(
              worker_performance_runtime,
              "(()=>{pocSummary='pending';const channel=new MessageChannel,"
              "order=[],controller=new AbortController,object={handleEvent(e){"
              "order.push('object');if(e.target!==channel.port1||e.currentTarget"
              "!==channel.port1)order.push('bad-target')}},aborted=()=>order.push("
              "'aborted');channel.port1.addEventListener('message',()=>{order."
              "push('throw');throw Error('contained')});channel.port1."
              "addEventListener('message',object,{once:true});channel.port1."
              "addEventListener('message',aborted,{signal:controller.signal});"
              "controller.abort();let handled=0;channel.port1.onmessage=e=>{"
              "order.push('handler');if(++handled===2){pocSummary=order.join(',')"
              "==='throw,object,handler,throw,handler'?'MESSAGE-PORT-EVENTS-OK':"
              "'MESSAGE-PORT-EVENTS-BAD:'+order.join(',');channel.port1.close();"
              "channel.port2.close()}};channel.port1.start();channel.port2."
              "postMessage(1);channel.port2.postMessage(2)})()",
              "<message-port-events>", &worker_performance_result));
    for (size_t message_turn = 0; message_turn < 8; message_turn++) {
        CHECK(script_runtime_advance(
            worker_performance_runtime, message_turn, 8,
            &worker_performance_result));
    }
    CHECK(strcmp(worker_performance_result.summary,
                 "MESSAGE-PORT-EVENTS-OK") == 0);
    script_runtime_destroy(worker_performance_runtime);
    document_destroy(&worker_performance_document);
    CHECK(budget.current == 0);

    puts("test: native MessagePort delivery checkpoints between listeners");
    CHECK(document_parse(
        &worker_performance_document, &budget, worker_lifecycle_page,
        strlen(worker_lifecycle_page), 8));
    memset(&worker_performance_result, 0,
           sizeof(worker_performance_result));
    worker_performance_runtime = script_runtime_create_deferred(
        &worker_performance_document, &budget, 4 * MIB, 1000,
        "https://message-port-checkpoints.test/", NULL,
        &worker_performance_result);
    CHECK(worker_performance_runtime != NULL
          && script_runtime_evaluate_diagnostic(
              worker_performance_runtime,
              "(()=>{pocSummary='pending';const channel=new MessageChannel,"
              "order=[];channel.port1.addEventListener('message',event=>{"
              "order.push('first-'+event.data);Promise.resolve().then(()=>"
              "order.push('micro-'+event.data))});channel.port1.addEventListener("
              "'message',event=>{order.push('second-'+event.data);if(event.data"
              "===2){const nativeOrder=order.join(',');let synchronous=[];const "
              "target=new EventTarget;target.addEventListener('probe',()=>{"
              "synchronous.push('listener');Promise.resolve().then(()=>"
              "synchronous.push('micro'))});target.dispatchEvent(new Event("
              "'probe'));synchronous.push('after');pocSummary=nativeOrder==="
              "'first-1,micro-1,second-1,first-2,micro-2,second-2'&&"
              "synchronous.join(',')==='listener,after'?"
              "'MESSAGE-PORT-CHECKPOINTS-OK':'MESSAGE-PORT-CHECKPOINTS-BAD:'"
              "+nativeOrder+':'+synchronous.join(',');channel.port1.close();"
              "channel.port2.close()}});channel.port1.start();channel.port2."
              "postMessage(1);channel.port2.postMessage(2)})()",
              "<message-port-checkpoints>", &worker_performance_result));
    for (size_t message_turn = 0; message_turn < 16; message_turn++) {
        CHECK(script_runtime_advance(
            worker_performance_runtime, message_turn, 16,
            &worker_performance_result));
    }
    if (strcmp(worker_performance_result.summary,
               "MESSAGE-PORT-CHECKPOINTS-OK") != 0) {
        fprintf(stderr, "message port checkpoints summary=%s error=%s\n",
                worker_performance_result.summary,
                worker_performance_result.error);
    }
    CHECK(strcmp(worker_performance_result.summary,
                 "MESSAGE-PORT-CHECKPOINTS-OK") == 0);
    script_runtime_destroy(worker_performance_runtime);
    document_destroy(&worker_performance_document);
    CHECK(budget.current == 0);

    puts("test: MessagePort transfer preserves FIFO and resets queue state");
    CHECK(document_parse(
        &worker_performance_document, &budget, worker_lifecycle_page,
        strlen(worker_lifecycle_page), 8));
    memset(&worker_performance_result, 0,
           sizeof(worker_performance_result));
    worker_performance_runtime = script_runtime_create_deferred(
        &worker_performance_document, &budget, 4 * MIB, 1000,
        "https://message-port-transfer-state.test/", NULL,
        &worker_performance_result);
    CHECK(worker_performance_runtime != NULL
          && script_runtime_evaluate_diagnostic(
              worker_performance_runtime,
              "(()=>{pocSummary='pending';const channel=new MessageChannel,"
              "rollback=new MessageChannel,reentrant=new MessageChannel,received=[],"
              "rollbackReceived=[];let transferOK=false,rollbackOK=false,"
              "reentrantOK=false,premature=false;const finish=()=>{if(!transferOK||!rollbackOK||"
              "!reentrantOK)"
              "return;pocSummary='MESSAGE-PORT-TRANSFER-STATE-OK'};let rejected="
              "false;try{structuredClone({port:rollback.port1,bad:()=>{}},{"
              "transfer:[rollback.port1]})}catch(error){rejected=error.name==="
              "'DataCloneError'}rollback.port1.onmessage=event=>{rollbackOK="
              "rejected&&event.data==='rollback';rollback.port1.close();rollback."
              "port2.close();finish()};rollback.port2.postMessage('rollback');"
              "channel.port2.postMessage('old');__tilefinchPumpTimers(0,1);"
              "channel.port2.postMessage('new');const moved=structuredClone(channel.port1,{transfer:"
              "[channel.port1]});moved.addEventListener('message',event=>"
              "{received.push(event.data);if(received.length!==3)return;transferOK="
              "!premature&&received.join(',')==='old,new,after';if(!transferOK)pocSummary="
              "'MESSAGE-PORT-TRANSFER-STATE-BAD:'+premature+':'+received.join("
              "',');moved.close();channel.port2.close();finish()});channel.port2."
              "postMessage('after');setTimeout(()=>{premature=received.length!==0;"
              "moved.start()},0);"
              "reentrant.port2.postMessage('once');__tilefinchPumpTimers(0,1);let "
              "threw=false;try{structuredClone({port:reentrant.port1,get bad(){"
              "reentrant.port1.start();throw new Error('stop')}},{transfer:["
              "reentrant.port1]})}catch(error){threw=error.message==='stop'}"
              "reentrant.port1.addEventListener('message',event=>{rollbackReceived."
              "push(event.data);reentrantOK=threw&&rollbackReceived."
              "join(',')==='once';if(!reentrantOK)pocSummary='MESSAGE-PORT-REENTRANT-"
              "BAD:'+threw+':'+rollbackReceived.join(',');reentrant.port1.close();"
              "reentrant.port2.close();finish()})})()",
              "<message-port-transfer-state>",
              &worker_performance_result));
    for (size_t message_turn = 0; message_turn < 16; message_turn++) {
        CHECK(script_runtime_advance(
            worker_performance_runtime, message_turn, 16,
            &worker_performance_result));
    }
    if (strcmp(worker_performance_result.summary,
               "MESSAGE-PORT-TRANSFER-STATE-OK") != 0) {
        fprintf(stderr, "message port transfer-state summary=%s error=%s\n",
                worker_performance_result.summary,
                worker_performance_result.error);
    }
    CHECK(strcmp(worker_performance_result.summary,
                 "MESSAGE-PORT-TRANSFER-STATE-OK") == 0);
    script_runtime_destroy(worker_performance_runtime);
    document_destroy(&worker_performance_document);
    CHECK(budget.current == 0);

    puts("test: MessagePort transfer has one queue under reentrant start");
    CHECK(document_parse(
        &worker_performance_document, &budget, worker_lifecycle_page,
        strlen(worker_lifecycle_page), 8));
    memset(&worker_performance_result, 0,
           sizeof(worker_performance_result));
    worker_performance_runtime = script_runtime_create_deferred(
        &worker_performance_document, &budget, 4 * MIB, 1000,
        "https://message-port-reentrant-start.test/", NULL,
        &worker_performance_result);
    CHECK(worker_performance_runtime != NULL
          && script_runtime_evaluate_diagnostic(
              worker_performance_runtime,
              "(()=>{pocSummary='pending';const channel=new MessageChannel,"
              "values=[];channel.port2.postMessage('once');__tilefinchPumpTimers("
              "0,1);const source=channel.port1,moved=structuredClone({port:source,"
              "get value(){source.start();return 1}},{transfer:[source]}).port;"
              "moved.onmessage=event=>{values.push(event.data);setTimeout(()=>{"
              "pocSummary=values.join(',')==='once'?'MESSAGE-PORT-REENTRANT-START-"
              "OK':'MESSAGE-PORT-REENTRANT-START-BAD:'+values.join(',');moved."
              "close();channel.port2.close()},0)}})()",
              "<message-port-reentrant-start>",
              &worker_performance_result));
    for (size_t message_turn = 0; message_turn < 16; message_turn++) {
        CHECK(script_runtime_advance(
            worker_performance_runtime, message_turn, 16,
            &worker_performance_result));
    }
    CHECK(strcmp(worker_performance_result.summary,
                 "MESSAGE-PORT-REENTRANT-START-OK") == 0);
    script_runtime_destroy(worker_performance_runtime);
    document_destroy(&worker_performance_document);
    CHECK(budget.current == 0);

    puts("test: MessagePort retains its FIFO across scheduler refusal");
    CHECK(document_parse(
        &worker_performance_document, &budget, worker_lifecycle_page,
        strlen(worker_lifecycle_page), 8));
    memset(&worker_performance_result, 0,
           sizeof(worker_performance_result));
    worker_performance_runtime = script_runtime_create_deferred(
        &worker_performance_document, &budget, 4 * MIB, 1000,
        "https://message-port-scheduler-refusal.test/", NULL,
        &worker_performance_result);
    CHECK(worker_performance_runtime != NULL
          && script_runtime_evaluate_diagnostic(
              worker_performance_runtime,
              "(()=>{pocSummary='pending';const channel=new MessageChannel;"
              "channel.port2.postMessage('retained');__tilefinchPumpTimers(0,1);"
              "for(let at=0;at<128;at++)setTimeout(()=>{},0);channel.port1."
              "onmessage=event=>{pocSummary=event.data==='retained'?"
              "'MESSAGE-PORT-REFUSAL-OK':'MESSAGE-PORT-REFUSAL-BAD';channel.port1."
              "close();channel.port2.close()}})()",
              "<message-port-scheduler-refusal>",
              &worker_performance_result));
    for (size_t message_turn = 0; message_turn < 20; message_turn++) {
        CHECK(script_runtime_advance(
            worker_performance_runtime, message_turn, 16,
            &worker_performance_result));
    }
    CHECK(strcmp(worker_performance_result.summary,
                 "MESSAGE-PORT-REFUSAL-OK") == 0);
    script_runtime_destroy(worker_performance_runtime);
    document_destroy(&worker_performance_document);
    CHECK(budget.current == 0);

    puts("test: Worker MessagePort transfer moves one bounded endpoint");
    CHECK(document_parse(
        &worker_performance_document, &budget, worker_lifecycle_page,
        strlen(worker_lifecycle_page), 8));
    memset(&worker_performance_result, 0,
           sizeof(worker_performance_result));
    worker_performance_runtime = script_runtime_create_deferred(
        &worker_performance_document, &budget, 4 * MIB, 1000,
        "https://worker-port-transfer.test/", NULL,
        &worker_performance_result);
    bool worker_port_transfer_evaluated =
        worker_performance_runtime != NULL
          && script_runtime_evaluate_diagnostic(
              worker_performance_runtime,
              "(()=>{pocSummary='pending';const source=\"onmessage=event=>{const "
              "port=event.data.port,same=event.ports.length===1&&event.ports[0]"
              "===port&&port instanceof MessagePort;port.onmessage=message=>{"
              "postMessage(same&&message.data==='ping'?'port-ok':'port-bad');"
              "port.close()};postMessage('armed')}\",url=URL.createObjectURL(new "
              "Blob([source])),worker=new Worker(url),channel=new MessageChannel,"
              "moved=channel.port1;worker.onmessage=event=>{if(event.data==="
              "'armed'){moved.postMessage('ignored');channel.port2.postMessage("
              "'ping');return}pocSummary=event.data==='port-ok'&&moved._closed"
              "?'WORKER-PORT-TRANSFER-OK':'WORKER-PORT-TRANSFER-BAD';channel."
              "port2.close();worker.terminate();URL.revokeObjectURL(url)};worker."
              "postMessage({port:moved},[moved])})()",
              "<worker-port-transfer>", &worker_performance_result);
    if (!worker_port_transfer_evaluated)
        fprintf(stderr, "worker port transfer eval error=%s\n",
                worker_performance_result.error);
    CHECK(worker_port_transfer_evaluated);
    for (size_t worker_turn = 0; worker_turn < 16; worker_turn++) {
        CHECK(script_runtime_advance(
            worker_performance_runtime, worker_turn, 16,
            &worker_performance_result));
    }
    if (strcmp(worker_performance_result.summary,
               "WORKER-PORT-TRANSFER-OK") != 0) {
        fprintf(stderr, "worker port transfer summary=%s error=%s\n",
                worker_performance_result.summary,
                worker_performance_result.error);
    }
    CHECK(strcmp(worker_performance_result.summary,
                 "WORKER-PORT-TRANSFER-OK") == 0);
    script_runtime_destroy(worker_performance_runtime);
    document_destroy(&worker_performance_document);
    CHECK(budget.current == 0);

    puts("test: Worker exposes its supported standard global surface");
    CHECK(document_parse(
        &worker_performance_document, &budget, worker_lifecycle_page,
        strlen(worker_lifecycle_page), 8));
    memset(&worker_performance_result, 0,
           sizeof(worker_performance_result));
    worker_performance_runtime = script_runtime_create_deferred(
        &worker_performance_document, &budget, 4 * MIB, 1000,
        "https://worker-globals.test/", NULL,
        &worker_performance_result);
    CHECK(worker_performance_runtime != NULL
          && script_runtime_evaluate_diagnostic(
              worker_performance_runtime,
              "(()=>{pocSummary='pending';const ownerXHRPrototype="
              "XMLHttpRequest.prototype,ownerXHRConstructor="
              "ownerXHRPrototype.constructor,ownerReaderAbort=FileReader."
              "prototype.abort,source=\"const names=[\"+"
              "\"'AnimationEvent','XMLHttpRequest','XMLHttpRequestEventTarget',\"+"
              "\"'XMLHttpRequestUpload','FileReader','File','FileList',\"+"
              "\"'CustomEvent','ProgressEvent','CloseEvent','indexedDB',\"+"
              "\"'IDBFactory','IDBDatabase','IDBRequest','IDBOpenDBRequest',\"+"
              "\"'IDBKeyRange','IDBTransaction','IDBObjectStore','IDBIndex',\"+"
              "\"'IDBCursor','IDBCursorWithValue','Intl','DOMRect'];\"+"
              "\"const types=names.map(name=>typeof globalThis[name]);\"+"
              "\"const animationEvent=new AnimationEvent('animationstart'),\"+"
              "\"file=new File(['x'],'x.txt'),reader=new FileReader(),\"+"
              "\"localAbort=FileReader.prototype.abort,\"+"
              "\"xhr=new XMLHttpRequest(),custom=new CustomEvent('probe'),\"+"
              "\"progress=new ProgressEvent('progress'),closeEvent=\"+"
              "\"new CloseEvent('close'),formatted=new Intl.NumberFormat('en')\"+"
              "\".format(12),rect=new DOMRect(1,2,3,4);localAbort.\"+"
              "\"workerMutation=1;class LocalProgress \"+"
              "\"extends ProgressEvent{}const localProgress=new LocalProgress(\"+"
              "\"'progress');postMessage({types,\"+"
              "\"usable:file.name==='x.txt'&&rect.width===3&&rect.height===4&&\"+"
              "\"navigator.productSub==='20030107'&&navigator.vendor===''&&\"+"
              "\"navigator.vendorSub===''&&\"+"
              "\"animationEvent instanceof AnimationEvent&&\"+"
              "\"animationEvent.animationName===''&&reader instanceof FileReader&&\"+"
              "\"xhr instanceof XMLHttpRequest\"+"
              "\"&&custom instanceof CustomEvent&&progress instanceof \"+"
              "\"ProgressEvent&&closeEvent instanceof CloseEvent&&formatted\"+"
              "\"==='12'&&typeof indexedDB.open==='function',realmLocal:\"+"
              "\"Object.getPrototypeOf(XMLHttpRequest)===Function.prototype&&\"+"
              "\"Object.getPrototypeOf(CustomEvent)===Function.prototype&&\"+"
              "\"Object.getPrototypeOf(Intl.NumberFormat)===Function.prototype&&\"+"
              "\"XMLHttpRequest instanceof Function&&xhr.constructor===\"+"
              "\"XMLHttpRequest&&progress.constructor===ProgressEvent&&\"+"
              "\"localProgress instanceof LocalProgress&&localProgress \"+"
              "\"instanceof ProgressEvent})\";"
              "const url=URL.createObjectURL(new Blob([source])),"
              "worker=new Worker(url);worker.onmessage=event=>{const value="
              "event.data,expected=['function','function','function','function',"
              "'function','function','function','function','function',"
              "'function','object','function','function','function',"
              "'function','function','function','function','function',"
              "'function','function','object','function'];pocSummary=value.usable&&"
              "value.realmLocal&&XMLHttpRequest.prototype===ownerXHRPrototype&&"
              "ownerXHRPrototype.constructor===ownerXHRConstructor&&"
              "ownerReaderAbort.workerMutation===undefined&&"
              "JSON.stringify(value.types)===JSON.stringify(expected)?"
              "'WORKER-GLOBALS-OK':'WORKER-GLOBALS-FAILED:'+"
              "JSON.stringify(value);worker.terminate();"
              "URL.revokeObjectURL(url)}})()",
              "<worker-globals>", &worker_performance_result));
    for (size_t worker_turn = 0; worker_turn < 8; worker_turn++) {
        CHECK(script_runtime_advance(
            worker_performance_runtime, worker_turn, 8,
            &worker_performance_result));
    }
    if (strcmp(worker_performance_result.summary,
               "WORKER-GLOBALS-OK") != 0) {
        fprintf(stderr, "worker globals summary=%s error=%s\n",
                worker_performance_result.summary,
                worker_performance_result.error);
    }
    CHECK(strcmp(worker_performance_result.summary,
                 "WORKER-GLOBALS-OK") == 0);
    script_runtime_destroy(worker_performance_runtime);
    document_destroy(&worker_performance_document);
    CHECK(budget.current == 0);

    puts("test: Permissions queries are task-resolved and realm-local");
    CHECK(document_parse(
        &worker_performance_document, &budget, worker_lifecycle_page,
        strlen(worker_lifecycle_page), 8));
    memset(&worker_performance_result, 0,
           sizeof(worker_performance_result));
    worker_performance_runtime = script_runtime_create_deferred(
        &worker_performance_document, &budget, 4 * MIB, 1000,
        "https://permissions-query.test/", NULL,
        &worker_performance_result);
    CHECK(worker_performance_runtime != NULL
          && script_runtime_evaluate_diagnostic(
              worker_performance_runtime,
              "(()=>{pocSummary='pending';const sentinel=new Error('sentinel'),"
              "order=[],descriptor={name:'geolocation'};let getterRan=false,"
              "threw=false,bad;try{bad=navigator.permissions.query({get name(){"
              "getterRan=true;throw sentinel}})}catch(_){threw=true}const badResult="
              "threw?Promise.resolve(false):bad.then(()=>false,error=>error==="
              "sentinel);let primitiveGetterRan=false,primitive;Object."
              "defineProperty(String.prototype,'name',{configurable:true,get(){"
              "primitiveGetterRan=true;return 'geolocation'}});try{primitive="
              "navigator.permissions.query('geolocation').then(()=>false,error=>"
              "error instanceof TypeError)}finally{delete String.prototype.name};"
              "let statusBrand=false,networkBrand=false;try{Object."
              "getOwnPropertyDescriptor(PermissionStatus.prototype,'state').get."
              "call({})}catch(error){statusBrand=error instanceof TypeError}try{"
              "Object.getOwnPropertyDescriptor(NetworkInformation.prototype,'type')"
              ".get.call({})}catch(error){networkBrand=error instanceof TypeError}"
              "const first=navigator.permissions.query(descriptor);descriptor."
              "name='camera';const second=navigator.permissions.query({name:"
              "'geolocation'}),brand=Permissions.prototype.query.call("
              "Object.create(Permissions.prototype),"
              "{name:'geolocation'}).then(()=>false,error=>error instanceof "
              "TypeError);first.then(()=>order.push('permission'));queueMicrotask("
              "()=>order.push('micro'));Promise.all([first,second,badResult,brand,"
              "primitive])"
              ".then(values=>{const topOk=!threw&&getterRan&&!primitiveGetterRan&&"
              "values[2]&&values[3]&&values[4]&&"
              "values[0]!==values[1]&&values[0] instanceof PermissionStatus&&"
              "values[1] instanceof PermissionStatus&&values[0].name==="
              "'geolocation'&&values[1].name==='geolocation'&&"
              "Object.getOwnPropertyNames(values[0]).length===0&&statusBrand&&"
              "networkBrand&&Object.getOwnPropertyNames(navigator.connection)."
              "length===0&&values[0].state==='denied'&&order.join(',')==="
              "'micro,permission';const source=\"const sentinel=new Error("
              "'worker-sentinel'),order=[],descriptor={name:'geolocation'};let "
              "getterRan=false,threw=false,bad;try{bad=navigator.permissions."
              "query({get name(){getterRan=true;throw sentinel}})}catch(_){threw="
              "true}const badResult=threw?Promise.resolve(false):bad.then(()=>"
              "false,error=>error===sentinel),first=navigator.permissions.query("
              "descriptor);descriptor.name='camera';const second=navigator."
              "permissions.query({name:'geolocation'}),brand=Permissions.prototype."
              "query.call({}, {name:'geolocation'}).then(()=>false,error=>error "
              "&&error.name==='TypeError');let statusBrand=false,networkBrand=false;"
              "try{Object.getOwnPropertyDescriptor(PermissionStatus.prototype,'state')"
              ".get.call({})}catch(error){statusBrand=error?.name==='TypeError'}try{"
              "Object.getOwnPropertyDescriptor(NetworkInformation.prototype,'type')"
              ".get.call({})}catch(error){networkBrand=error?.name==='TypeError'}"
              "first.then(()=>order.push('permission'));"
              "queueMicrotask(()=>order.push('micro'));Promise.all([first,second,"
              "badResult,brand]).then(values=>postMessage({ok:!threw&&getterRan&&"
              "values[2]&&values[3]&&first instanceof Promise&&values[0]!=="
              "values[1]&&values[0] instanceof PermissionStatus&&values[1] "
              "instanceof PermissionStatus&&values[0].name==='geolocation'&&"
              "values[1].name==='geolocation'&&Object."
              "getOwnPropertyNames(values[0]).length===0&&statusBrand&&networkBrand&&"
              "Object.getOwnPropertyNames(navigator.connection).length===0&&"
              "values[0].state==='denied'&&order.join(',')==='micro,permission',"
              "threw,getterRan,bad:values[2],brand:values[3],firstPromise:first "
              "instanceof Promise,distinct:values[0]!==values[1],firstStatus:"
              "values[0] instanceof PermissionStatus,secondStatus:values[1] "
              "instanceof PermissionStatus,name:values[0].name,state:values[0]."
              "state,order:order.join(','),"
              "permissionsRealm:Object.getPrototypeOf(Permissions)===Function."
              "prototype,statusRealm:Object.getPrototypeOf(PermissionStatus)==="
              "Function.prototype}))\",url=URL.createObjectURL(new Blob([source])),"
              "worker=new Worker(url);worker.onmessage=event=>{pocSummary=topOk&&"
              "event.data.ok&&event.data.permissionsRealm&&event.data.statusRealm?"
              "'PERMISSIONS-QUERY-OK':'PERMISSIONS-QUERY-BAD:'+JSON.stringify("
              "{topOk,worker:event.data,order,threw,getterRan});worker.terminate();"
              "URL.revokeObjectURL(url)}})})()",
              "<permissions-query-semantics>", &worker_performance_result));
    for (size_t worker_turn = 0; worker_turn < 16; worker_turn++) {
        CHECK(script_runtime_advance(
            worker_performance_runtime, worker_turn, 16,
            &worker_performance_result));
    }
    if (strcmp(worker_performance_result.summary,
               "PERMISSIONS-QUERY-OK") != 0) {
        fprintf(stderr, "permissions query summary=%s error=%s\n",
                worker_performance_result.summary,
                worker_performance_result.error);
    }
    CHECK(strcmp(worker_performance_result.summary,
                 "PERMISSIONS-QUERY-OK") == 0);
    script_runtime_destroy(worker_performance_runtime);
    document_destroy(&worker_performance_document);
    CHECK(budget.current == 0);

    puts("test: Permissions answer registry names and reject unknown ones");
    CHECK(document_parse(
        &worker_performance_document, &budget, worker_lifecycle_page,
        strlen(worker_lifecycle_page), 8));
    memset(&worker_performance_result, 0,
           sizeof(worker_performance_result));
    worker_performance_runtime = script_runtime_create_deferred(
        &worker_performance_document, &budget, 4 * MIB, 1000,
        "https://permissions-registry.test/", NULL,
        &worker_performance_result);
    /* The names a bot-detection script walks (the Permissions Registry and
       the earlier PermissionName enum) resolve "denied"; a name no
       registry knows still rejects with a TypeError. */
    CHECK(worker_performance_runtime != NULL
          && script_runtime_evaluate_diagnostic(
              worker_performance_runtime,
              "(()=>{pocSummary='pending';const names=['accelerometer',"
              "'accessibility-events','ambient-light-sensor','background-sync',"
              "'bluetooth','clipboard','device-info','gyroscope','magnetometer',"
              "'midi','payment-handler','push','speaker','geolocation'];"
              "Promise.all(names.map(name=>navigator.permissions.query({name})"
              ".then(s=>s instanceof PermissionStatus&&s.name===name&&"
              "s.state==='denied',e=>'rejected:'+name))).then(values=>"
              "navigator.permissions.query({name:'no-such-permission'}).then("
              "()=>'resolved',e=>e instanceof TypeError).then(unknown=>{"
              "const bad=values.filter(v=>v!==true);pocSummary=!bad.length&&"
              "unknown===true?'PERMISSIONS-REGISTRY-OK':'PERMISSIONS-REGISTRY-"
              "BAD:'+JSON.stringify({bad,unknown})}))})()",
              "<permissions-registry>", &worker_performance_result));
    for (size_t turn = 0; turn < 8; turn++) {
        CHECK(script_runtime_advance(
            worker_performance_runtime, turn, 16,
            &worker_performance_result));
    }
    if (strcmp(worker_performance_result.summary,
               "PERMISSIONS-REGISTRY-OK") != 0) {
        fprintf(stderr, "permissions registry summary=%s error=%s\n",
                worker_performance_result.summary,
                worker_performance_result.error);
    }
    CHECK(strcmp(worker_performance_result.summary,
                 "PERMISSIONS-REGISTRY-OK") == 0);
    script_runtime_destroy(worker_performance_runtime);
    document_destroy(&worker_performance_document);
    CHECK(budget.current == 0);

    puts("test: StorageManager methods use storage tasks and Worker-local objects");
    CHECK(document_parse(
        &worker_performance_document, &budget, worker_lifecycle_page,
        strlen(worker_lifecycle_page), 8));
    static BrowserSession storage_manager_session;
    CHECK(browser_session_init(&storage_manager_session, &budget, 64 * 1024));
    memset(&worker_performance_result, 0,
           sizeof(worker_performance_result));
    worker_performance_runtime = script_runtime_create_deferred(
        &worker_performance_document, &budget, 4 * MIB, 1000,
        "https://storage-manager.test/", &storage_manager_session,
        &worker_performance_result);
    CHECK(worker_performance_runtime != NULL
          && script_runtime_evaluate_diagnostic(
              worker_performance_runtime,
              "(()=>{pocSummary='pending';const order=[],first=navigator.storage."
              "estimate(),second=navigator.storage.estimate(),brand=StorageManager."
              "prototype.estimate.call({}).then(()=>false,error=>error instanceof "
              "TypeError),forgedBrand=StorageManager.prototype.estimate.call(Object."
              "create(StorageManager.prototype)).then(()=>false,error=>error "
              "instanceof TypeError),keyboardBrand=Keyboard.prototype.getLayoutMap."
              "call(Object.create(Keyboard.prototype)).then(()=>false,error=>error "
              "instanceof TypeError),clipboardBrand=Clipboard.prototype.readText."
              "call(Object.create(Clipboard.prototype)).then(()=>false,error=>error "
              "instanceof TypeError);first.then(()=>"
              "order.push('storage'));queueMicrotask(()=>order.push('micro'));"
              "Promise.all([first,second,navigator.storage.persisted(),navigator."
              "storage.persist(),brand,forgedBrand,keyboardBrand,clipboardBrand]).then(values=>{const topOk=first instanceof "
              "Promise&&values[0]!==values[1]&&Object.getPrototypeOf(values[0])"
              "===Object.prototype&&Number.isFinite(values[0].usage)&&Number."
              "isFinite(values[0].quota)&&values[0].quota>=values[0].usage&&"
              "values[2]===false&&values[3]===false&&order.join(',')==='micro,"
              "storage'&&values[4]&&values[5]&&values[6]&&values[7];const source="
              "\"const order=[],first=navigator.storage.estimate(),second="
              "navigator.storage.estimate();first.then(()=>order.push('storage'))"
              ";queueMicrotask(()=>order.push('micro'));Promise.all([first,second,"
              "navigator.storage.persisted()]).then(values=>postMessage({ok:first "
              "instanceof Promise&&navigator.storage instanceof StorageManager&&"
              "values[0]!==values[1]&&Object.getPrototypeOf(values[0])===Object."
              "prototype&&Number.isFinite(values[0].usage)&&Number.isFinite(values"
              "[0].quota)&&values[2]===false&&order.join(',')==='micro,storage'&&"
              "typeof navigator.storage.persist==='undefined',promise:first "
              "instanceof Promise,storage:navigator.storage instanceof "
              "StorageManager,distinct:values[0]!==values[1],plain:Object."
              "getPrototypeOf(values[0])===Object.prototype,finite:Number.isFinite"
              "(values[0].usage)&&Number.isFinite(values[0].quota),persisted:values"
              "[2],order:order.join(','),persist:typeof navigator.storage.persist,"
              "realm:Object."
              "getPrototypeOf(StorageManager)===Function.prototype}))\",url=URL."
              "createObjectURL(new Blob([source])),worker=new Worker(url);worker."
              "onmessage=event=>{pocSummary=topOk&&event.data.ok&&event.data."
              "realm?'STORAGE-MANAGER-OK':'STORAGE-MANAGER-BAD:'+JSON.stringify({"
              "topOk,worker:event.data,order});worker.terminate();URL."
              "revokeObjectURL(url)}})})()",
              "<storage-manager-semantics>", &worker_performance_result));
    for (size_t worker_turn = 0; worker_turn < 16; worker_turn++) {
        CHECK(script_runtime_advance(
            worker_performance_runtime, worker_turn, 16,
            &worker_performance_result));
    }
    if (strcmp(worker_performance_result.summary,
               "STORAGE-MANAGER-OK") != 0) {
        fprintf(stderr, "storage manager summary=%s error=%s\n",
                worker_performance_result.summary,
                worker_performance_result.error);
    }
    CHECK(strcmp(worker_performance_result.summary,
                 "STORAGE-MANAGER-OK") == 0);
    script_runtime_destroy(worker_performance_runtime);
    document_destroy(&worker_performance_document);
    browser_session_destroy(&storage_manager_session);
    CHECK(budget.current == 0);

    puts("test: bounded OPFS is coherent across window and Worker realms");
    CHECK(document_parse(
        &worker_performance_document, &budget, worker_lifecycle_page,
        strlen(worker_lifecycle_page), 8));
    CHECK(browser_session_init(&storage_manager_session, &budget, 64 * 1024));
    memset(&worker_performance_result, 0,
           sizeof(worker_performance_result));
    worker_performance_runtime = script_runtime_create_deferred(
        &worker_performance_document, &budget, 6 * MIB, 1000,
        "https://opfs.test/", &storage_manager_session,
        &worker_performance_result);
    CHECK(worker_performance_runtime != NULL
          && script_runtime_evaluate_diagnostic(
              worker_performance_runtime,
              "(()=>{pocSummary='pending';(async()=>{const savedNavigator=navigator,"
              "savedStorage=savedNavigator.storage,clientGetter=Object."
              "getOwnPropertyDescriptor(globalThis,'clientInformation').get;let "
              "poisonReads=0;Object.defineProperty(globalThis,'navigator',{"
              "configurable:true,enumerable:true,get(){poisonReads++;throw Error("
              "'navigator poison')}});const clientStable=clientGetter.call("
              "globalThis)===savedNavigator,rootPromise=StorageManager.prototype."
              "getDirectory.call(savedStorage);Object.defineProperty(globalThis,"
              "'navigator',{configurable:true,enumerable:true,writable:false,value:"
              "savedNavigator});const root=await rootPromise,invalidPromise=root."
              "getFileHandle('/');let "
              "invalidName=false;try{await invalidPromise}catch(error){invalidName="
              "invalidPromise instanceof Promise&&error instanceof TypeError}let "
              "badReceiverPromise,badReceiverSync=false;try{badReceiverPromise="
              "FileSystemDirectoryHandle.prototype.getFileHandle.call({},'x')}catch"
              "(error){badReceiverSync=true}const badReceiverRejected=!"
              "badReceiverSync&&badReceiverPromise instanceof Promise&&await "
              "badReceiverPromise.then(()=>false,error=>error instanceof TypeError),"
              "symbolRejected=await root.getFileHandle(Symbol()).then(()=>false,"
              "error=>error instanceof TypeError);const "
              "dir=await root.getDirectoryHandle('save',"
              "{create:true}),file=await dir.getFileHandle('state.txt',{create:"
              "true}),writer=await file.createWritable();await writer.write('abc')"
              ";await writer.close();const snapshot=await file.getFile(),entries="
              "[];for await(const pair of dir)entries.push(pair[0]+':'+pair[1]."
              "kind);const ordered=await dir.getFileHandle('ordered.bin',{create:"
              "true}),orderedWriter=await ordered.createWritable(),seek=orderedWriter."
              "write({type:'seek',position:3}),write=orderedWriter.write('X');await "
              "Promise.all([seek,write]);await orderedWriter.close();const orderedBytes="
              "new Uint8Array(await(await ordered.getFile()).arrayBuffer()),blobFile="
              "await dir.getFileHandle('blob.txt',{create:true}),blobWriter=await "
              "blobFile.createWritable(),defaultWriter=blobWriter.getWriter();let "
              "locked=false;try{await blobWriter.write('bad')}catch(error){locked="
              "error instanceof TypeError}await defaultWriter.write(new Blob(['blob']))"
              ";await defaultWriter.close();const malformedFile=await dir."
              "getFileHandle('malformed.bin',{create:true}),malformedWriter=await "
              "malformedFile.createWritable();let missingData=false;try{await "
              "malformedWriter.write({type:'write'})}catch(error){missingData=error "
              "instanceof TypeError}await malformedWriter.abort();const blobText=await "
              "(await blobFile.getFile())"
              ".text(),bridgeHidden=typeof globalThis.__tilefinchOpfsCommand==='undefined'"
              ",source=\"(async()=>{const root=await navigator.storage."
              "getDirectory(),dir=await root.getDirectoryHandle('save'),file=await"
              " FileSystemDirectoryHandle.prototype.getFileHandle.call(dir,'state.txt')"
              ",before=await(await FileSystemFileHandle.prototype.getFile.call(file))."
              "text(),writer=await file.createWritable({keepExistingData:true});"
              "await writer.seek(3);await writer.write(new Uint8Array([33]));await "
              "writer.close();const locked=await file.createWritable({keepExistingData:"
              "true}),stream=locked instanceof WritableStream,lock=locked.getWriter();"
              "await lock.write({type:'seek',position:4});await lock.write(new Blob(['?']))"
              ";await lock.close();const after=await(await file.getFile()).text();"
              "postMessage({before,after,root:root instanceof "
              "FileSystemDirectoryHandle,rootBase:root instanceof FileSystemHandle,"
              "file:file instanceof FileSystemFileHandle,fileBase:file instanceof "
              "FileSystemHandle,stream,promise:navigator.storage.getDirectory() "
              "instanceof Promise,bridge:typeof globalThis.__tilefinchOpfsCommand})})()."
              "catch(error=>postMessage({error:error.name+':'+error.message}))\","
              "url=URL.createObjectURL(new Blob([source])),worker=new Worker(url);"
              "worker.onmessage=async event=>{try{const current=await(await file."
              "getFile()).text(),old=await snapshot.text(),aborted=await file."
              "createWritable({keepExistingData:true});await aborted.truncate(1);"
              "await aborted.abort();const afterAbort=await(await file.getFile())."
              "text(),resolved=await root.resolve(file);pocSummary=!event.data.error"
              "&&event.data.before==='abc'&&event.data.after==='abc!?'&&current==="
              "'abc!?'&&old==='abc'&&afterAbort==='abc!?'&&event.data.root&&event."
              "data.rootBase&&event.data.file&&event.data.fileBase&&event.data.stream&&"
              "event.data.promise&&event.data.bridge==='undefined'&&bridgeHidden&&locked&&"
              "clientStable&&poisonReads===0&&invalidName&&badReceiverRejected&&"
              "symbolRejected&&missingData&&"
              "blobText==='blob'&&orderedBytes.length===4&&orderedBytes[0]===0&&"
              "orderedBytes[1]===0&&orderedBytes[2]===0&&orderedBytes[3]===88&&"
              "entries.join(',')==='state.txt:file'"
              "&&resolved.join('/')==='save/state.txt'&&Object.prototype.toString."
              "call(root)==='[object FileSystemDirectoryHandle]'?'OPFS-OK':"
              "'OPFS-BAD:'+JSON.stringify({worker:event.data,current,old,afterAbort,"
              "entries,resolved});}catch(error){pocSummary='OPFS-ERROR:'+error.name"
              "+':'+error.message}worker.terminate();URL.revokeObjectURL(url)}})()."
              "catch(error=>{pocSummary='OPFS-ERROR:'+error.name+':'+error.message"
              "})})()",
              "<opfs-window-worker>", &worker_performance_result));
    for (size_t worker_turn = 0; worker_turn < 64; worker_turn++) {
        CHECK(script_runtime_advance(
            worker_performance_runtime, worker_turn, 32,
            &worker_performance_result));
    }
    if (strcmp(worker_performance_result.summary, "OPFS-OK") != 0) {
        fprintf(stderr, "OPFS summary=%s error=%s\n",
                worker_performance_result.summary,
                worker_performance_result.error);
    }
    CHECK(strcmp(worker_performance_result.summary, "OPFS-OK") == 0);
    script_runtime_destroy(worker_performance_runtime);
    document_destroy(&worker_performance_document);
    browser_session_destroy(&storage_manager_session);
    CHECK(budget.current == 0);

    CHECK(test_opfs_sync_access() == 0);
    budget_install_lexbor(&budget);

    puts("test: terminating a Worker releases its active OPFS writer");
    CHECK(document_parse(
        &worker_performance_document, &budget, worker_lifecycle_page,
        strlen(worker_lifecycle_page), 8));
    CHECK(browser_session_init(&storage_manager_session, &budget, 64 * 1024));
    memset(&worker_performance_result, 0,
           sizeof(worker_performance_result));
    worker_performance_runtime = script_runtime_create_deferred(
        &worker_performance_document, &budget, 5 * MIB, 1000,
        "https://opfs-terminate.test/", &storage_manager_session,
        &worker_performance_result);
    CHECK(worker_performance_runtime != NULL
          && script_runtime_evaluate_diagnostic(
              worker_performance_runtime,
              "(()=>{pocSummary='pending';const source=\"(async()=>{const root="
              "await navigator.storage.getDirectory(),file=await root."
              "getFileHandle('held.bin',{create:true});globalThis.held=await "
              "file.createWritable();postMessage('held')})().catch(error=>"
              "postMessage(error.name+':'+error.message))\",url=URL."
              "createObjectURL(new Blob([source])),worker=new Worker(url);worker."
              "onmessage=event=>{if(event.data!=='held'){pocSummary='OPFS-"
              "TERMINATE-ERROR:'+event.data;return}worker.terminate();setTimeout("
              "async()=>{try{const root=await navigator.storage.getDirectory(),"
              "file=await root.getFileHandle('held.bin'),writer=await file."
              "createWritable();await writer.write('released');await writer."
              "close();pocSummary=await(await file.getFile()).text()==='released'"
              "?'OPFS-TERMINATE-OK':'OPFS-TERMINATE-BAD'}catch(error){pocSummary="
              "'OPFS-TERMINATE-ERROR:'+error.name+':'+error.message}URL."
              "revokeObjectURL(url)},0)}})()",
              "<opfs-worker-termination>", &worker_performance_result));
    for (size_t worker_turn = 0; worker_turn < 64; worker_turn++) {
        CHECK(script_runtime_advance(
            worker_performance_runtime, worker_turn, 32,
            &worker_performance_result));
    }
    if (strcmp(worker_performance_result.summary,
               "OPFS-TERMINATE-OK") != 0) {
        fprintf(stderr, "OPFS termination summary=%s error=%s\n",
                worker_performance_result.summary,
                worker_performance_result.error);
    }
    CHECK(strcmp(worker_performance_result.summary,
                 "OPFS-TERMINATE-OK") == 0);
    script_runtime_destroy(worker_performance_runtime);
    document_destroy(&worker_performance_document);
    browser_session_destroy(&storage_manager_session);
    CHECK(budget.current == 0);

    puts("test: terminating a Worker cancels a pending OPFS acquisition");
    /* The owner's createSyncAccessHandle is delayed so the worker is
       terminated while its acquisition is pending. The delay goes in
       through the test seam: a page's own replacement does not reach the
       browser's forwarding (the interface snapshot), and "delayed" shows
       the forwarding called it. */
    CHECK(document_parse(
        &worker_performance_document, &budget, worker_lifecycle_page,
        strlen(worker_lifecycle_page), 8));
    CHECK(browser_session_init(&storage_manager_session, &budget, 64 * 1024));
    memset(&worker_performance_result, 0,
           sizeof(worker_performance_result));
    worker_performance_runtime = script_runtime_create_deferred(
        &worker_performance_document, &budget, 5 * MIB, 1000,
        "https://opfs-pending.test/", &storage_manager_session,
        &worker_performance_result);
    CHECK(worker_performance_runtime != NULL
          && script_runtime_evaluate_diagnostic(
              worker_performance_runtime,
              "(async()=>{pocSummary='pending';const root=await navigator.storage."
              "getDirectory(),file=await root.getFileHandle('pending.bin',{create:"
              "true}),prototype=FileSystemFileHandle.prototype,original=prototype."
              "createSyncAccessHandle;let delayed=0;__tilefinchTestBrowserPatch("
              "prototype,'createSyncAccessHandle',function(){delayed++;"
              "const receiver=this;return new Promise((resolve,reject)=>setTimeout("
              "()=>original.call(receiver).then(resolve,reject),0))});const source="
              "\"(async()=>{const root=await navigator.storage.getDirectory(),file="
              "await root.getFileHandle('pending.bin');postMessage('kill');file."
              "createSyncAccessHandle().then(handle=>handle.close(),()=>{})})()."
              "catch(error=>postMessage(error.name+':'+error.message))\",url=URL."
              "createObjectURL(new Blob([source])),worker=new Worker(url);worker."
              "onmessage=event=>{if(event.data!=='kill'){pocSummary='OPFS-PENDING-"
              "ERROR:'+event.data;return}worker.terminate();"
              "__tilefinchTestBrowserPatch(prototype,'createSyncAccessHandle',"
              "original);let waits=4;const retry=async()=>{if("
              "waits-->0){setTimeout(retry,0);return}try{const writer=await file."
              "createWritable();await writer.close();pocSummary=delayed>0?"
              "'OPFS-PENDING-OK':'OPFS-PENDING-NOT-DELAYED'}"
              "catch(error){pocSummary='OPFS-PENDING-ERROR:'+error.name+':'"
              "+error.message}URL.revokeObjectURL(url)};setTimeout(retry,0)}})()."
              "catch(error=>{pocSummary='OPFS-PENDING-ERROR:'+error.name+':'"
              "+error.message})",
              "<opfs-worker-pending-termination>", &worker_performance_result));
    for (size_t worker_turn = 0; worker_turn < 96; worker_turn++) {
        CHECK(script_runtime_advance(
            worker_performance_runtime, worker_turn, 32,
            &worker_performance_result));
    }
    if (strcmp(worker_performance_result.summary,
               "OPFS-PENDING-OK") != 0) {
        fprintf(stderr, "OPFS pending termination summary=%s error=%s\n",
                worker_performance_result.summary,
                worker_performance_result.error);
    }
    CHECK(strcmp(worker_performance_result.summary,
                 "OPFS-PENDING-OK") == 0);
    script_runtime_destroy(worker_performance_runtime);
    document_destroy(&worker_performance_document);
    browser_session_destroy(&storage_manager_session);
    CHECK(budget.current == 0);

    puts("test: OPFS is hidden outside secure contexts but admitted on loopback");
    CHECK(document_parse(
        &worker_performance_document, &budget, worker_lifecycle_page,
        strlen(worker_lifecycle_page), 8));
    CHECK(browser_session_init(&storage_manager_session, &budget, 64 * 1024));
    memset(&worker_performance_result, 0,
           sizeof(worker_performance_result));
    worker_performance_runtime = script_runtime_create_deferred(
        &worker_performance_document, &budget, 4 * MIB, 1000,
        "http://insecure.test/", &storage_manager_session,
        &worker_performance_result);
    CHECK(worker_performance_runtime != NULL
          && script_runtime_evaluate_diagnostic(
              worker_performance_runtime,
              "(()=>{const topHidden=typeof navigator.storage.getDirectory==="
              "'undefined'&&typeof FileSystemHandle==='undefined',source=\"postMessage"
              "({secure:isSecureContext,directory:typeof navigator.storage."
              "getDirectory,handle:typeof FileSystemHandle})\",url=URL."
              "createObjectURL(new Blob([source])),worker=new Worker(url);"
              "worker.onmessage=event=>{pocSummary=topHidden&&!event.data.secure&&"
              "event.data.directory==='undefined'&&event.data.handle==='undefined'?"
              "'OPFS-INSECURE-HIDDEN':'OPFS-INSECURE-EXPOSED:'+JSON.stringify("
              "event.data);worker.terminate();URL.revokeObjectURL(url)}})()",
              "<opfs-insecure-hidden>", &worker_performance_result));
    for (size_t worker_turn = 0; worker_turn < 24; worker_turn++) {
        CHECK(script_runtime_advance(
            worker_performance_runtime, worker_turn, 16,
            &worker_performance_result));
    }
    CHECK(strcmp(worker_performance_result.summary,
                 "OPFS-INSECURE-HIDDEN") == 0);
    script_runtime_destroy(worker_performance_runtime);
    document_destroy(&worker_performance_document);
    browser_session_destroy(&storage_manager_session);
    CHECK(budget.current == 0);

    CHECK(document_parse(
        &worker_performance_document, &budget, worker_lifecycle_page,
        strlen(worker_lifecycle_page), 8));
    CHECK(browser_session_init(&storage_manager_session, &budget, 64 * 1024));
    memset(&worker_performance_result, 0,
           sizeof(worker_performance_result));
    worker_performance_runtime = script_runtime_create_deferred(
        &worker_performance_document, &budget, 4 * MIB, 1000,
        "http://localhost/", &storage_manager_session,
        &worker_performance_result);
    CHECK(worker_performance_runtime != NULL
          && script_runtime_evaluate_diagnostic(
              worker_performance_runtime,
              "pocSummary='pending';navigator.storage.getDirectory().then(root=>{"
              "pocSummary=root instanceof FileSystemDirectoryHandle&&typeof "
              "globalThis.__tilefinchOpfsCommand==='undefined'?"
              "'OPFS-LOOPBACK-OK':'OPFS-LOOPBACK-BAD'})",
              "<opfs-loopback>", &worker_performance_result));
    for (size_t worker_turn = 0; worker_turn < 16; worker_turn++) {
        CHECK(script_runtime_advance(
            worker_performance_runtime, worker_turn, 16,
            &worker_performance_result));
    }
    CHECK(strcmp(worker_performance_result.summary,
                 "OPFS-LOOPBACK-OK") == 0);
    script_runtime_destroy(worker_performance_runtime);
    document_destroy(&worker_performance_document);
    browser_session_destroy(&storage_manager_session);
    CHECK(budget.current == 0);

    puts("test: stale OPFS writers cannot overwrite a cleared and recreated file");
    CHECK(document_parse(
        &worker_performance_document, &budget, worker_lifecycle_page,
        strlen(worker_lifecycle_page), 8));
    CHECK(browser_session_init(&storage_manager_session, &budget, 64 * 1024));
    CHECK(browser_session_opfs_create(
              &storage_manager_session, "https://opfs.test/", "/state",
              BROWSER_OPFS_FILE) == BROWSER_OPFS_OK
          && browser_session_opfs_write(
                 &storage_manager_session, "https://opfs.test/", "/state",
                 (const unsigned char *) "old", 3) == BROWSER_OPFS_OK);
    memset(&worker_performance_result, 0,
           sizeof(worker_performance_result));
    worker_performance_runtime = script_runtime_create_deferred(
        &worker_performance_document, &budget, 5 * MIB, 1000,
        "https://opfs.test/", &storage_manager_session,
        &worker_performance_result);
    CHECK(worker_performance_runtime != NULL
          && script_runtime_evaluate_diagnostic(
              worker_performance_runtime,
              "pocSummary='pending';(async()=>{const root=await navigator.storage."
              "getDirectory();globalThis.pendingFile=await root.getFileHandle('state')"
              ";globalThis.pendingWriter=await pendingFile.createWritable({"
              "keepExistingData:true});await pendingWriter.write({type:'write',"
              "position:0,data:'stale'});pocSummary='OPFS-STALE-READY'})()",
              "<opfs-stale-ready>", &worker_performance_result));
    for (size_t worker_turn = 0; worker_turn < 16; worker_turn++) {
        CHECK(script_runtime_advance(
            worker_performance_runtime, worker_turn, 16,
            &worker_performance_result));
    }
    CHECK(strcmp(worker_performance_result.summary,
                 "OPFS-STALE-READY") == 0
          && browser_session_clear_site_data(
                 &storage_manager_session, "https://opfs.test/")
          && browser_session_opfs_create(
                 &storage_manager_session, "https://opfs.test/", "/state",
                 BROWSER_OPFS_FILE) == BROWSER_OPFS_OK
          && browser_session_opfs_write(
                 &storage_manager_session, "https://opfs.test/", "/state",
                 (const unsigned char *) "fresh", 5) == BROWSER_OPFS_OK);
    CHECK(script_runtime_evaluate_diagnostic(
        worker_performance_runtime,
        "pocSummary='pending';pendingWriter.close().then(()=>{pocSummary="
        "'OPFS-STALE-COMMITTED'},async error=>{const text=await(await pendingFile."
        "getFile()).text(),retry=await pendingFile.createWritable({keepExistingData:"
        "true});await retry.abort();pocSummary=error.name==='InvalidStateError'&&"
        "text==='fresh'?'OPFS-STALE-OK':'OPFS-STALE-BAD:'+error.name+':'+text})",
        "<opfs-stale-close>", &worker_performance_result));
    for (size_t worker_turn = 16; worker_turn < 48; worker_turn++) {
        CHECK(script_runtime_advance(
            worker_performance_runtime, worker_turn, 16,
            &worker_performance_result));
    }
    CHECK(strcmp(worker_performance_result.summary,
                 "OPFS-STALE-OK") == 0);
    script_runtime_destroy(worker_performance_runtime);
    document_destroy(&worker_performance_document);
    browser_session_destroy(&storage_manager_session);
    CHECK(budget.current == 0);

    puts("test: Keyboard layout maps resolve on a task with branded map methods");
    CHECK(document_parse(
        &worker_performance_document, &budget, worker_lifecycle_page,
        strlen(worker_lifecycle_page), 8));
    memset(&worker_performance_result, 0,
           sizeof(worker_performance_result));
    worker_performance_runtime = script_runtime_create_deferred(
        &worker_performance_document, &budget, 4 * MIB, 1000,
        "https://keyboard-map.test/", NULL,
        &worker_performance_result);
    CHECK(worker_performance_runtime != NULL
          && script_runtime_evaluate_diagnostic(
              worker_performance_runtime,
              "(()=>{pocSummary='pending';const order=[],first=navigator.keyboard."
              "getLayoutMap(),second=navigator.keyboard.getLayoutMap();first.then"
              "(()=>order.push('keyboard'));queueMicrotask(()=>order.push('micro'))"
              ";const keyboardBrand=Keyboard.prototype.getLayoutMap.call({}).then("
              "()=>false,error=>error instanceof TypeError);Promise.all([first,"
              "second,keyboardBrand]).then(values=>{let mapBrand=false;try{"
              "KeyboardLayoutMap.prototype.get.call({},'KeyA')}catch(error){"
              "mapBrand=error instanceof TypeError}pocSummary=first instanceof "
              "Promise&&first!==second&&values[0]===values[1]&&values[0] instanceof"
              " KeyboardLayoutMap&&Object.prototype.toString.call(values[0])==="
              "'[object KeyboardLayoutMap]'&&values[0].size===0&&values[0].get("
              "'KeyA')===undefined&&!values[0].has('KeyA')&&[...values[0]].length"
              "===0&&order.join(',')==='micro,keyboard'&&values[2]&&mapBrand?"
              "'KEYBOARD-MAP-OK':'KEYBOARD-MAP-BAD:'+JSON.stringify({order,"
              "keyboardBrand:values[2],mapBrand,same:values[0]===values[1],size:values[0]."
              "size})})})()",
              "<keyboard-map-semantics>", &worker_performance_result));
    for (size_t keyboard_turn = 0; keyboard_turn < 8; keyboard_turn++) {
        CHECK(script_runtime_advance(
            worker_performance_runtime, keyboard_turn, 8,
            &worker_performance_result));
    }
    if (strcmp(worker_performance_result.summary,
               "KEYBOARD-MAP-OK") != 0) {
        fprintf(stderr, "keyboard map summary=%s error=%s\n",
                worker_performance_result.summary,
                worker_performance_result.error);
    }
    CHECK(strcmp(worker_performance_result.summary,
                 "KEYBOARD-MAP-OK") == 0);
    script_runtime_destroy(worker_performance_runtime);
    document_destroy(&worker_performance_document);
    CHECK(budget.current == 0);

    puts("test: Battery status retains its promise and event handlers");
    CHECK(document_parse(
        &worker_performance_document, &budget, worker_lifecycle_page,
        strlen(worker_lifecycle_page), 8));
    memset(&worker_performance_result, 0,
           sizeof(worker_performance_result));
    worker_performance_runtime = script_runtime_create_deferred(
        &worker_performance_document, &budget, 4 * MIB, 1000,
        "https://battery-status.test/", NULL,
        &worker_performance_result);
    CHECK(worker_performance_runtime != NULL
          && script_runtime_evaluate_diagnostic(
              worker_performance_runtime,
              "(()=>{pocSummary='pending';const first=navigator.getBattery(),"
              "second=navigator.getBattery(),handler=()=>{},bad=Navigator."
              "prototype.getBattery.call({}).then(()=>false,error=>error "
              "instanceof TypeError);Promise.all([first,second,bad]).then("
              "values=>{const battery=values[0];battery."
              "onchargingchange=handler;battery.onchargingtimechange=handler;"
              "battery.ondischargingtimechange=handler;battery.onlevelchange="
              "handler;let brand=false;try{BatteryManager.prototype.level.get}"
              "catch(_){}try{Object.getOwnPropertyDescriptor(BatteryManager."
              "prototype,'level').get.call({})}catch(error){brand=error "
              "instanceof TypeError}pocSummary=first===second&&values[0]==="
              "values[1]&&battery instanceof BatteryManager&&battery."
              "onchargingchange===handler&&battery.onchargingtimechange==="
              "handler&&battery.ondischargingtimechange===handler&&battery."
              "onlevelchange===handler&&values[2]&&Navigator.prototype."
              "getBattery.name==='getBattery'&&Navigator.prototype.getBattery."
              "length===0&&brand?'BATTERY-STATUS-OK':"
              "'BATTERY-STATUS-BAD:'+JSON.stringify({samePromise:first==="
              "second,sameManager:values[0]===values[1],handlers:[battery."
              "onchargingchange===handler,battery.onchargingtimechange==="
              "handler,battery.ondischargingtimechange===handler,battery."
              "onlevelchange===handler],brand})})})()",
              "<battery-status-semantics>", &worker_performance_result));
    for (size_t battery_turn = 0; battery_turn < 8; battery_turn++) {
        CHECK(script_runtime_advance(
            worker_performance_runtime, battery_turn, 8,
            &worker_performance_result));
    }
    if (strcmp(worker_performance_result.summary,
               "BATTERY-STATUS-OK") != 0) {
        fprintf(stderr, "battery status summary=%s error=%s\n",
                worker_performance_result.summary,
                worker_performance_result.error);
    }
    CHECK(strcmp(worker_performance_result.summary,
                 "BATTERY-STATUS-OK") == 0);
    script_runtime_destroy(worker_performance_runtime);
    document_destroy(&worker_performance_document);
    CHECK(budget.current == 0);

    puts("test: WebGPU adapter probes use Web IDL options and realm tasks");
    CHECK(document_parse(
        &worker_performance_document, &budget, worker_lifecycle_page,
        strlen(worker_lifecycle_page), 8));
    memset(&worker_performance_result, 0,
           sizeof(worker_performance_result));
    worker_performance_runtime = script_runtime_create_deferred(
        &worker_performance_document, &budget, 4 * MIB, 1000,
        "https://webgpu-probe.test/", NULL,
        &worker_performance_result);
    CHECK(worker_performance_runtime != NULL
          && script_runtime_evaluate_diagnostic(
              worker_performance_runtime,
              "(()=>{pocSummary='pending';if(!navigator.gpu){pocSummary="
              "'WEBGPU-PROBE-BAD:no-gpu';return}const accesses=[],order=[],"
              "options={get featureLevel(){accesses.push('featureLevel');return "
              "'core'},get forceFallbackAdapter(){accesses.push("
              "'forceFallbackAdapter');return false},get powerPreference(){"
              "accesses.push('powerPreference');return 'low-power'},get "
              "xrCompatible(){accesses.push('xrCompatible');return false}},"
              "request=navigator.gpu.requestAdapter(options);request.then(()=>"
              "order.push('gpu'));queueMicrotask(()=>order.push('micro'));let "
              "brand=false;try{GPU.prototype.getPreferredCanvasFormat.call({})}"
              "catch(error){brand=error instanceof TypeError}const invalid="
              "navigator.gpu.requestAdapter({powerPreference:'invalid'}).then("
              "()=>false,error=>error instanceof TypeError),primitive=navigator."
              "gpu.requestAdapter(1).then(()=>false,error=>error instanceof "
              "TypeError),symbolFeature=navigator.gpu.requestAdapter({"
              "featureLevel:Symbol()}).then(()=>false,error=>error instanceof "
              "TypeError),unknownFeature=navigator.gpu.requestAdapter({"
              "featureLevel:'future-unknown'}).then(value=>value===null);let "
              "invalidReadLater=false,badReceiverSync=false,"
              "badReceiver;const invalidOrder=navigator.gpu.requestAdapter({get "
              "powerPreference(){return 'invalid'},get xrCompatible(){"
              "invalidReadLater=true;return false}}).then(()=>false,error=>error "
              "instanceof TypeError);try{badReceiver=GPU.prototype.requestAdapter."
              "call({}).then(()=>false,error=>error instanceof TypeError)}catch(_)"
              "{badReceiverSync=true;badReceiver=Promise.resolve(false)}Promise."
              "all([request,invalid,primitive,symbolFeature,unknownFeature,"
              "invalidOrder,"
              "badReceiver]).then(values=>{const topOk=values[0]===null&&values."
              "slice(1).every(Boolean)&&"
              "accesses.join(',')==='featureLevel,forceFallbackAdapter,"
              "powerPreference,xrCompatible'&&order.join(',')==='micro,gpu'&&"
              "brand&&!invalidReadLater&&!badReceiverSync;const source=`(async()=>"
              "{const order=[],gpu=navigator.gpu,features=gpu.wgslLanguageFeatures,"
              "LocalPromise=Promise,request=gpu.requestAdapter();request.then(()=>order.push('gpu'));"
              "queueMicrotask(()=>order.push('micro'));let symbolRejected=false,"
              "forEachRejected=false,featureBrand=false,gpuBrand=false;try{"
              "features.has(Symbol())}catch(error){symbolRejected=error instanceof "
              "TypeError}try{features.forEach(5)}catch(error){forEachRejected=error"
              " instanceof TypeError}try{WGSLLanguageFeatures.prototype.has.call("
              "{})}catch(error){featureBrand=error instanceof TypeError}let second;"
              "try{second=GPU.prototype.requestAdapter.call(gpu)}catch(_){second="
              "null}try{GPU.prototype.getPreferredCanvasFormat.call({})}catch("
              "error){gpuBrand=error instanceof TypeError}const unknown=gpu."
              "requestAdapter({featureLevel:'future-unknown'}),primitive=gpu."
              "requestAdapter(1).then(()=>false,error=>error instanceof TypeError),"
              "symbolFeature=gpu.requestAdapter({featureLevel:Symbol()}).then("
              "()=>false,error=>error instanceof TypeError),badReceiver=GPU."
              "prototype.requestAdapter.call({}).then(()=>false,error=>error "
              "instanceof TypeError);globalThis.Promise={resolve(){return 9},"
              "reject(){return 9}};const poisoned=gpu.requestAdapter();globalThis."
              "Promise=LocalPromise;let inspected=false;const sentinel={get name"
              "(){inspected=true;throw Error('name touched')}},named={name:"
              "'TypeError',message:'authored'},authored=gpu.requestAdapter({get "
              "featureLevel(){throw sentinel}}).then(()=>false,error=>error==="
              "sentinel&&!inspected),namedAuthored=gpu.requestAdapter({get "
              "featureLevel(){throw named}}).then(()=>false,error=>error===named),"
              "values=await LocalPromise.all([request,second,unknown,primitive,"
              "symbolFeature,badReceiver,poisoned,authored,namedAuthored]),format=GPU.prototype."
              "getPreferredCanvasFormat.call(gpu);postMessage({ok:values[0]===null"
              "&&values[1]===null&&values[2]===null&&values.slice(3,6).every(Boolean)"
              "&&values[6]===null&&values[7]&&values[8]&&!inspected&&request instanceof LocalPromise&&poisoned instanceof LocalPromise&&"
              "second instanceof "
              "LocalPromise&&gpu instanceof GPU&&features instanceof "
              "WGSLLanguageFeatures&&features===gpu.wgslLanguageFeatures&&"
              "features.size===0&&!features.has('unsupported')&&[...features]."
              "length===0&&features.keys===features.values&&features[Symbol."
              "iterator]===features.values&&Object.prototype.toString.call("
              "features.values())==='[object Set Iterator]'&&!Object.prototype."
              "propertyIsEnumerable.call(WGSLLanguageFeatures.prototype,Symbol."
              "iterator)&&format==='bgra8unorm'"
              "&&GPU.prototype.getPreferredCanvasFormat.name==="
              "'getPreferredCanvasFormat'&&GPU.prototype.requestAdapter.name==="
              "'requestAdapter'&&features.forEach.name==='forEach'&&features."
              "forEach.length===1"
              "&&order.join(',')==='micro,gpu'&&symbolRejected&&forEachRejected&&"
              "featureBrand&&gpuBrand,gpuRealm:Object.getPrototypeOf(GPU)==="
              "Function.prototype,wgslRealm:Object.getPrototypeOf("
              "WGSLLanguageFeatures)===Function.prototype,order:order.join(',')})}"
              ")()`;const url=URL.createObjectURL(new Blob(["
              "source])),worker=new Worker(url),ownerRequest=GPU.prototype."
              "requestAdapter;GPU.prototype.requestAdapter=()=>Promise.reject("
              "'owner-poison'),ownerFormat=GPU.prototype.getPreferredCanvasFormat;"
              "GPU.prototype.getPreferredCanvasFormat=()=> 'poison';worker."
              "onmessage=event=>{GPU.prototype.requestAdapter=ownerRequest;GPU."
              "prototype.getPreferredCanvasFormat=ownerFormat;const "
              "value=event.data;pocSummary=topOk&&value.ok&&value.gpuRealm&&"
              "value.wgslRealm?'WEBGPU-PROBE-OK':'WEBGPU-PROBE-BAD:'+JSON."
              "stringify({topOk,accesses,order,worker:value});worker.terminate();"
              "URL.revokeObjectURL(url)}})})()",
              "<webgpu-probe-semantics>", &worker_performance_result));
    for (size_t gpu_turn = 0; gpu_turn < 16; gpu_turn++) {
        CHECK(script_runtime_advance(
            worker_performance_runtime, gpu_turn, 16,
            &worker_performance_result));
    }
    if (strcmp(worker_performance_result.summary,
               "WEBGPU-PROBE-OK") != 0) {
        fprintf(stderr, "webgpu probe summary=%s error=%s\n",
                worker_performance_result.summary,
                worker_performance_result.error);
    }
    CHECK(strcmp(worker_performance_result.summary,
                 "WEBGPU-PROBE-OK") == 0);
    script_runtime_destroy(worker_performance_runtime);
    document_destroy(&worker_performance_document);
    CHECK(budget.current == 0);

    puts("test: Worker fetch uses Worker base, rejects asynchronously, and preserves Request abort");
    PocDocument worker_fetch_semantics_document;
    CHECK(document_parse(
        &worker_fetch_semantics_document, &budget, worker_lifecycle_page,
        strlen(worker_lifecycle_page), 8));
    ScriptResult worker_fetch_semantics_result = {0};
    ScriptRuntime *worker_fetch_semantics_runtime =
        script_runtime_create_deferred(
            &worker_fetch_semantics_document, &budget, 4 * MIB, 1000,
            "https://worker-fetch-semantics.test/owner/", NULL,
            &worker_fetch_semantics_result);
    CHECK(worker_fetch_semantics_runtime != NULL
          && script_runtime_evaluate_diagnostic(
              worker_fetch_semantics_runtime,
              "(()=>{pocSummary='pending';const source=\"(async()=>{\"+"
              "\"let relativeRejected=false;try{new Request('relative')}\"+"
              "\"catch(error){relativeRejected=error.name==='TypeError'}\"+"
              "\"let absoluteAccepted=false;try{absoluteAccepted=new Request(\"+"
              "\"'https://worker-fetch-semantics.test/absolute').url===\"+"
              "\"'https://worker-fetch-semantics.test/absolute'}catch(_){}\"+"
              "\"let synchronous=false,invalid='none';try{const job=fetch(\"+"
              "\"'https://worker-fetch-semantics.test/rejected',\"+"
              "\"{method:'GET',body:'invalid'});invalid=await job.then(\"+"
              "\"()=>\'fulfilled\',error=>error.name)}catch(error){\"+"
              "\"synchronous=true}const resource=URL.createObjectURL(\"+"
              "\"new Blob(['ok'])),controller=new AbortController(),\"+"
              "\"request=new Request(resource,{signal:controller.signal});\"+"
              "\"controller.abort(new DOMException('stopped','AbortError'));\"+"
              "\"const aborted=await fetch(request).then(()=>\'fulfilled\',\"+"
              "\"error=>error.name);URL.revokeObjectURL(resource);postMessage(\"+"
              "\"[relativeRejected,absoluteAccepted,synchronous,invalid,\"+"
              "\"aborted].join(':'))})()\","
              "url=URL.createObjectURL(new Blob([source])),worker=new Worker(url);"
              "worker.onmessage=event=>{pocSummary=event.data;worker.terminate();"
              "URL.revokeObjectURL(url)}})()",
              "<worker-fetch-semantics>", &worker_fetch_semantics_result));
    for (size_t worker_turn = 0; worker_turn < 12; worker_turn++) {
        CHECK(script_runtime_advance(
            worker_fetch_semantics_runtime, worker_turn, 8,
            &worker_fetch_semantics_result));
    }
    if (strcmp(worker_fetch_semantics_result.summary,
               "true:true:false:TypeError:AbortError") != 0) {
        fprintf(stderr, "worker fetch semantics summary=%s error=%s\n",
                worker_fetch_semantics_result.summary,
                worker_fetch_semantics_result.error);
    }
    CHECK(strcmp(worker_fetch_semantics_result.summary,
                 "true:true:false:TypeError:AbortError") == 0);
    script_runtime_destroy(worker_fetch_semantics_runtime);
    document_destroy(&worker_fetch_semantics_document);
    CHECK(budget.current == 0);

    puts("test: Worker Request and Response preserve realm-local binary bodies");
    PocDocument worker_binary_body_document;
    CHECK(document_parse(
        &worker_binary_body_document, &budget, worker_lifecycle_page,
        strlen(worker_lifecycle_page), 8));
    ScriptResult worker_binary_body_result = {0};
    ScriptRuntime *worker_binary_body_runtime =
        script_runtime_create_deferred(
            &worker_binary_body_document, &budget, 4 * MIB, 1000,
            "https://worker-binary-body.test/owner/", NULL,
            &worker_binary_body_result);
    CHECK(worker_binary_body_runtime != NULL
          && script_runtime_evaluate_diagnostic(
              worker_binary_body_runtime,
              "(()=>{pocSummary='pending';const source=`(async()=>{"
              "const raw=new Uint8Array([65,66]).buffer,request=new "
              "Request('https://worker-binary-body.test/post',{method:"
              "'POST',body:raw}),requestBytes=new Uint8Array(await "
              "request.arrayBuffer()),storage=new Uint8Array([9,65,66,8]),"
              "view=storage.subarray(1,3),response=new Response(view),"
              "responseBytes=new Uint8Array(await response.arrayBuffer()),"
              "emptyBytes=new Uint8Array(await new Response(new "
              "ArrayBuffer(0)).arrayBuffer());postMessage([requestBytes.length,"
              "requestBytes[0],requestBytes[1],responseBytes.length,"
              "responseBytes[0],responseBytes[1],emptyBytes.length].join(':'))"
              "})()`,url=URL.createObjectURL(new Blob([source])),"
              "worker=new Worker(url);worker.onmessage=event=>{pocSummary="
              "event.data;worker.terminate();URL.revokeObjectURL(url)}})()",
              "<worker-binary-body>", &worker_binary_body_result));
    for (size_t worker_turn = 0; worker_turn < 12; worker_turn++) {
        CHECK(script_runtime_advance(
            worker_binary_body_runtime, worker_turn, 8,
            &worker_binary_body_result));
    }
    if (strcmp(worker_binary_body_result.summary,
               "2:65:66:2:65:66:0") != 0) {
        fprintf(stderr, "worker binary body summary=%s error=%s\n",
                worker_binary_body_result.summary,
                worker_binary_body_result.error);
    }
    CHECK(strcmp(worker_binary_body_result.summary,
                 "2:65:66:2:65:66:0") == 0);
    script_runtime_destroy(worker_binary_body_runtime);
    document_destroy(&worker_binary_body_document);
    CHECK(budget.current == 0);

    puts("test: Worker listener removal takes effect during dispatch");
    static const char worker_listener_removal_page[] =
        "<!doctype html><body></body>";
    PocDocument worker_listener_removal_document;
    CHECK(document_parse(
        &worker_listener_removal_document, &budget,
        worker_listener_removal_page,
        strlen(worker_listener_removal_page), 8));
    ScriptResult worker_listener_removal_result = {0};
    ScriptRuntime *worker_listener_removal_runtime =
        script_runtime_create_deferred(
            &worker_listener_removal_document, &budget, 4 * MIB, 1000,
            "https://worker-listener-removal.test/", NULL,
            &worker_listener_removal_result);
    CHECK(worker_listener_removal_runtime != NULL);
    CHECK(script_runtime_evaluate_diagnostic(
        worker_listener_removal_runtime,
        "(()=>{pocSummary='pending';const url=URL.createObjectURL(new Blob(["
        "\"postMessage('ready')\"]));const worker=new Worker(url);"
        "const stale=()=>{pocSummary='stale-listener-ran'};"
        "worker.addEventListener('message',()=>{"
        "worker.removeEventListener('message',stale);"
        "pocSummary='removed';worker.terminate();URL.revokeObjectURL(url)});"
        "worker.addEventListener('message',stale)})()",
        "<worker-listener-removal>", &worker_listener_removal_result));
    for (size_t worker_turn = 0; worker_turn < 4; worker_turn++) {
        CHECK(script_runtime_advance(
            worker_listener_removal_runtime, worker_turn, 8,
            &worker_listener_removal_result));
    }
    CHECK(strcmp(worker_listener_removal_result.summary, "removed") == 0);
    script_runtime_destroy(worker_listener_removal_runtime);
    document_destroy(&worker_listener_removal_document);
    CHECK(budget.current == 0);

    puts("test: native Worker delivery checkpoints after dispatch");
    CHECK(document_parse(
        &worker_listener_removal_document, &budget,
        worker_listener_removal_page,
        strlen(worker_listener_removal_page), 8));
    memset(&worker_listener_removal_result, 0,
           sizeof(worker_listener_removal_result));
    worker_listener_removal_runtime = script_runtime_create_deferred(
        &worker_listener_removal_document, &budget, 4 * MIB, 1000,
        "https://worker-listener-checkpoint.test/", NULL,
        &worker_listener_removal_result);
    CHECK(worker_listener_removal_runtime != NULL);
    CHECK(script_runtime_evaluate_diagnostic(
        worker_listener_removal_runtime,
        "(()=>{pocSummary='pending';const synthetic=[],target=new EventTarget;"
        "target.addEventListener('probe',()=>{synthetic.push('first');"
        "Promise.resolve().then(()=>synthetic.push('micro'))});"
        "target.addEventListener('probe',()=>synthetic.push('second'));"
        "target.dispatchEvent(new Event('probe'));synthetic.push('after');"
        "const syncOrder=synthetic.join(','),source=\"postMessage('ready')\","
        "url1=URL.createObjectURL(new Blob([source])),"
        "url2=URL.createObjectURL(new Blob([source])),w1=new Worker(url1),"
        "w2=new Worker(url2);let observed='',stale=false,crossPhase=false,"
        "samePhase=false,finished=0;"
        "const finish=()=>{if(++finished!==2)return;"
        "pocSummary=observed==='ready'&&!stale&&crossPhase&&!samePhase&&"
        "syncOrder==='first,second,after'&&"
        "synthetic.join(',')==='first,second,after,micro'"
        "?'worker-checkpoint-ok':'worker-checkpoint-failed:'"
        "+[observed,stale,crossPhase,samePhase,syncOrder,"
        "synthetic.join(',')].join('|');"
        "w1.terminate();w2.terminate();URL.revokeObjectURL(url1);"
        "URL.revokeObjectURL(url2)};let state;const lateCapture=()=>"
        "samePhase=true,lateBubble=()=>crossPhase=true;"
        "w1.addEventListener('message',()=>{let chain=Promise.resolve();"
        "for(let i=0;i<70;i++)chain=chain.then(()=>{});"
        "chain.then(()=>state='ready');"
        "w1.addEventListener('message',lateCapture,true);"
        "w1.addEventListener('message',lateBubble)},{capture:true});"
        "w1.addEventListener('message',()=>{},{capture:true});"
        "w1.addEventListener('message',()=>{observed=state||'missing';finish()});"
        "const removed=()=>stale=true;"
        "w2.addEventListener('message',()=>Promise.resolve().then("
        "()=>w2.removeEventListener('message',removed)));"
        "w2.addEventListener('message',()=>{});"
        "w2.addEventListener('message',removed);"
        "w2.addEventListener('message',finish)})()",
        "<worker-listener-checkpoint>", &worker_listener_removal_result));
    for (size_t worker_turn = 0; worker_turn < 8; worker_turn++) {
        CHECK(script_runtime_advance(
            worker_listener_removal_runtime, worker_turn, 8,
            &worker_listener_removal_result));
    }
    if (strcmp(worker_listener_removal_result.summary,
               "worker-checkpoint-ok") != 0) {
        fprintf(stderr, "worker checkpoint summary=%s error=%s\n",
                worker_listener_removal_result.summary,
                worker_listener_removal_result.error);
    }
    CHECK(strcmp(worker_listener_removal_result.summary,
                 "worker-checkpoint-ok") == 0);
    script_runtime_destroy(worker_listener_removal_runtime);
    document_destroy(&worker_listener_removal_document);
    CHECK(budget.current == 0);

    puts("test: stopped Worker delivery still completes its checkpoint");
    CHECK(document_parse(
        &worker_listener_removal_document, &budget,
        worker_listener_removal_page,
        strlen(worker_listener_removal_page), 8));
    memset(&worker_listener_removal_result, 0,
           sizeof(worker_listener_removal_result));
    worker_listener_removal_runtime = script_runtime_create_deferred(
        &worker_listener_removal_document, &budget, 4 * MIB, 1000,
        "https://worker-stopped-checkpoint.test/", NULL,
        &worker_listener_removal_result);
    CHECK(worker_listener_removal_runtime != NULL);
    CHECK(script_runtime_evaluate_diagnostic(
        worker_listener_removal_runtime,
        "(()=>{pocSummary='pending';const url=URL.createObjectURL(new Blob(["
        "\"postMessage('ready')\"])),worker=new Worker(url);let micro=false,"
        "second=false,lifetime=false;worker.addEventListener('message',event=>{"
        "Promise.resolve().then(()=>{let redispatchBlocked=false;try{worker."
        "dispatchEvent(event)}catch(error){redispatchBlocked=error.name==="
        "'InvalidStateError'}micro=true;lifetime=event.currentTarget===worker&&"
        "event.eventPhase===Event.AT_TARGET&&redispatchBlocked});"
        "event.stopImmediatePropagation();setTimeout(()=>{"
        "pocSummary=micro&&lifetime&&!second&&event.currentTarget===null&&"
        "event.eventPhase===Event.NONE?'worker-stopped-checkpoint-ok':"
        "'worker-stopped-checkpoint-failed';worker.terminate();"
        "URL.revokeObjectURL(url)},0)});worker.addEventListener('message',"
        "()=>second=true)})()",
        "<worker-stopped-checkpoint>", &worker_listener_removal_result));
    for (size_t worker_turn = 0; worker_turn < 6; worker_turn++) {
        CHECK(script_runtime_advance(
            worker_listener_removal_runtime, worker_turn, 8,
            &worker_listener_removal_result));
    }
    CHECK(strcmp(worker_listener_removal_result.summary,
                 "worker-stopped-checkpoint-ok") == 0);
    script_runtime_destroy(worker_listener_removal_runtime);
    document_destroy(&worker_listener_removal_document);
    CHECK(budget.current == 0);

    puts("test: Worker listener exceptions report after callback checkpoint");
    CHECK(document_parse(
        &worker_listener_removal_document, &budget,
        worker_listener_removal_page,
        strlen(worker_listener_removal_page), 8));
    memset(&worker_listener_removal_result, 0,
           sizeof(worker_listener_removal_result));
    worker_listener_removal_runtime = script_runtime_create_deferred(
        &worker_listener_removal_document, &budget, 4 * MIB, 1000,
        "https://worker-exception-checkpoint.test/", NULL,
        &worker_listener_removal_result);
    CHECK(worker_listener_removal_runtime != NULL);
    CHECK(script_runtime_evaluate_diagnostic(
        worker_listener_removal_runtime,
        "(()=>{pocSummary='pending';const url=URL.createObjectURL(new Blob(["
        "\"postMessage('ready')\"])),worker=new Worker(url);let state='',"
        "errorSaw=false,secondSaw=false;addEventListener('error',event=>{"
        "if(event.error?.message==='checkpoint-probe')errorSaw=state==="
        "'micro'});worker.addEventListener('message',()=>{Promise.resolve()."
        "then(()=>state='micro');throw new Error('checkpoint-probe')});"
        "worker.addEventListener('message',()=>{secondSaw=state==='micro';"
        "setTimeout(()=>{pocSummary=errorSaw&&secondSaw?"
        "'worker-exception-checkpoint-ok':"
        "'worker-exception-checkpoint-failed:'+state+':'+errorSaw+':' +"
        "secondSaw;worker.terminate();URL.revokeObjectURL(url)},0)})})()",
        "<worker-exception-checkpoint>", &worker_listener_removal_result));
    for (size_t worker_turn = 0; worker_turn < 8; worker_turn++) {
        CHECK(script_runtime_advance(
            worker_listener_removal_runtime, worker_turn, 8,
            &worker_listener_removal_result));
    }
    if (strcmp(worker_listener_removal_result.summary,
               "worker-exception-checkpoint-ok") != 0) {
        fprintf(stderr, "worker exception checkpoint summary=%s error=%s\n",
                worker_listener_removal_result.summary,
                worker_listener_removal_result.error);
    }
    CHECK(strcmp(worker_listener_removal_result.summary,
                 "worker-exception-checkpoint-ok") == 0);
    script_runtime_destroy(worker_listener_removal_runtime);
    document_destroy(&worker_listener_removal_document);
    CHECK(budget.current == 0);

    puts("test: Worker once listener is removed before invocation");
    CHECK(document_parse(
        &worker_listener_removal_document, &budget,
        worker_listener_removal_page,
        strlen(worker_listener_removal_page), 8));
    memset(&worker_listener_removal_result, 0,
           sizeof(worker_listener_removal_result));
    worker_listener_removal_runtime = script_runtime_create_deferred(
        &worker_listener_removal_document, &budget, 4 * MIB, 1000,
        "https://worker-once-order.test/", NULL,
        &worker_listener_removal_result);
    CHECK(worker_listener_removal_runtime != NULL);
    CHECK(script_runtime_evaluate_diagnostic(
        worker_listener_removal_runtime,
        "(()=>{pocSummary='pending';let nested=0;const target=new EventTarget;"
        "target.addEventListener('nested',()=>{nested++;if(nested===1)"
        "target.dispatchEvent(new Event('nested'))},{once:true});"
        "target.dispatchEvent(new Event('nested'));let count=0;const url="
        "URL.createObjectURL(new Blob([\"postMessage(1);postMessage(2)\"])),"
        "worker=new Worker(url),receive=()=>{count++;if(count===1)"
        "worker.addEventListener('message',receive,{once:true});else{"
        "pocSummary=nested===1?'once-before-ok':'once-reentered';"
        "worker.terminate();"
        "URL.revokeObjectURL(url)}};worker.addEventListener('message',"
        "receive,{once:true})})()",
        "<worker-once-order>", &worker_listener_removal_result));
    for (size_t worker_turn = 0; worker_turn < 6; worker_turn++) {
        CHECK(script_runtime_advance(
            worker_listener_removal_runtime, worker_turn, 8,
            &worker_listener_removal_result));
    }
    CHECK(strcmp(worker_listener_removal_result.summary,
                 "once-before-ok") == 0);
    script_runtime_destroy(worker_listener_removal_runtime);
    document_destroy(&worker_listener_removal_document);
    CHECK(budget.current == 0);

    puts("test: Worker methods share the EventTarget listener store");
    CHECK(document_parse(
        &worker_listener_removal_document, &budget,
        worker_listener_removal_page,
        strlen(worker_listener_removal_page), 8));
    memset(&worker_listener_removal_result, 0,
           sizeof(worker_listener_removal_result));
    worker_listener_removal_runtime = script_runtime_create_deferred(
        &worker_listener_removal_document, &budget, 4 * MIB, 1000,
        "https://worker-event-target-store.test/", NULL,
        &worker_listener_removal_result);
    CHECK(worker_listener_removal_runtime != NULL);
    CHECK(script_runtime_evaluate_diagnostic(
        worker_listener_removal_runtime,
        "(()=>{pocSummary='pending';const source="
        "\"let local=0;addEventListener('local',()=>local++);\"+"
        "\"dispatchEvent(new Event('local'));\"+"
        "\"EventTarget.prototype.addEventListener.call(self,'message',\"+"
        "\"()=>postMessage('worker:'+local))\";"
        "const url=URL.createObjectURL(new Blob([source])),worker=new Worker(url);"
        "let borrowed=false,synthetic=false,removed=false,after=false,"
        "received='';const borrowedListener=event=>{received=String(event.data);"
        "if(event.data==='worker:1')borrowed=event.target===worker"
        "&&event.currentTarget===worker};"
        "EventTarget.prototype.addEventListener.call(worker,'message',"
        "borrowedListener);worker.addEventListener('synthetic',event=>{"
        "synthetic=event.target===worker&&event.currentTarget===worker});"
        "worker.dispatchEvent(new Event('synthetic'));const removedListener="
        "()=>removed=true;worker.addEventListener('removed',removedListener);"
        "EventTarget.prototype.removeEventListener.call(worker,'removed',"
        "removedListener);worker.dispatchEvent(new Event('removed'));"
        "worker.addEventListener('after',()=>after=true);worker.onmessage=()=>{"
        "worker.terminate();worker.dispatchEvent(new Event('after'));"
        "pocSummary=borrowed&&synthetic&&!removed&&after"
        "?'worker-event-store-ok':'worker-event-store-failed:'"
        "+[borrowed,synthetic,removed,after,received].join(',');"
        "URL.revokeObjectURL(url)};worker.postMessage('go')})()",
        "<worker-event-target-store>", &worker_listener_removal_result));
    for (size_t worker_turn = 0; worker_turn < 8; worker_turn++) {
        CHECK(script_runtime_advance(
            worker_listener_removal_runtime, worker_turn, 8,
            &worker_listener_removal_result));
    }
    if (strcmp(worker_listener_removal_result.summary,
               "worker-event-store-ok") != 0) {
        fprintf(stderr, "worker event store summary=%s error=%s\n",
                worker_listener_removal_result.summary,
                worker_listener_removal_result.error);
    }
    CHECK(strcmp(worker_listener_removal_result.summary,
                 "worker-event-store-ok") == 0);
    script_runtime_destroy(worker_listener_removal_runtime);
    document_destroy(&worker_listener_removal_document);
    CHECK(budget.current == 0);

    puts("test: Worker event handlers retain registration order");
    CHECK(document_parse(
        &worker_listener_removal_document, &budget,
        worker_listener_removal_page,
        strlen(worker_listener_removal_page), 8));
    memset(&worker_listener_removal_result, 0,
           sizeof(worker_listener_removal_result));
    worker_listener_removal_runtime = script_runtime_create_deferred(
        &worker_listener_removal_document, &budget, 4 * MIB, 1000,
        "https://worker-handler-order.test/", NULL,
        &worker_listener_removal_result);
    CHECK(worker_listener_removal_runtime != NULL);
    CHECK(script_runtime_evaluate_diagnostic(
        worker_listener_removal_runtime,
        "(()=>{pocSummary='pending';const order=[],url="
        "URL.createObjectURL(new Blob([\"postMessage('ready')\"])),"
        "worker=new Worker(url),finish=value=>{order.push(value);"
        "if(order.length===3){pocSummary=order.join(',');worker.terminate();"
        "URL.revokeObjectURL(url)}};"
        "worker.addEventListener('message',()=>finish('first'));"
        "worker.onmessage=()=>finish('handler');"
        "worker.addEventListener('message',()=>finish('last'))})()",
        "<worker-handler-order>", &worker_listener_removal_result));
    for (size_t worker_turn = 0; worker_turn < 4; worker_turn++) {
        CHECK(script_runtime_advance(
            worker_listener_removal_runtime, worker_turn, 8,
            &worker_listener_removal_result));
    }
    if (strcmp(worker_listener_removal_result.summary,
               "first,handler,last") != 0) {
        fprintf(stderr, "worker handler order summary=%s error=%s\n",
                worker_listener_removal_result.summary,
                worker_listener_removal_result.error);
    }
    CHECK(strcmp(worker_listener_removal_result.summary,
                 "first,handler,last") == 0);
    CHECK(script_runtime_evaluate_diagnostic(
        worker_listener_removal_runtime,
        "(()=>{pocSummary='scope-pending';const source=\"const order=[];"
        "const finish=value=>{order.push(value);if(order.length===3)"
        "postMessage(order.join(','))};self.addEventListener('message',"
        "()=>finish('first'));self.onmessage=()=>finish('handler');"
        "self.addEventListener('message',()=>finish('last'))\",url="
        "URL.createObjectURL(new Blob([source])),worker=new Worker(url);"
        "worker.onmessage=event=>{pocSummary=event.data;worker.terminate();"
        "URL.revokeObjectURL(url)};worker.postMessage('go')})()",
        "<worker-scope-handler-order>", &worker_listener_removal_result));
    for (size_t worker_turn = 0; worker_turn < 6; worker_turn++) {
        CHECK(script_runtime_advance(
            worker_listener_removal_runtime, worker_turn + 4, 8,
            &worker_listener_removal_result));
    }
    CHECK(strcmp(worker_listener_removal_result.summary,
                 "first,handler,last") == 0);
    script_runtime_destroy(worker_listener_removal_runtime);
    document_destroy(&worker_listener_removal_document);
    CHECK(budget.current == 0);

    puts("test: secure-context status follows the native document URL");
    PocDocument insecure_context_document;
    CHECK(document_parse(
        &insecure_context_document, &budget, worker_lifecycle_page,
        strlen(worker_lifecycle_page), 8));
    ScriptResult insecure_context_result = {0};
    ScriptRuntime *insecure_context_runtime = script_runtime_create_deferred(
        &insecure_context_document, &budget,
        test_small_realm_bytes(&budget, TEST_SMALL_REALM_MARGIN_BYTES), 1000,
        "http://insecure-context.test/", NULL, &insecure_context_result);
    CHECK(insecure_context_runtime != NULL
          && script_runtime_evaluate_diagnostic(
              insecure_context_runtime,
              "pocSummary=globalThis.isSecureContext===false?"
              "'INSECURE-CONTEXT-OK':'INSECURE-CONTEXT-FAILED'",
              "<insecure-context>", &insecure_context_result)
          && strcmp(insecure_context_result.summary,
                    "INSECURE-CONTEXT-OK") == 0);
    script_runtime_destroy(insecure_context_runtime);
    document_destroy(&insecure_context_document);
    CHECK(budget.current == 0);

    puts("test: PerformanceObserver delivers bounded asynchronous records");
    static const char performance_observer_page[] =
        "<!doctype html><body></body>";
    PocDocument performance_observer_document;
    CHECK(document_parse(
        &performance_observer_document, &budget, performance_observer_page,
        strlen(performance_observer_page), 8));
    ScriptResult performance_observer_result = {0};
    ScriptRuntime *performance_observer_runtime =
        script_runtime_create_deferred(
            &performance_observer_document, &budget, 4 * MIB, 1000,
            "https://performance-observer.test/", NULL,
            &performance_observer_result);
    CHECK(performance_observer_runtime != NULL
          && script_runtime_evaluate_diagnostic(
              performance_observer_runtime,
              "(()=>{let rejected=false;try{Performance.prototype.now.call({})}"
              "catch(error){rejected=error instanceof TypeError}const json="
              "performance.toJSON();pocSummary=performance instanceof Performance"
              "&&performance instanceof EventTarget"
              "&&typeof Performance.prototype.now==='function'"
              "&&!Object.getOwnPropertyDescriptor(Performance.prototype,'now')"
              ".enumerable"
              "&&!Object.hasOwn(performance,'now')"
              "&&Number.isFinite(Performance.prototype.now.call(performance))"
              "&&rejected&&json.timeOrigin===performance.timeOrigin;const nav="
              "performance.getEntriesByType('navigation')[0],navJSON=nav.toJSON();"
              "pocSummary=pocSummary&&nav instanceof PerformanceNavigationTiming"
              "&&nav.criticalCHRestart===0&&nav.notRestoredReasons===null&&"
              "nav.confidence===null&&navJSON.criticalCHRestart===0&&"
              "navJSON.notRestoredReasons===null&&navJSON.confidence===null&&"
              "typeof PerformanceTimingConfidence==='function'"
              "?'PERFORMANCE-INTERFACE-OK':'PERFORMANCE-INTERFACE-BAD'})()",
              "<performance-interface>", &performance_observer_result)
          && strcmp(performance_observer_result.summary,
                    "PERFORMANCE-INTERFACE-OK") == 0
          && script_runtime_evaluate_diagnostic(
              performance_observer_runtime,
              "(()=>{performance.clearMarks();performance.clearMeasures();"
              "const detail={value:1},mark=performance.mark('detail-mark',"
              "{startTime:2,detail});detail.value=9;const empty=performance."
              "measure('empty',{});performance.mark('end-mark',{startTime:7});"
              "const endOnly=performance.measure('end-only',{end:'end-mark',"
              "detail:{kept:3}});let cloneError='',mixedError='';"
              "try{performance.mark('bad-detail',{detail(){}})}catch(error){"
              "cloneError=error.name}const negative=performance.measure('negative',"
              "{start:7,duration:-1});const observer="
              "new PerformanceObserver(()=>{});observer.observe({type:'mark'});"
              "observer.observe({type:'measure'});try{observer.observe({entryTypes:"
              "['mark']})}catch(error){mixedError=error.name}performance.mark("
              "'single-mark',{startTime:9});performance.measure('single-measure',"
              "{start:0,end:1});const types=observer.takeRecords().map(entry=>"
              "entry.entryType).sort().join(',');observer.disconnect();pocSummary="
              "mark instanceof PerformanceMark&&mark instanceof PerformanceEntry"
              "&&mark.detail.value===1&&empty instanceof PerformanceMeasure&&"
              "empty.duration>=0&&endOnly.startTime===0&&endOnly.duration===7&&"
              "endOnly.detail.kept===3&&cloneError==='DataCloneError'&&"
              "negative.duration===-1&&mixedError==='InvalidModificationError'"
              "&&types==='mark,measure'?'USER-TIMING-CONTRACT-OK':"
              "'USER-TIMING-CONTRACT-BAD'})()",
              "<user-timing-contract>", &performance_observer_result)
          && strcmp(performance_observer_result.summary,
                    "USER-TIMING-CONTRACT-OK") == 0
          && script_runtime_evaluate_diagnostic(
              performance_observer_runtime,
              "(()=>{__tilefinchRecordResourceTiming("
              "'https://performance-observer.test/api.js','script',2000,"
              "5000,7000,9000,12000,700,1234,true,false,false,true,3,200,"
              "'text/javascript');"
              "__tilefinchRecordResourceTiming("
              "'https://cross-origin.test/api.js','script',2000,5000,"
              "7000,9000,12000,700,1234,true,false,false,false,3,0,'');"
              "__tilefinchRecordResourceTiming("
              "'https://performance-observer.test/local.js','script',0,0,"
              "0,0,0,700,1234,false,true,false,true,0,200,"
              "'text/javascript');"
              "__tilefinchRecordResourceTiming("
              "'https://performance-observer.test/validated.js','script',"
              "0,0,0,0,0,700,1234,false,false,true,true,0,200,"
              "'text/javascript');const resource="
              "performance.getEntriesByName("
              "'https://performance-observer.test/api.js','resource')[0],"
              "opaque=performance.getEntriesByName("
              "'https://cross-origin.test/api.js','resource')[0],local="
              "performance.getEntriesByName("
              "'https://performance-observer.test/local.js','resource')[0],"
              "validated=performance.getEntriesByName("
              "'https://performance-observer.test/validated.js','resource')[0],"
              "resourceJSON=resource&&resource.toJSON(),resourceShape="
              "Object.prototype.toString.call(resource)==="
              "'[object PerformanceResourceTiming]'&&"
              "Object.keys(resource).length===0&&"
              "Object.getOwnPropertyNames(resource).length===0&&"
              "Object.getOwnPropertyDescriptor("
              "PerformanceResourceTiming.prototype,'initiatorType').get&&"
              "Object.getOwnPropertyDescriptor("
              "PerformanceResourceTiming.prototype,'initiatorType').enumerable&&"
              "resource.initiatorType==="
              "'script'&&resource.startTime<=resource.requestStart&&"
              "resource.requestStart<=resource.responseStart&&"
              "resource.responseStart<=resource.responseEnd&&"
              "resource.duration===resource.responseEnd-resource.startTime&&"
              "resource.nextHopProtocol==='h2'&&resource.transferSize===1000&&"
              "resource.encodedBodySize===700&&"
              "resource.decodedBodySize===1234&&resourceJSON.transferSize===1000&&"
              "resource.deliveryType===''&&resource.responseStatus===200&&"
              "resource.contentType==='text/javascript'&&"
              "resource.contentEncoding===''&&resource.renderBlockingStatus==="
              "'non-blocking'&&resource.finalResponseHeadersStart==="
              "resource.responseStart&&resource.firstInterimResponseStart===0&&"
              "Object.isFrozen(resource.serverTiming)&&"
              "resource.serverTiming.length===0&&resourceJSON.responseStatus===200&&"
              "resourceJSON.contentType==='text/javascript'&&"
              "opaque.nextHopProtocol===''&&opaque.domainLookupStart===0&&"
              "opaque.connectStart===0&&"
              "opaque.requestStart===0&&opaque.responseStart===0&&"
              "opaque.responseEnd>=opaque.startTime&&opaque.transferSize===0&&"
              "opaque.encodedBodySize===0&&opaque.decodedBodySize===0&&"
              "opaque.responseStatus===0&&opaque.contentType===''&&"
              "local.transferSize===0&&local.encodedBodySize===700&&"
              "local.decodedBodySize===1234&&local.deliveryType==='cache'&&"
              "validated.transferSize===300&&validated.deliveryType==='cache'&&"
              "validated.encodedBodySize===700&&validated.decodedBodySize===1234;"
              "let synchronous=true;const observer=new "
              "PerformanceObserver((list,self,options)=>{const all="
              "list.getEntries(),named=list.getEntriesByName('observed',"
              "'mark'),marks=list.getEntriesByType('mark');pocSummary="
              "!synchronous&&self===observer&&list instanceof "
              "PerformanceObserverEntryList&&all.length===2&&named.length===1"
              "&&marks.length===1&&options.droppedEntriesCount===0&&"
              "observer.takeRecords().length===0?'PERFORMANCE-OBSERVER-OK':"
              "'PERFORMANCE-OBSERVER-FAILED';observer.disconnect()});"
              "const hidden=Object.getOwnPropertyNames(observer).length===0;"
              "observer.observe({entryTypes:['mark','measure','unsupported']});"
              "performance.mark('observed',{startTime:3});"
              "performance.measure('span','observed');synchronous=false;"
              "pocSummary=hidden&&resourceShape?'pending':['state-leaked',hidden,"
              "Object.prototype.toString.call(resource),Object.keys(resource).length,"
              "resource&&resource.initiatorType,resource&&resource.startTime,"
              "resource&&resource.requestStart,resource&&resource.responseStart,"
              "resource&&resource.responseEnd,resource&&resource.duration,"
              "resource&&resource.transferSize,resource&&resource.encodedBodySize,"
              "resource&&resource.decodedBodySize,resourceJSON&&"
              "resourceJSON.transferSize].join(':')})()",
              "<performance-observer>", &performance_observer_result));
    if (strcmp(performance_observer_result.summary, "pending") != 0) {
        fprintf(stderr, "performance resource summary=%s error=%s\n",
                performance_observer_result.summary,
                performance_observer_result.error);
    }
    CHECK(strcmp(performance_observer_result.summary, "pending") == 0);
    for (size_t observer_turn = 0; observer_turn < 3; observer_turn++) {
        CHECK(script_runtime_advance(
            performance_observer_runtime, observer_turn, 8,
            &performance_observer_result));
    }
    CHECK(strcmp(performance_observer_result.summary,
                 "PERFORMANCE-OBSERVER-OK") == 0);
    CHECK(script_runtime_evaluate_diagnostic(
        performance_observer_runtime,
        "(()=>{performance.clearMarks();performance.clearMeasures();"
        "let callbackOrder='';const observer=new PerformanceObserver(list=>{"
        "callbackOrder=list.getEntriesByType('mark').map(entry=>entry.name).join(',')"
        "});observer.observe({entryTypes:['mark']});performance.mark('late',"
        "{startTime:20});performance.mark('early-a',{startTime:10});"
        "performance.mark('early-b',{startTime:10});pocSummary='ordering-pending';"
        "setTimeout(()=>{const timeline=performance.getEntriesByType('mark')"
        ".map(entry=>entry.name).join(',');pocSummary=timeline==="
        "'early-a,early-b,late'&&callbackOrder===timeline"
        "?'PERFORMANCE-ORDER-OK':'PERFORMANCE-ORDER-BAD:'+timeline+':'"
        "+callbackOrder;observer.disconnect()},1)})()",
        "<performance-order>", &performance_observer_result));
    for (size_t order_turn = 0; order_turn < 3; order_turn++) {
        CHECK(script_runtime_advance(
            performance_observer_runtime, order_turn + 4, 8,
            &performance_observer_result));
    }
    CHECK(strcmp(performance_observer_result.summary,
                 "PERFORMANCE-ORDER-OK") == 0);
    CHECK(script_runtime_evaluate_diagnostic(
        performance_observer_runtime,
        "(()=>{let synchronous=true;globalThis.__navigationLoadSeen=false;"
        "addEventListener('load',()=>__navigationLoadSeen=true);"
        "const observer=new PerformanceObserver((list)=>{const entries="
        "list.getEntriesByType('navigation'),entry=entries[0],json="
        "entry&&entry.toJSON();pocSummary=!synchronous&&"
        "document.readyState==='complete'&&__navigationLoadSeen&&"
        "entries.length===1&&entry===performance.getEntriesByType("
        "'navigation')[0]&&entry.domInteractive>0&&"
        "entry.domContentLoadedEventStart>=entry.domInteractive&&"
        "entry.domContentLoadedEventEnd>=entry.domContentLoadedEventStart&&"
        "entry.domComplete>=entry.domContentLoadedEventEnd&&"
        "entry.loadEventStart>=entry.domComplete&&"
        "entry.loadEventEnd>=entry.loadEventStart&&"
        "entry.duration===entry.loadEventEnd-entry.startTime&&"
        "json.domComplete===entry.domComplete&&"
        "json.unloadEventStart===0&&json.unloadEventEnd===0"
        "?'NAVIGATION-TIMING-LIFECYCLE-OK':"
        "'NAVIGATION-TIMING-LIFECYCLE-FAILED';observer.disconnect()});"
        "observer.observe({entryTypes:['resource','navigation']});"
        "synchronous=false;pocSummary='navigation-pending'})()",
        "<navigation-timing-observer>", &performance_observer_result));
    CHECK(strcmp(performance_observer_result.summary,
                 "navigation-pending") == 0);
    CHECK(script_runtime_evaluate_diagnostic(
        performance_observer_runtime,
        "(()=>{let value=pocSummary;globalThis.__summaryReads=0;"
        "Object.defineProperty(globalThis,'pocSummary',{configurable:true,"
        "get(){__summaryReads++;return value},set(next){value=next}})})()",
        "<result-snapshot-accessor>", &performance_observer_result));
    CHECK(script_runtime_finish_loading(performance_observer_runtime,
                                        &performance_observer_result));
    CHECK(script_runtime_evaluate_diagnostic(
        performance_observer_runtime,
        "(()=>{const reads=__summaryReads;delete globalThis.pocSummary;"
        "globalThis.pocSummary=String(reads)})()",
        "<result-snapshot-count>", &performance_observer_result));
    CHECK(strcmp(performance_observer_result.summary, "2") == 0);
    for (size_t navigation_turn = 0; navigation_turn < 3; navigation_turn++) {
        CHECK(script_runtime_advance(
            performance_observer_runtime, navigation_turn + 8, 8,
            &performance_observer_result));
    }
    CHECK(strcmp(performance_observer_result.summary,
                 "NAVIGATION-TIMING-LIFECYCLE-OK") == 0);
    script_runtime_destroy(performance_observer_runtime);
    document_destroy(&performance_observer_document);
    CHECK(budget.current == 0);

    puts("test: isolated frame messaging and trusted delivery");
    static const char parent_message_page[] =
        "<!doctype html><body><script>window.addEventListener('message',"
        "event=>globalThis.pocSummary=String(event.isTrusted)+':' +"
        "String(event instanceof MessageEvent)+':' +"
        "Object.prototype.toString.call(event)+':' +event.origin+':' +"
        "event.data.event);</script></body>";
    static const char child_message_page[] =
        "<!doctype html><body><script>parent.postMessage({event:'hello'},"
        "'*');</script></body>";
    PocDocument parent_message_document, child_message_document;
    ScriptResult parent_message_result, child_message_result;
    CHECK(document_parse(&parent_message_document, &budget,
                         parent_message_page,
                         strlen(parent_message_page), 16)
          && document_parse(&child_message_document, &budget,
                            child_message_page,
                            strlen(child_message_page), 16));
    /* Both realms keep headroom over the eager bootstrap; at exactly
       2 MiB the parent's message callback ran out of memory once the
       bootstrap grew by a few KiB (document.links/anchors,
       scrollingElement, rendered innerText). A message's source also loads
       what a page needs for its first frame window. */
    ScriptRuntime *parent_message_runtime = script_runtime_create(
        &parent_message_document, &budget, 2 * MIB + MIB / 2, 1000,
        "https://parent.test/", &parent_message_result);
    ScriptRuntime *child_message_runtime = script_runtime_create_deferred(
        &child_message_document, &budget, 2 * MIB + MIB / 2, 1000,
        "https://child.test/", NULL, &child_message_result);
    MessageTestTarget message_target = {
        parent_message_runtime, &parent_message_result
    };
    CHECK(parent_message_runtime != NULL && child_message_runtime != NULL
          && script_runtime_configure_messaging(
              child_message_runtime, true, false, false, true,
              forward_test_message,
              &message_target));
    CHECK(!script_runtime_configure_messaging(
                 child_message_runtime, false, true, false, true,
                 forward_test_message,
                 &message_target));
    CHECK(script_runtime_evaluate_diagnostic(
              child_message_runtime,
              "let blocked=false;const send=parent.postMessage;"
              "let optionReads=0;"
              "try{parent.postMessage=()=>{}}catch(error){blocked="
              "error instanceof DOMException&&error.name==='SecurityError'}"
              "let unknownBlocked=false;try{void parent.tilefinchUnknown}"
              "catch(error){unknownBlocked=error instanceof DOMException&&"
              "error.name==='SecurityError'}"
              "send({event:'hello'},{get targetOrigin(){optionReads++;"
              "return '*'}});globalThis.pocSummary=blocked&&unknownBlocked&&"
              "optionReads===1&&parent.postMessage===send&&parent.window==="
              "parent&&parent.self===parent&&parent.frames===parent&&"
              "parent.parent===parent&&parent.top===top&&parent.closed===false"
              "&&parent.opener===null&&Object.prototype.toString.call(parent)==="
              "'[object Window]'?'cross-origin-blocked':"
              "'cross-origin-writable'",
              "https://child.test/message.js", &child_message_result)
          && strcmp(child_message_result.summary,
                    "cross-origin-blocked") == 0
          && strcmp(parent_message_result.summary,
                    "true:true:[object MessageEvent]:https://child.test:hello")
                 == 0);
    CHECK(script_runtime_evaluate_diagnostic(
              child_message_runtime,
              "addEventListener('message',event=>{globalThis.pocSummary="
              "event.source===parent&&event.source.window===event.source?"
              "'parent-source-ok':'parent-source-bad'})",
              "https://child.test/parent-source.js", &child_message_result)
          && script_runtime_dispatch_message(
              child_message_runtime,
              "{\"tilefinchClone\":\"not-a-clone\",\"probe\":true}",
              "https://parent.test", 0, &child_message_result)
          && strcmp(child_message_result.summary, "parent-source-ok") == 0);
    CHECK(script_runtime_evaluate_diagnostic(
              parent_message_runtime,
              "addEventListener('message',event=>{if(event.data.event==="
              "'unavailable-source')globalThis.pocSummary=event.source===null?"
              "'unavailable-source-ok':'unavailable-source-bad'})",
              "https://parent.test/unavailable-source.js",
              &parent_message_result)
          && script_runtime_dispatch_message(
              parent_message_runtime,
              "{\"event\":\"unavailable-source\"}",
              "https://nested-child.test", -2, &parent_message_result)
          && strcmp(parent_message_result.summary,
                    "unavailable-source-ok") == 0);
    CHECK(script_runtime_evaluate_diagnostic(
              child_message_runtime,
              "setTimeout(()=>{throw new Error('child-task-probe')},0)",
              "https://child.test/task.js", &child_message_result)
          && script_runtime_advance(child_message_runtime, 0, 4,
                                    &child_message_result)
          && strstr(child_message_result.last_uncaught_callback_error,
                    "child-task-probe") != NULL
          && strstr(child_message_result.last_uncaught_callback_task,
                    "realm=child task=timer:timeout:id=") != NULL);
    script_runtime_destroy(child_message_runtime);
    script_runtime_destroy(parent_message_runtime);

    puts("test: sandbox opaque child origin and parent messaging");
    MessageOpaqueProbe opaque_message_probe = {0};
    ScriptResult opaque_message_result = {0};
    static BrowserSession opaque_message_session;
    static const char opaque_url[] = "https://opaque-child.test/";
    TilefinchRequestContext opaque_seed_context = {
        .target_url = opaque_url, .initiator_url = opaque_url,
        .top_level_url = opaque_url, .method = "GET",
        .mode = TILEFINCH_REQUEST_MODE_SAME_ORIGIN,
        .credentials = TILEFINCH_CREDENTIALS_INCLUDE,
        .destination = TILEFINCH_DESTINATION_OTHER
    };
    CHECK(browser_session_init(&opaque_message_session, &budget,
                               64 * 1024)
          && browser_session_storage_set(
                 &opaque_message_session, opaque_url, true, "secret",
                 "STORAGE_SECRET", strlen("STORAGE_SECRET"))
          && browser_session_cookie_set_context(
                 &opaque_message_session, &opaque_seed_context,
                 "secret=COOKIE_SECRET; Secure; SameSite=None"));
    /* 3 MiB: the bootstrap alone leaves a 2 MiB realm almost no headroom,
       so this child-frame setup passed or ran out of memory depending on
       how unrelated bootstrap bytecode happened to pack. */
    ScriptRuntime *opaque_message_runtime = script_runtime_create_deferred(
        &child_message_document, &budget, 3 * MIB, 1000,
        opaque_url, &opaque_message_session, &opaque_message_result);
    CHECK(opaque_message_runtime != NULL
          && script_runtime_configure_messaging(
              opaque_message_runtime, true, false, true, true,
              count_test_message, &opaque_message_probe)
          && script_runtime_evaluate_diagnostic(
              opaque_message_runtime,
              "let domainBlocked=false;try{document.domain='example.test'}"
              "catch(error){domainBlocked=error instanceof DOMException&&"
              "error.name==='SecurityError'}parent.postMessage({event:"
              "'opaque'},'*');globalThis.pocSummary=location.origin==='null'"
              "&&origin==='null'&&opener===null&&open()===null&&domainBlocked"
              "&&(()=>{try{void localStorage;return false}catch(error){return "
              "error.name==='SecurityError'}})()"
              "&&(()=>{try{void sessionStorage;return false}catch(error){return "
              "error.name==='SecurityError'}})()"
              "&&document.cookie===''"
              "?'OPAQUE-ORIGIN-OK':'OPAQUE-ORIGIN-FAILED'",
              "https://opaque-child.test/probe.js",
              &opaque_message_result)
          && strcmp(opaque_message_result.summary,
                    "OPAQUE-ORIGIN-OK") == 0
          && opaque_message_probe.calls == 1);
    script_runtime_destroy(opaque_message_runtime);
    const char *retained_secret = NULL;
    size_t retained_secret_length = 0;
    CHECK(browser_session_storage_get(
              &opaque_message_session, opaque_url, true, "secret",
              &retained_secret, &retained_secret_length)
          && retained_secret_length == strlen("STORAGE_SECRET")
          && memcmp(retained_secret, "STORAGE_SECRET",
                    retained_secret_length) == 0);
    browser_session_destroy(&opaque_message_session);

    /* A failed child-global setup still completes the irreversible scope
       transition, but must not publish the proposed callback opaque. The
       realm has room for the posts below: with only 128 KiB over the
       bootstrap, their one 128 KiB heap request fits or not by a few
       hundred bytes, and a small refusal after it fits throws. */
    ScriptResult failed_message_result = {0};
    ScriptRuntime *failed_message_runtime = script_runtime_create_deferred(
        &child_message_document, &budget,
        test_small_realm_bytes(&budget, 2u * TEST_SMALL_REALM_MARGIN_BYTES),
        1000,
        "https://failed-child.test/", NULL, &failed_message_result);
    MessageOpaqueProbe *failed_message_opaque =
        malloc(sizeof(*failed_message_opaque));
    CHECK(failed_message_runtime != NULL && failed_message_opaque != NULL);
    *failed_message_opaque = (MessageOpaqueProbe) {0};
    script_runtime_bound_allocator_cache(failed_message_runtime, 0, 0);
    (void) script_runtime_collect_and_trim(failed_message_runtime);
    budget_inject_failure_after(&budget, 0);
    bool failed_message_configured = script_runtime_configure_messaging(
        failed_message_runtime, true, false, false, true,
        count_test_message,
        failed_message_opaque);
    budget_clear_failure_injection(&budget);
    CHECK(!failed_message_configured);
    free(failed_message_opaque);
    failed_message_opaque = NULL;
    CHECK(!script_runtime_configure_messaging(
                 failed_message_runtime, false, true, false, true,
                 count_test_message, NULL)
          && script_runtime_evaluate_diagnostic(
                 failed_message_runtime,
                 "let failed='';try{parent.postMessage({event:'test'},'*');"
                 "top.postMessage({event:'x'.repeat(160)},'*')}catch(error)"
                 "{failed=error.name}globalThis.pocSummary=failed===''&&"
                 "typeof __tilefinchPostParentMessage==='undefined'&&"
                 "typeof __tilefinchPostTopMessage==='undefined'"
                 "?'failed-child-safe':'failed-child-bad:'+failed",
                 "<failed-child-post-message>", &failed_message_result)
          && strcmp(failed_message_result.summary,
                    "failed-child-safe") == 0);
    script_runtime_destroy(failed_message_runtime);
    document_destroy(&child_message_document);
    document_destroy(&parent_message_document);
    CHECK(budget.current == 0);

    /* Last: it installs its own budget for the parser. */
    CHECK(test_hidden_mutation_relayouts() == 0);
    CHECK(test_image_marker_and_focus_reuse() == 0);
    CHECK(test_relayout_style_reuse() == 0);
    CHECK(test_relayout_structure_subjects() == 0);
    CHECK(test_relayout_identity_attribute_kinds() == 0);
    CHECK(test_relayout_identity_subject_arguments() == 0);
    CHECK(test_relayout_style_append_keyed() == 0);
    CHECK(test_relayout_style_append_unchanged() == 0);
    CHECK(test_frame_image_source_swaps() == 0);
    CHECK(test_frame_failed_image_keeps_background() == 0);
    CHECK(test_image_swap_accounting() == 0);
    CHECK(test_frame_media_device_features() == 0);
    CHECK(test_relayout_tail_style_past_source_bound() == 0);
    CHECK(test_geometry_after_transient_probe() == 0);
    CHECK(test_geometry_reads_apply_records_once() == 0);
    CHECK(test_transient_journal_skips_relayout() == 0);
    CHECK(test_detached_record_keeps_has_styles() == 0);
    CHECK(test_bounded_focus_relayout() == 0);
    CHECK(test_bounded_focus_consecutive_region() == 0);
    CHECK(test_bounded_focus_observer_pass_deferred() == 0);
    CHECK(test_bounded_focus_image_reveal_classifier() == 0);
    CHECK(test_bounded_focus_late_paint() == 0);
    CHECK(test_bounded_focus_reveal() == 0);
    CHECK(test_bounded_focus_shift() == 0);
    CHECK(test_bounded_focus_float_columns() == 0);
    CHECK(test_relayout_style_table_sizing() == 0);
    CHECK(test_relayout_adopted_append_keeps_user_rules() == 0);
    CHECK(test_relayout_empty_adopted_append_stays_in_order() == 0);
    CHECK(test_relayout_stale_children_reach_has() == 0);
    CHECK(test_relayout_identity_bound_survives_removal() == 0);
    CHECK(test_relayout_pseudo_absent_adjusted_parents() == 0);
    CHECK(test_relayout_pseudo_absent_steady() == 0);
    CHECK(test_full_rebuild_shares_discovery_styles() == 0);
    CHECK(test_tiny_budget_rejection() == 0);
    return 0;
}

static bool pump_script_network(ScriptRuntime *runtime, ScriptResult *result)
{
    for (size_t pump = 0; pump < 500; pump++) {
        if (!script_runtime_advance(runtime, 4, 4, result)) return false;
        if (result->pending_tasks == 0) return true;
    }
    return false;
}

static bool test_javascript_binary_responses(Budget *budget, unsigned port)
{
    size_t baseline = budget->current;
    static const char html[] =
        "<!doctype html><title>Binary response</title><body></body>";
    PocDocument document = {0};
    ScriptResult result = {0};
    char document_url[256];
    snprintf(document_url, sizeof(document_url),
             "http://127.0.0.1:%u/page", port);
    CHECK(document_parse(&document, budget, html, sizeof(html) - 1, 17));
    ScriptRuntime *runtime = script_runtime_create(
        &document, budget, 4u * MIB, 5000, document_url, &result);
    CHECK(runtime != NULL && result.success);

    static const char synchronous_probe[] =
        "(()=>{const own=(object,name)=>Object.prototype.hasOwnProperty.call("
        "object,name),raw=__tilefinchFetchSync('GET','/binary',undefined,'','',"
        "'cors','same-origin'),bytes=new Uint8Array(raw.bodyBytes),"
        "textRaw=__tilefinchFetchSync('GET','/final',undefined,'','','cors',"
        "'same-origin'),textXhr=new XMLHttpRequest;"
        "textXhr.open('GET','/binary',false);textXhr.send();"
        "const checks=[!own(raw,'body'),"
        "raw.bodyBytes instanceof ArrayBuffer,raw.bodyLength===5,"
        "bytes.join(',')==='0,65,195,169,66',!own(textRaw,'body'),"
        "own(textRaw,'bodyBytes'),textRaw.bodyLength===textRaw.bodyBytes.byteLength,"
        "textXhr.responseText.length===4,textXhr.responseText.charCodeAt(0)===0,"
        "textXhr.responseText.charCodeAt(2)===233,textXhr.response==="
        "textXhr.responseText];globalThis.pocSummary=checks.every(Boolean)"
        "?'binary-sync-ok':'binary-sync-failed:'+checks.join(',');})()";
    CHECK(script_runtime_evaluate_diagnostic(
              runtime, synchronous_probe, "<binary-sync-probe>", &result)
          && strcmp(result.summary, "binary-sync-ok") == 0
          && result.last_xhr_response_bytes == 5
          && result.last_xhr_response_text_units == 4
          && result.last_xhr_response_type[0] == '\0');

    /* A Window XHR with a non-default responseType must be asynchronous.
       Still exercise all four native typed-response paths. */
    static const char typed_probe[] =
        "(async()=>{const get=(url,type)=>new Promise((resolve,reject)=>{"
        "const xhr=new XMLHttpRequest;xhr.open('GET',url);xhr.responseType=type;"
        "xhr.onload=()=>resolve(xhr);xhr.onerror=reject;xhr.send()});"
        "const arrayXhr=await get('/binary','arraybuffer'),"
        "textArrayXhr=await get('/final','arraybuffer'),"
        "jsonXhr=await get('/binary-json','json'),"
        "blobXhr=await get('/binary','blob');"
        "let guarded=false;try{void arrayXhr.responseText;}"
        "catch(error){guarded=error.name==='InvalidStateError';}"
        "const checks=[new Uint8Array(arrayXhr.response).join(',')"
        "==='0,65,195,169,66',new TextDecoder().decode(textArrayXhr.response)"
        ".startsWith('method=GET;'),guarded,jsonXhr.response?.ok===true"
        "&&jsonXhr.response.n===7,blobXhr.response instanceof Blob"
        "&&blobXhr.response.size===5&&blobXhr.response.type==="
        "'application/octet-stream'];globalThis.pocSummary=checks.every(Boolean)"
        "?'binary-typed-ok':'binary-typed-failed:'+checks.join(',')})()"
        ".catch(error=>globalThis.pocSummary='binary-typed-error:'+error)";
    CHECK(script_runtime_evaluate_diagnostic(
              runtime, typed_probe, "<binary-typed-probe>", &result)
          && pump_script_network(runtime, &result)
          && strcmp(result.summary, "binary-typed-ok") == 0
          && result.last_xhr_response_bytes == 5
          && result.last_xhr_response_text_units == 0
          && strcmp(result.last_xhr_response_type, "blob") == 0);

    static const char asynchronous_probe[] =
        "(()=>{const checks=[];globalThis.pocSummary='pending';"
        "fetch('/binary').then(response=>{checks.push(response.body!==null,"
        "!response.bodyUsed);response._bytes=new Uint8Array([88]);"
        "response._body='poison';"
        "const clone=response.clone();return response.arrayBuffer().then("
        "buffer=>{checks.push(new Uint8Array(buffer).join(',')==="
        "'0,65,195,169,66',response.bodyUsed);return clone.text();}).then("
        "text=>checks.push("
        "text.length===4,text.charCodeAt(0)===0,text.charCodeAt(2)===233,"
        "clone.bodyUsed));}).then("
        "()=>fetch('/binary-json'))"
        ".then(response=>{response._body='poison';return "
        "response.json();}).then(value=>{checks.push(value.ok===true&&"
        "value.n===7);const response=new Response('A\\u00e9B');"
        "response._bytes=new Uint8Array([88]);return "
        "response.arrayBuffer().then(buffer=>checks.push("
        "new Uint8Array(buffer).join(',')==='65,195,169,66',"
        "response.bodyUsed));})"
        ".then(()=>{globalThis.pocSummary=checks.every(Boolean)?"
        "'binary-fetch-ok':'binary-fetch-failed:'+checks.join(',');})"
        ".catch(error=>globalThis.pocSummary='binary-fetch-error:'+error);})()";
    bool binary_evaluated = script_runtime_evaluate_diagnostic(
        runtime, asynchronous_probe, "<binary-fetch-probe>", &result);
    bool binary_pumped = binary_evaluated
        && pump_script_network(runtime, &result);
    bool binary_valid = binary_pumped
        && strcmp(result.summary, "binary-fetch-ok") == 0;
    if (!binary_valid) {
        fprintf(stderr,
                "binary-fetch evaluated=%d pumped=%d summary=\"%s\" "
                "error=\"%s\"\n",
                binary_evaluated, binary_pumped, result.summary,
                result.error);
    }
    CHECK(binary_valid);

    static const char policy_probe[] =
        "(()=>{globalThis.pocSummary='pending';const checks=[];"
        "Promise.all(["
        "fetch('/same').then(async r=>{checks.push(r.redirected===true,"
        "r.type==='basic',r.url.includes('/final'),(await r.text())."
        "startsWith('method=GET;'))}),"
        "fetch('/same',{redirect:'error'}).then(()=>checks.push(false),"
        "e=>checks.push(e instanceof TypeError)),"
        "fetch('/same',{redirect:'manual'}).then(async r=>{checks.push("
        "r.status===0,r.type==='opaqueredirect',r.redirected===false,"
        "r.url==='',r.headers.keys().next().done,r.body===null,"
        "(await r.text())==='')}),"
        "fetch('/binary',{integrity:"
        "'sha256-SQ+rxfSdXaBALAGtKwDHAq792hcFStFDksl71i2H2+Y='})"
        ".then(r=>r.arrayBuffer()).then(b=>checks.push("
        "new Uint8Array(b).join(',')==='0,65,195,169,66')),"
        "fetch('/binary',{integrity:'sha256-AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"
        "AAAAAAAAAAA='}).then(()=>checks.push(false),e=>checks.push("
        "e instanceof TypeError)),"
        "fetch('/final',{cache:'only-if-cached',mode:'same-origin'}).then("
        "()=>checks.push(false),e=>checks.push(e instanceof TypeError)),"
        "fetch('/final?cache=no-store',{cache:'no-store'}).then(r=>r.text())."
        "then(t=>checks.push(t.includes('cache-control=no-cache')&&"
        "t.includes('pragma=no-cache'))),"
        "fetch('/final?cache=no-cache',{cache:'no-cache'}).then(r=>r.text())."
        "then(t=>checks.push(t.includes('cache-control=max-age=0')&&"
        "t.includes('pragma=<none>'))),"
        "fetch('/final?cache=reload',{cache:'reload'}).then(r=>r.text())."
        "then(t=>checks.push(t.includes('cache-control=no-cache')&&"
        "t.includes('pragma=no-cache'))),"
        "(()=>{const stream=new ReadableStream({start(c){c.enqueue("
        "new Uint8Array([79,75]));c.close()}}),response=new Response(stream);"
        "return response.text().then(text=>checks.push(text==='OK',"
        "response.bodyUsed,response.body.locked))})()"
        "]).then(()=>{globalThis.pocSummary=checks.every(Boolean)?"
        "'fetch-policy-ok':'fetch-policy-failed:'+checks.join(',')})"
        ".catch(e=>globalThis.pocSummary='fetch-policy-error:'+e)})()";
    bool policy_evaluated = script_runtime_evaluate_diagnostic(
        runtime, policy_probe, "<fetch-policy-probe>", &result);
    bool policy_pumped = policy_evaluated
        && pump_script_network(runtime, &result);
    if (!policy_pumped || strcmp(result.summary, "fetch-policy-ok") != 0) {
        fprintf(stderr, "fetch-policy evaluated=%d pumped=%d summary=\"%s\" "
                        "error=\"%s\"\n",
                policy_evaluated, policy_pumped, result.summary, result.error);
    }
    CHECK(policy_pumped && strcmp(result.summary, "fetch-policy-ok") == 0);

    static const char local_blob_probe[] =
        "(()=>{globalThis.pocSummary='pending';const stats="
        "__tilefinchNetworkQueueStats,before=[stats.admitted,stats.launched,"
        "stats.currentCount,stats.localBlobReads,stats.localBlobFailures],"
        "checks=[],type='application/x-tilefinch-local';"
        "const fetchBlob=new Blob([new Uint8Array([0,65,255])],{type}),"
        "fetchURL=URL.createObjectURL(fetchBlob),fetchJob=fetch(fetchURL)"
        ".then(response=>{checks.push(response.status===200,response.url==="
        "fetchURL,response.headers.get('content-type')===type,response.body!=="
        "null);return response.arrayBuffer()}).then(buffer=>checks.push("
        "new Uint8Array(buffer).join(',')==='0,65,255'));"
        "const integrityJob=fetch(fetchURL,{integrity:"
        "'sha256-+uEshcsbaspQcMiDfCtyBmXzWvq+Lc1QTWyXDeiA2DQ='})"
        ".then(response=>response.arrayBuffer()).then(buffer=>checks.push("
        "new Uint8Array(buffer).join(',')==='0,65,255')),mismatchJob="
        "fetch(fetchURL,{integrity:'sha256-AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"
        "AAAAAAAAAAA='}).then(()=>false,error=>error instanceof TypeError);"
        "URL.revokeObjectURL(fetchURL);"
        "const order=[],xhrBlob=new Blob(['local-xhr'],{type:'text/plain'}),"
        "xhrURL=URL.createObjectURL(xhrBlob),xhrJob=new Promise(resolve=>{"
        "const xhr=new XMLHttpRequest;xhr.onreadystatechange=()=>order.push("
        "xhr.readyState);xhr.onload=()=>order.push(5);xhr.onloadend=()=>{"
        "order.push(6);checks.push(xhr.status===200,xhr.responseURL===xhrURL,"
        "xhr.getResponseHeader('content-type')==='text/plain',"
        "new TextDecoder().decode(xhr.response)==='local-xhr',"
        "order.join(',')==='1,9,2,3,4,5,6');resolve()};xhr.open('GET',xhrURL);"
        "xhr.responseType='arraybuffer';xhr.send();order.push(9);"
        "URL.revokeObjectURL(xhrURL)});"
        "const stressBlob=new Blob(['local']),stressURL="
        "URL.createObjectURL(stressBlob),stress=[];for(let i=0;i<8;i++)"
        "stress.push(new Promise(resolve=>{const xhr=new XMLHttpRequest;"
        "xhr.onload=()=>resolve(xhr.responseText==='local');xhr.onerror=()=>"
        "resolve(false);xhr.open('GET',stressURL);xhr.send()}));"
        "URL.revokeObjectURL(stressURL);const revokedJob=fetch(stressURL)"
        ".then(()=>false,error=>error instanceof TypeError);"
        "Promise.all([fetchJob,integrityJob,mismatchJob,xhrJob,revokedJob,"
        "...stress]).then(values=>{"
        "checks.push(values[2]===true,values[4]===true,"
        "values.slice(5).every(Boolean),"
        "stats.admitted===before[0],stats.launched===before[1],"
        "stats.currentCount===before[2],stats.localBlobReads-before[3]===12,"
        "stats.localBlobFailures-before[4]===1);globalThis.pocSummary="
        "checks.every(Boolean)?'local-blob-ok':'local-blob-failed:'+"
        "checks.join(',')+':order='+order.join(',')}).catch(error=>"
        "globalThis.pocSummary='local-blob-error:'+error);})()";
    bool local_blob_evaluated = script_runtime_evaluate_diagnostic(
        runtime, local_blob_probe, "<local-blob-probe>", &result);
    bool local_blob_pumped = local_blob_evaluated
        && pump_script_network(runtime, &result);
    bool local_blob_valid = local_blob_pumped
        && strcmp(result.summary, "local-blob-ok") == 0;
    if (!local_blob_valid) {
        fprintf(stderr,
                "local-blob evaluated=%d pumped=%d summary=\"%s\" "
                "error=\"%s\"\n",
                local_blob_evaluated, local_blob_pumped, result.summary,
                result.error);
    }
    CHECK(local_blob_valid);

    /* Text response is available during LOADING, not only after progress.
       Aborting must not leave the previous body observable in UNSENT. */
    static const char xhr_loading_probe[] =
        "(()=>{globalThis.pocSummary='pending';const checks=[],url="
        "URL.createObjectURL(new Blob(['response-body'],{type:'text/plain'}));"
        "Promise.all(['','text','arraybuffer'].map(type=>new Promise(resolve=>{"
        "const xhr=new XMLHttpRequest;checks.push(xhr.response==='');"
        "xhr.open('GET',url);xhr.responseType=type;"
        "checks.push(xhr.response===(type==='arraybuffer'?null:''));"
        "xhr.onreadystatechange=()=>{if(xhr.readyState===2)checks.push("
        "xhr.response===(type==='arraybuffer'?null:''));"
        "if(xhr.readyState===3)checks.push(type==='arraybuffer'?"
        "xhr.response===null:xhr.response==='response-body'&&"
        "xhr.response===xhr.responseText)};"
        "xhr.onprogress=()=>{checks.push(type==='arraybuffer'?"
        "xhr.response===null:xhr.response==='response-body');"
        "if(type!=='arraybuffer'){xhr.abort();checks.push(xhr.readyState===0,"
        "xhr.response==='',xhr.responseText==='');resolve()}};"
        "xhr.onload=()=>{checks.push(xhr.response instanceof ArrayBuffer,"
        "new TextDecoder().decode(xhr.response)==='response-body');resolve()};"
        "xhr.send()}))).then(()=>{URL.revokeObjectURL(url);"
        "globalThis.pocSummary=checks.every(Boolean)?'xhr-loading-ok':"
        "'xhr-loading-failed:'+checks.join(',')})})()";
    CHECK(script_runtime_evaluate_diagnostic(runtime, xhr_loading_probe,
                                            "<xhr-loading-probe>", &result));
    CHECK(pump_script_network(runtime, &result));
    if (strcmp(result.summary, "xhr-loading-ok") != 0)
        fprintf(stderr, "XHR loading summary: %s\n", result.summary);
    CHECK(strcmp(result.summary, "xhr-loading-ok") == 0);

    static const char xhr_abort_terminal_probe[] =
        "(()=>{globalThis.pocSummary='pending';const checks=[],url="
        "URL.createObjectURL(new Blob(['old-response'],{type:'text/plain'}));"
        "const x=new XMLHttpRequest;x.open('GET',url,false);x.send();"
        "checks.push(x.readyState===4,x.status===200,x.responseText==='old-response');"
        "let terminalEvents=0;for(const n of ['readystatechange','abort','loadend'])"
        "x.addEventListener(n,()=>terminalEvents++);x.abort();checks.push("
        "x.readyState===0,x.status===0,x.responseURL==='',x.responseText==='',"
        "x.getAllResponseHeaders()==='',terminalEvents===0);"
        "const idle=new XMLHttpRequest;idle.open('GET',url);idle.abort();"
        "checks.push(idle.readyState===1);"
        "const active=new XMLHttpRequest,order=[];active.open('GET',url);"
        "active.onreadystatechange=()=>order.push('state'+active.readyState);"
        "active.onabort=()=>order.push('abort'+active.readyState);"
        "active.onloadend=()=>order.push('end'+active.readyState);"
        "active.onloadstart=()=>{active.abort();order.push('return'+active.readyState)};"
        "active.send();checks.push(order.join(',')==='state4,abort4,end4,return0',"
        "active.status===0,active.responseURL==='');"
        "const reused=new XMLHttpRequest;let aborts=0,loads=0;"
        "reused.onloadstart=()=>{if(!aborts)reused.abort()};"
        "reused.onabort=()=>{aborts++;reused.open('GET',url);reused.send()};"
        "reused.onload=()=>loads++;reused.onloadend=()=>{checks.push("
        "aborts===1,loads===1,reused.status===200,reused.responseText==='old-response');"
        "URL.revokeObjectURL(url);globalThis.pocSummary=checks.every(Boolean)?"
        "'xhr-abort-terminal-ok':'xhr-abort-terminal-failed:'+checks.join(',')};"
        "reused.open('GET',url);reused.send()})()";
    CHECK(script_runtime_evaluate_diagnostic(runtime, xhr_abort_terminal_probe,
                                            "<xhr-abort-terminal>", &result));
    CHECK(pump_script_network(runtime, &result));
    if (strcmp(result.summary, "xhr-abort-terminal-ok") != 0)
        fprintf(stderr, "XHR abort terminal summary: %s\n", result.summary);
    CHECK(strcmp(result.summary, "xhr-abort-terminal-ok") == 0);

    /* A promise run during progress can abort or reopen before DONE. The
       old synchronous response loop incorrectly fired the stale load first. */
    static const char xhr_checkpoint_cancel_probe[] =
        "(()=>{globalThis.pocSummary='pending';const checks=[],url="
        "URL.createObjectURL(new Blob(['owned-response']));"
        "Promise.all(['abort','reopen'].map(mode=>new Promise(resolve=>{"
        "const x=new XMLHttpRequest;let phase=0,oldLoad=false;"
        "x.open('GET',url);x.onprogress=()=>{if(phase===0)"
        "Promise.resolve().then(()=>{phase=1;checks.push(!oldLoad);"
        "if(mode==='abort'){x.abort();resolve()}else{"
        "x.open('GET',url);x.send()}})};"
        "x.onload=()=>{if(phase===0)oldLoad=true;else{"
        "checks.push(x.responseText==='owned-response');resolve()}};"
        "x.send()}))).then(()=>{URL.revokeObjectURL(url);"
        "globalThis.pocSummary=checks.length===3&&checks.every(Boolean)?"
        "'xhr-checkpoint-cancel-ok':'xhr-checkpoint-cancel-failed'})})()";
    CHECK(script_runtime_evaluate_diagnostic(runtime, xhr_checkpoint_cancel_probe,
                                            "<xhr-checkpoint-cancel>", &result));
    CHECK(pump_script_network(runtime, &result));
    CHECK(strcmp(result.summary, "xhr-checkpoint-cancel-ok") == 0);

    static const char xhr_sync_checkpoint_probe[] =
        "(()=>{const url=URL.createObjectURL(new Blob(['owned-response'])),"
        "x=new XMLHttpRequest;let ran=false,stayedSync=true;"
        "x.open('GET',url,false);x.onreadystatechange=()=>{"
        "if(x.readyState===4)Promise.resolve().then(()=>ran=true)};"
        "x.onload=()=>{stayedSync=!ran};x.send();"
        "const t=new EventTarget;let queued=false;t.addEventListener('x',()=>{"
        "Promise.resolve().then(()=>queued=true)});"
        "t.addEventListener('x',()=>{stayedSync=stayedSync&&!queued});"
        "t.dispatchEvent(new Event('x'));URL.revokeObjectURL(url);"
        "globalThis.pocSummary=stayedSync?'xhr-sync-checkpoint-ok':'failed'})()";
    CHECK(script_runtime_evaluate_diagnostic(runtime, xhr_sync_checkpoint_probe,
                                            "<xhr-sync-checkpoint>", &result));
    CHECK(strcmp(result.summary, "xhr-sync-checkpoint-ok") == 0);

    ScriptXHRDiagnostics responses = {0};
    budget_inject_failure_after(budget, 0);
    CHECK(!script_runtime_xhr_diagnostics(runtime, true, &responses));
    budget_clear_failure_injection(budget);
    CHECK(script_runtime_xhr_diagnostics(runtime, false, &responses));
    CHECK(responses.count == 0);
    static const char xhr_diagnostics_hook_probe[] =
        "globalThis.pocSummary=typeof globalThis.__tilefinchXHRDiagnostics;"
        "globalThis.__xhrDiagnosticsHook="
        "globalThis.__tilefinchXHRDiagnostics;"
        "globalThis.__tilefinchXHRDiagnostics=()=>{"
        "globalThis.__xhrDiagnosticsHijacked=true}";
    CHECK(script_runtime_evaluate_diagnostic(
        runtime, xhr_diagnostics_hook_probe,
        "<xhr-diagnostics-hook-probe>", &result));
    bool hook_was_hidden = strcmp(result.summary, "undefined") == 0;
    CHECK(script_runtime_xhr_diagnostics(runtime, true, &responses));
    CHECK(responses.count == 0 && responses.overwritten == 0);
    static const char xhr_diagnostics_direct_call_probe[] =
        "if(typeof globalThis.__xhrDiagnosticsHook==='function')"
        "globalThis.__xhrDiagnosticsHook(null);"
        "globalThis.pocSummary='attempted'";
    CHECK(script_runtime_evaluate_diagnostic(
        runtime, xhr_diagnostics_direct_call_probe,
        "<xhr-diagnostics-direct-call-probe>", &result));
    static const char xhr_history_probe[] =
        "(()=>{const url=URL.createObjectURL(new Blob(['mock-secret']));"
        "for(let i=0;i<40;i++){const x=new XMLHttpRequest;"
        "x.open('GET',url,false);x.onload=()=>{void x.response;void x.responseText};"
        "x.send()}URL.revokeObjectURL(url)})()";
    CHECK(script_runtime_evaluate_diagnostic(runtime, xhr_history_probe,
                                            "<xhr-history-probe>", &result));
    CHECK(script_runtime_xhr_diagnostics(runtime, false, &responses));
    CHECK(responses.count == 32 && responses.overwritten == 8);
    CHECK(hook_was_hidden);
    CHECK(script_runtime_evaluate_diagnostic(runtime,
        "globalThis.pocSummary=String(globalThis.__xhrDiagnosticsHijacked)",
        "<xhr-diagnostics-hook-observe>", &result));
    CHECK(strcmp(result.summary, "undefined") == 0);
    for (size_t i = 0; i < responses.count; i++) {
        const uint32_t *r = responses.rows[i];
        CHECK(r[0] == i + 9 && r[1] == 200 && r[2] == 11 && r[3] == 11);
        CHECK(r[4] == 5 && r[5] == 1 && r[6] == 1);
        /* A synchronous request reports its end only. */
        CHECK(r[7] == 1 && r[8] == 0 && r[9] == 1);
    }

    script_runtime_destroy(runtime);
    document_destroy(&document);
    CHECK(budget->current == baseline);
    return true;
}

/* The fetch natives borrow an ArrayBuffer body without copying it, and the
   header, mode and referrer coercions after that read can run author code.
   A content-type toString() that moves the body's storage elsewhere
   (transfer() keeps it live in a new buffer) must make the request refuse,
   never send whatever the stale pointer now reaches. /method echoes the
   POST body, so a stale send shows up as body=XXXX. */
static bool test_javascript_detached_request_body(Budget *budget,
                                                  unsigned port)
{
    size_t baseline = budget->current;
    static const char html[] =
        "<!doctype html><title>Detached body</title><body></body>";
    PocDocument document = {0};
    ScriptResult result = {0};
    char document_url[256];
    snprintf(document_url, sizeof(document_url),
             "http://127.0.0.1:%u/page", port);
    CHECK(document_parse(&document, budget, html, sizeof(html) - 1, 17));
    ScriptRuntime *runtime = script_runtime_create(
        &document, budget, 4u * MIB, 5000, document_url, &result);
    CHECK(runtime != NULL && result.success);
    static const char probe[] =
        "(()=>{const run=(native,label)=>{"
        "const body=new Uint8Array([65,66,67,68]).buffer;let moved=null;"
        "const type={toString(){moved=body.transfer();"
        "new Uint8Array(moved).set([88,88,88,88]);return 'text/plain'}};"
        "let outcome;try{const raw=native('POST','/method',body,type,'',"
        "'cors','same-origin');outcome=raw&&raw.bodyBytes?'sent:'"
        "+new TextDecoder().decode(raw.bodyBytes).split(';').pop()"
        ":'returned:'+raw}catch(error){outcome=error instanceof TypeError"
        "&&/detached/.test(error.message)?'refused':'threw:'+error}"
        "return moved===null?label+':no-coercion'"
        ":outcome==='refused'?'':label+':'+outcome};"
        "const fails=[run(__tilefinchFetchSync,'sync'),"
        "run(__tilefinchFetchAsync,'async')].filter(Boolean);"
        "globalThis.pocSummary=fails.length===0?'detached-body-ok'"
        ":'detached-body-failed:'+fails.join(',');})()";
    bool evaluated = script_runtime_evaluate_diagnostic(
        runtime, probe, "<detached-body-probe>", &result);
    if (!evaluated || strcmp(result.summary, "detached-body-ok") != 0)
        fprintf(stderr, "detached-body summary=\"%s\" error=\"%s\"\n",
                result.summary, result.error);
    CHECK(evaluated && strcmp(result.summary, "detached-body-ok") == 0);
    script_runtime_destroy(runtime);
    document_destroy(&document);
    CHECK(budget->current == baseline);
    return true;
}

/* navigator.sendBeacon() must deliver its body: the size check used to
   consume the Request's body, so the fetch() that followed rejected and no
   beacon ever reached the network while sendBeacon() still returned true. */
static bool test_send_beacon_delivery(Budget *budget, unsigned port)
{
    size_t baseline = budget->current;
    static const char html[] =
        "<!doctype html><title>Beacon</title><body></body>";
    PocDocument document = {0};
    ScriptResult result = {0};
    char document_url[256];
    snprintf(document_url, sizeof(document_url),
             "http://127.0.0.1:%u/page", port);
    CHECK(document_parse(&document, budget, html, sizeof(html) - 1, 17));
    ScriptRuntime *runtime = script_runtime_create(
        &document, budget, 4u * MIB, 5000, document_url, &result);
    CHECK(runtime != NULL && result.success);
    static const char send_probe[] =
        "(()=>{const form=new FormData();form.append('field','form-value');"
        "const sent=[navigator.sendBeacon('/beacon-sink?kind=string',"
        "'string-body'),navigator.sendBeacon('/beacon-sink?kind=blob',"
        "new Blob(['blob-body'],{type:'application/x-beacon'})),"
        "navigator.sendBeacon('/beacon-sink?kind=form',form),"
        "navigator.sendBeacon('/beacon-sink?kind=params',"
        "new URLSearchParams('a=1&b=2')),"
        "navigator.sendBeacon('/beacon-sink?kind=empty'),"
        "!navigator.sendBeacon('/beacon-sink?kind=large',"
        "'x'.repeat(65537))];"
        "globalThis.pocSummary=sent.every(Boolean)?'beacons-queued'"
        ":'beacons-refused:'+sent.join(',');})()";
    bool sent = script_runtime_evaluate_diagnostic(
        runtime, send_probe, "<beacon-send>", &result)
        && strcmp(result.summary, "beacons-queued") == 0
        && pump_script_network(runtime, &result);
    static const char log_probe[] =
        "(()=>{globalThis.pocSummary='pending';fetch('/beacon-log')"
        ".then(r=>r.text()).then(text=>{const lines=text.split('\\n<beacon>\\n'),"
        "has=(prefix,body)=>lines.some(line=>line.startsWith(prefix)"
        "&&line.includes(body)),checks=["
        "has('kind=string|text/plain;charset=UTF-8|','string-body'),"
        "has('kind=blob|application/x-beacon|','blob-body'),"
        "has('kind=form|multipart/form-data; boundary=','form-value'),"
        "has('kind=params|application/x-www-form-urlencoded;charset=UTF-8|',"
        "'a=1&b=2'),lines.some(line=>line.startsWith('kind=empty|')),"
        "!lines.some(line=>line.startsWith('kind=large|'))];"
        "globalThis.pocSummary=checks.every(Boolean)?'beacons-delivered'"
        ":'beacons-missing:'+checks.join(',')+':'+JSON.stringify(text);})"
        ".catch(error=>globalThis.pocSummary='beacon-log-error:'+error);})()";
    bool delivered = sent
        && script_runtime_evaluate_diagnostic(
            runtime, log_probe, "<beacon-log>", &result)
        && pump_script_network(runtime, &result)
        && strcmp(result.summary, "beacons-delivered") == 0;
    if (!delivered)
        fprintf(stderr, "beacon delivery sent=%d summary=\"%s\" error=\"%s\"\n",
                sent, result.summary, result.error);
    script_runtime_destroy(runtime);
    document_destroy(&document);
    CHECK(delivered && budget->current == baseline);
    return true;
}

static bool browser_engine_promoted_shell_is_live(BrowserEngine *engine)
{
    NavigationSession *navigation = browser_engine_navigation(engine);
    BrowserController *controller = browser_engine_controller(engine);
    TileCache *render = browser_engine_render_shell(engine);
    if (navigation == NULL || controller == NULL || render == NULL
        || !navigation->page.loaded
        || controller->navigation != navigation
        || render->source_layout != &navigation->page.layout) return false;
    if (render->owns_visual_layout) {
        if (render->layout != &render->visual_layout) return false;
    } else if (render->layout != render->source_layout) {
        return false;
    }
    return browser_engine_render_frame(engine, NULL);
}

static bool test_browser_engine_url_replay_promotion(
    Budget *suite_budget, unsigned port, const char *trace_directory)
{
    if (suite_budget == NULL || suite_budget->current != 0
        || !budget_uninstall_lexbor(suite_budget)) return false;
    static const char incumbent[] =
        "<!doctype html><meta name=viewport content='width=device-width'>"
        "<title>Replay incumbent</title><body><a href='#old'>old</a>";
    BrowserConfig config;
    browser_config_init(&config, NULL);
    config.memory_limit = 16u * MIB;
    config.session_cache_limit = 256u * 1024u;
    config.maximum_document_bytes = 64u * 1024u;
    config.tile_capacity = 2;
    char error[256] = {0}, url[256];
    snprintf(url, sizeof(url), "http://127.0.0.1:%u/nav-final", port);

    BrowserEngine *engine = browser_engine_create(
        &config, error, sizeof(error));
    bool captured = engine != NULL
        && browser_engine_commit_html(
               engine, "http://127.0.0.1/incumbent", incumbent,
               sizeof(incumbent) - 1, true)
        && fetch_trace_capture_begin(trace_directory, error, sizeof(error))
        && browser_engine_load_url(engine, url, true);
    fetch_trace_end();
    captured = captured
        && strcmp(browser_engine_navigation(engine)->page.document.title,
                  "Redirected") == 0
        && browser_engine_navigation(engine)->loads_committed == 2
        && browser_engine_promoted_shell_is_live(engine)
        && browser_engine_shutdown(engine);
    browser_engine_destroy(engine);
    if (!captured) {
        (void) budget_install_lexbor(suite_budget);
        return false;
    }

    engine = browser_engine_create(&config, error, sizeof(error));
    bool replayed = engine != NULL
        && browser_engine_commit_html(
               engine, "http://127.0.0.1/incumbent", incumbent,
               sizeof(incumbent) - 1, true)
        && fetch_trace_replay_begin(trace_directory, error, sizeof(error))
        && browser_engine_load_url(engine, url, true);
    fetch_trace_end();
    replayed = replayed
        && strcmp(browser_engine_navigation(engine)->page.document.title,
                  "Redirected") == 0
        && browser_engine_navigation(engine)->loads_committed == 2
        && browser_engine_navigation(engine)->performance
               .slices[NAVIGATION_SLICE_PARSER].slices != 0
        && browser_engine_navigation(engine)->performance
               .slices[NAVIGATION_SLICE_LAYOUT].slices != 0
        && browser_engine_promoted_shell_is_live(engine)
        && browser_engine_shutdown(engine);
    browser_engine_destroy(engine);
    return budget_install_lexbor(suite_budget) && replayed;
}

static bool test_javascript_credentials(Budget *budget, unsigned port)
{
    size_t baseline = budget->current;
    static const char html[] =
        "<!doctype html><title>Credentials</title><body></body>";
    PocDocument document = {0};
    BrowserSession session;
    ScriptResult result = {0};
    char document_url[256], cross_url[256], cookie_url[256];
    snprintf(document_url, sizeof(document_url),
             "http://localhost:%u/page", port);
    snprintf(cross_url, sizeof(cross_url),
             "http://127.0.0.1:%u/script-start", port);
    snprintf(cookie_url, sizeof(cookie_url),
             "http://127.0.0.1:%u/", port);
    CHECK(document_parse(&document, budget, html, sizeof(html) - 1, 17));
    CHECK(browser_session_init(&session, budget, 64u * 1024u));
    CHECK(browser_session_cookie_set_http(
              &session, document_url, "local=allowed; Path=/")
          && browser_session_cookie_set_http(
              &session, cookie_url, "cross=secret; Path=/"));
    ScriptRuntime *runtime = script_runtime_create_with_session(
        &document, budget, 4u * MIB, 5000, document_url, &session, &result);
    CHECK(runtime != NULL && result.success);

    static const char omit_source[] =
        "globalThis.pocSummary='pending';"
        "fetch('/same',{credentials:'omit'}).then(response=>response.text())"
        ".then(text=>globalThis.pocSummary=text)"
        ".catch(error=>globalThis.pocSummary='error:'+error)";
    CHECK(script_runtime_evaluate_diagnostic(
              runtime, omit_source, "<credentials-omit>", &result)
          && pump_script_network(runtime, &result)
          && strstr(result.summary, "cookie=<none>") != NULL
          && strstr(result.summary, "origin=<none>") != NULL
          && strstr(result.summary, "fetch-dest=empty") != NULL
          && strstr(result.summary, "fetch-mode=cors") != NULL
          && strstr(result.summary, "fetch-site=same-origin") != NULL);
    char cookies[512];
    CHECK(browser_session_cookie_header(
              &session, document_url, cookies, sizeof(cookies))
          && strcmp(cookies, "local=allowed") == 0);

    char cross_source[768];
    int written = snprintf(
        cross_source, sizeof(cross_source),
        "globalThis.pocSummary='pending';"
        "(()=>{const script=document.createElement('script');"
        "script.src='%s';script.addEventListener('error',()=>{"
        "globalThis.pocSummary='script-error'});"
        "document.head.appendChild(script)})()", cross_url);
    CHECK(written > 0 && (size_t) written < sizeof(cross_source));
    CHECK(script_runtime_evaluate_diagnostic(
              runtime, cross_source, "<credentials-cross-script>", &result)
          && pump_script_network(runtime, &result)
          && strstr(result.summary, "cookie=<none>") != NULL
          && strstr(result.summary, "origin=<none>") != NULL
          && strstr(result.summary, "fetch-dest=script") != NULL
          && strstr(result.summary, "fetch-mode=no-cors") != NULL
          && strstr(result.summary, "fetch-site=cross-site") != NULL
          && browser_session_cookie_header(
                 &session, cookie_url, cookies, sizeof(cookies))
          /* Classic no-CORS scripts use include credentials. SameSite=Lax
             withholds the seeded cookie, and the default third-party policy
             also ignores ordinary redirect/final response cookies. */
          && strstr(cookies, "cross=secret") != NULL
          && strstr(cookies, "script_hop=seen") == NULL
          && strstr(cookies, "script_final=seen") == NULL);

    static const char same_origin_source[] =
        "globalThis.pocSummary='pending';"
        "fetch('/same',{credentials:'same-origin'})"
        ".then(response=>response.text())"
        ".then(text=>globalThis.pocSummary=text)"
        ".catch(error=>globalThis.pocSummary='error:'+error)";
    CHECK(script_runtime_evaluate_diagnostic(
              runtime, same_origin_source, "<credentials-same-origin>",
              &result)
          && pump_script_network(runtime, &result)
          && strstr(result.summary, "local=allowed") != NULL
          && strstr(result.summary, "hop=seen") != NULL
          && strstr(result.summary, "origin=<none>") != NULL
          && strstr(result.summary, "fetch-dest=empty") != NULL
          && strstr(result.summary, "fetch-mode=cors") != NULL
          && strstr(result.summary, "fetch-site=same-origin") != NULL
          && browser_session_cookie_header(
                 &session, document_url, cookies, sizeof(cookies))
          && strstr(cookies, "local=allowed") != NULL
          && strstr(cookies, "hop=seen") != NULL
          && strstr(cookies, "final_cookie=seen") != NULL);

    static const char post_source[] =
        "(()=>{const xhr=new XMLHttpRequest;"
        "xhr.open('POST','/method',false);xhr.send('payload');"
        "globalThis.pocSummary=xhr.responseText})()";
    char expected_origin[256];
    snprintf(expected_origin, sizeof(expected_origin),
             "origin=http://localhost:%u", port);
    bool post_evaluated = script_runtime_evaluate_diagnostic(
        runtime, post_source, "<xhr-origin>", &result);
    bool post_valid = post_evaluated
        && strstr(result.summary, "method=POST") != NULL
        && strstr(result.summary, "body=payload") != NULL
        && strstr(result.summary, expected_origin) != NULL
        && strstr(result.summary, "fetch-dest=empty") != NULL
        && strstr(result.summary, "fetch-mode=cors") != NULL
        && strstr(result.summary, "fetch-site=same-origin") != NULL;
    if (!post_valid) {
        fprintf(stderr,
                "xhr-origin evaluated=%d summary=\"%s\" error=\"%s\"\n",
                post_evaluated, result.summary, result.error);
    }
    CHECK(post_valid);

    /* XHR send() ignores its body for GET and HEAD: a page that passes ""
       (or any value) to every send() must still get its GET, with no
       Content-Type added. */
    static const char get_body_source[] =
        "globalThis.pocSummary='pending';"
        "(()=>{const sync=new XMLHttpRequest;"
        "sync.open('GET','/method?sync',false);sync.send('ignored');"
        "const xhr=new XMLHttpRequest;xhr.open('GET','/method?async');"
        "xhr.onload=()=>{globalThis.pocSummary='sync='+sync.status+':'"
        "+sync.responseText+'|async='+xhr.status+':'+xhr.responseText};"
        "xhr.onerror=()=>{globalThis.pocSummary='sync='+sync.status"
        "+'|async=error'};xhr.send('')})()";
    bool get_body_evaluated = script_runtime_evaluate_diagnostic(
        runtime, get_body_source, "<xhr-get-body>", &result)
        && pump_script_network(runtime, &result);
    bool get_body_valid = get_body_evaluated
        && strstr(result.summary, "sync=200:method=GET;") != NULL
        && strstr(result.summary, "async=200:method=GET;") != NULL
        && strstr(result.summary, "content-type=text") == NULL
        && strstr(result.summary, "query=sync;") != NULL
        && strstr(result.summary, "query=async;") != NULL;
    if (!get_body_valid) {
        fprintf(stderr,
                "xhr-get-body evaluated=%d summary=\"%s\" error=\"%s\"\n",
                get_body_evaluated, result.summary, result.error);
    }
    CHECK(get_body_valid);

    script_runtime_destroy(runtime);
    char redirect_document_url[256];
    snprintf(redirect_document_url, sizeof(redirect_document_url),
             "http://127.0.0.1:%u/page", port);
    result = (ScriptResult) {0};
    runtime = script_runtime_create_with_session(
        &document, budget, 4u * MIB, 5000, redirect_document_url,
        &session, &result);
    static const char cross_redirect_source[] =
        "globalThis.pocSummary='pending';"
        "fetch('/cross',{credentials:'include'})"
        ".then(response=>response.text())"
        ".then(text=>globalThis.pocSummary='exposed:'+text)"
        ".catch(error=>globalThis.pocSummary='blocked:'+error)";
    CHECK(runtime != NULL && result.success
          && script_runtime_evaluate_diagnostic(
                 runtime, cross_redirect_source,
                 "<cross-origin-redirect>", &result)
          && pump_script_network(runtime, &result)
          && strstr(result.summary, "blocked:TypeError: Failed to fetch")
                 != NULL);
    script_runtime_destroy(runtime);
    browser_session_destroy(&session);
    document_destroy(&document);
    CHECK(budget->current == baseline);
    return true;
}

static bool test_javascript_cors(Budget *budget, unsigned document_port,
                                 unsigned target_port)
{
    size_t baseline = budget->current;
    static const char html[] =
        "<!doctype html><title>CORS</title><body></body>";
    PocDocument document = {0};
    BrowserSession session;
    ScriptResult result = {0};
    char document_url[256], cookie_url[256], target[256], source[4096];
    snprintf(document_url, sizeof(document_url),
             "http://localhost:%u/page", document_port);
    snprintf(cookie_url, sizeof(cookie_url),
             "http://127.0.0.1:%u/", target_port);
    FetchRequestValidationError validation = FETCH_REQUEST_VALIDATION_OK;
    FetchRequest forged_preflight = {
        .method = "GET",
        .extra_headers = "Access-Control-Request-Method: PUT"
    };
    CHECK(!fetch_request_validate(&forged_preflight, &validation)
          && validation == FETCH_REQUEST_VALIDATION_EXTRA_HEADERS);
    forged_preflight = (FetchRequest) {
        .method = "GET", .origin = "http://localhost.invalid",
        .extra_headers = "Access-Control-Request-Method: PUT",
        .cors_preflight = true,
        .credentials = FETCH_CREDENTIALS_SAME_ORIGIN,
        .credential_origin = "http://localhost.invalid",
        .enforce_cors = true, .redirect_same_origin_only = true
    };
    CHECK(!fetch_request_validate(&forged_preflight, &validation)
          && validation == FETCH_REQUEST_VALIDATION_EXTRA_HEADERS);
    CHECK(document_parse(&document, budget, html, sizeof(html) - 1, 17));
    CHECK(browser_session_init(&session, budget, 64u * 1024u)
          && browser_session_cookie_set_http(
                 &session, cookie_url, "cross=secret; Path=/"));
    ScriptRuntime *runtime = script_runtime_create_with_session(
        &document, budget, 4u * MIB, 5000, document_url, &session, &result);
    CHECK(runtime != NULL && result.success);

    snprintf(target, sizeof(target),
             "http://127.0.0.1:%u/cors-simple", target_port);
    int written = snprintf(
        source, sizeof(source),
        "globalThis.pocSummary='pending';fetch('%s',{credentials:'same-origin'})"
        ".then(async response=>{const text=await response.text();"
        "return 'simple:'+text+'|visible='"
        "+response.headers.get('x-cors-visible')+'|secret='"
        "+response.headers.get('x-cors-secret')+'|acao='"
        "+response.headers.get('access-control-allow-origin')})"
        ".then(value=>globalThis.pocSummary=value)"
        ".catch(error=>globalThis.pocSummary='blocked:'+error)", target);
    CHECK(written > 0 && (size_t) written < sizeof(source)
          && script_runtime_evaluate_diagnostic(
                 runtime, source, "<cors-simple>", &result)
          && pump_script_network(runtime, &result)
          && strstr(result.summary, "simple:cors-method=GET") != NULL
          && strstr(result.summary, "cookie=<none>") != NULL
          && strstr(result.summary, "|visible=visible") != NULL
          && strstr(result.summary, "|secret=null") != NULL
          && strstr(result.summary, "|acao=null") != NULL);
    char cookies[512];
    CHECK(browser_session_cookie_header(
              &session, cookie_url, cookies, sizeof(cookies))
          && strcmp(cookies, "cross=secret") == 0);

    snprintf(target, sizeof(target),
             "http://127.0.0.1:%u/cors-simple", target_port);
    written = snprintf(
        source, sizeof(source),
        "globalThis.pocSummary='pending';Promise.all(["
        "fetch('%s?cache=no-store',{cache:'no-store'}).then(r=>r.text()),"
        "fetch('%s?cache=no-cache',{cache:'no-cache'}).then(r=>r.text()),"
        "fetch('%s?cache=reload',{cache:'reload'}).then(r=>r.text())"
        "]).then(v=>globalThis.pocSummary='cache:'+v.join('|'))"
        ".catch(error=>globalThis.pocSummary='blocked:'+error)",
        target, target, target);
    CHECK(written > 0 && (size_t) written < sizeof(source)
          && script_runtime_evaluate_diagnostic(
                 runtime, source, "<cors-cache-mode>", &result)
          && pump_script_network(runtime, &result)
          && strstr(result.summary, "cache:cors-method=GET") != NULL
          && strstr(result.summary,
                    "cache-control=no-cache;pragma=no-cache") != NULL
          && strstr(result.summary,
                    "cache-control=max-age=0;pragma=<none>") != NULL);

    written = snprintf(
        source, sizeof(source),
        "globalThis.pocSummary='pending';"
        "fetch('%s?cache=author',{cache:'no-store',"
        "headers:{'Cache-Control':'no-cache'}})"
        ".then(()=>globalThis.pocSummary='unexpected')"
        ".catch(error=>globalThis.pocSummary='blocked:'+error)", target);
    CHECK(written > 0 && (size_t) written < sizeof(source)
          && script_runtime_evaluate_diagnostic(
                 runtime, source, "<cors-author-cache-header>", &result)
          && pump_script_network(runtime, &result)
          && strstr(result.summary, "blocked:TypeError:") != NULL
          && strstr(result.summary, "unexpected") == NULL);

    written = snprintf(
        source, sizeof(source),
        "globalThis.pocSummary='pending';"
        "fetch('%s?wildcard=1',{credentials:'omit'})"
        ".then(response=>response.text())"
        ".then(text=>globalThis.pocSummary='wildcard:'+text)"
        ".catch(error=>globalThis.pocSummary='blocked:'+error)", target);
    CHECK(written > 0 && (size_t) written < sizeof(source)
          && script_runtime_evaluate_diagnostic(
                 runtime, source, "<cors-wildcard>", &result)
          && pump_script_network(runtime, &result)
          && strstr(result.summary, "wildcard:cors-method=GET") != NULL
          && strstr(result.summary, "cookie=<none>") != NULL);

    written = snprintf(
        source, sizeof(source),
        "globalThis.pocSummary='pending';"
        "fetch('%s?credentials=1',{credentials:'include'})"
        ".then(response=>response.text())"
        ".then(text=>globalThis.pocSummary='credentialed:'+text)"
        ".catch(error=>globalThis.pocSummary='blocked:'+error)", target);
    bool credentialed = written > 0 && (size_t) written < sizeof(source)
        && script_runtime_evaluate_diagnostic(
               runtime, source, "<cors-credentials>", &result)
        && pump_script_network(runtime, &result);
    bool read_cross_cookies = browser_session_cookie_header(
        &session, cookie_url, cookies, sizeof(cookies));
    CHECK(credentialed
          && strstr(result.summary, "credentialed:cors-method=GET") != NULL
          /* SameSite still applies to credentials:include.  The fixture's
             default-Lax cookie is correctly withheld on this cross-site
             subresource request, while an accepted response cookie commits. */
          && strstr(result.summary, "cookie=<none>") != NULL
          && read_cross_cookies
          && strstr(cookies, "cors_response=seen") == NULL);

    /* The response becomes eligible only after an explicit bounded grant for
       the top-level site. The request cookie remains withheld by SameSite. */
    CHECK(browser_session_set_third_party_cookie_site_allowed(
              &session, document_url, true));
    written = snprintf(
        source, sizeof(source),
        "globalThis.pocSummary='pending';"
        "fetch('%s?credentials=1',{credentials:'include'})"
        ".then(response=>response.text())"
        ".then(text=>globalThis.pocSummary='credentialed-grant:'+text)"
        ".catch(error=>globalThis.pocSummary='blocked:'+error)", target);
    CHECK(written > 0 && (size_t) written < sizeof(source)
          && script_runtime_evaluate_diagnostic(
                 runtime, source, "<cors-credentials-granted>", &result)
          && pump_script_network(runtime, &result)
          && strstr(result.summary,
                    "credentialed-grant:cors-method=GET") != NULL
          && strstr(result.summary, "cookie=<none>") != NULL
          && browser_session_cookie_header(
                 &session, cookie_url, cookies, sizeof(cookies))
          && strstr(cookies, "cors_response=seen") != NULL);

    written = snprintf(
        source, sizeof(source),
        "globalThis.pocSummary='pending';"
        "fetch('%s?wildcard=1&credentials=1',{credentials:'include'})"
        ".then(response=>response.text())"
        ".then(text=>globalThis.pocSummary='exposed:'+text)"
        ".catch(error=>globalThis.pocSummary='blocked:'+error)", target);
    CHECK(written > 0 && (size_t) written < sizeof(source)
          && script_runtime_evaluate_diagnostic(
                 runtime, source, "<cors-credential-wildcard>", &result)
          && pump_script_network(runtime, &result)
          && strstr(result.summary, "blocked:TypeError:") != NULL
          && strstr(result.summary, "exposed:") == NULL);

    written = snprintf(
        source, sizeof(source),
        "globalThis.pocSummary='pending';fetch('%s?duplicate=1')"
        ".then(response=>response.text())"
        ".then(text=>globalThis.pocSummary='exposed:'+text)"
        ".catch(error=>globalThis.pocSummary='blocked:'+error)", target);
    CHECK(written > 0 && (size_t) written < sizeof(source)
          && script_runtime_evaluate_diagnostic(
                 runtime, source, "<cors-duplicate-origin>", &result)
          && pump_script_network(runtime, &result)
          && strstr(result.summary, "blocked:TypeError:") != NULL
          && strstr(result.summary, "exposed:") == NULL);

    snprintf(target, sizeof(target),
             "http://127.0.0.1:%u/cors-denied", target_port);
    written = snprintf(
        source, sizeof(source),
        "globalThis.pocSummary='pending';fetch('%s')"
        ".then(response=>response.text())"
        ".then(text=>globalThis.pocSummary='exposed:'+text)"
        ".catch(error=>globalThis.pocSummary='blocked:'+error)", target);
    CHECK(written > 0 && (size_t) written < sizeof(source)
          && script_runtime_evaluate_diagnostic(
                 runtime, source, "<cors-denied>", &result)
          && pump_script_network(runtime, &result)
          && strstr(result.summary, "blocked:TypeError:") != NULL
          && strstr(result.summary, "cors-body-must-not-be-exposed") == NULL);

    snprintf(target, sizeof(target),
             "http://127.0.0.1:%u/cors-simple", target_port);
    written = snprintf(
        source, sizeof(source),
        "globalThis.pocSummary='pending';"
        "fetch('%s',{mode:'same-origin'})"
        ".then(()=>globalThis.pocSummary='exposed')"
        ".catch(error=>globalThis.pocSummary='blocked:'+error)", target);
    CHECK(written > 0 && (size_t) written < sizeof(source)
          && script_runtime_evaluate_diagnostic(
                 runtime, source, "<cors-same-origin-mode>", &result)
          && pump_script_network(runtime, &result)
          && strstr(result.summary, "blocked:") != NULL);

    snprintf(target, sizeof(target),
             "http://127.0.0.1:%u/cors-preflight", target_port);
    written = snprintf(
        source, sizeof(source),
        "globalThis.pocSummary='pending';fetch('%s',{method:'PUT',"
        "headers:{'Content-Type':'application/json','X-Test':'yes'},"
        "body:'{\\\"ok\\\":1}'})"
        ".then(response=>response.text())"
        ".then(text=>globalThis.pocSummary='preflight:'+text)"
        ".catch(error=>globalThis.pocSummary='blocked:'+error)", target);
    bool preflight_evaluated = written > 0 && (size_t) written < sizeof(source)
        && script_runtime_evaluate_diagnostic(
               runtime, source, "<cors-preflight>", &result)
        && pump_script_network(runtime, &result);
    if (!preflight_evaluated
        || strstr(result.summary, "preflight:cors-method=PUT") == NULL
        || strstr(result.summary, "x-test=yes") == NULL
        || strstr(result.summary, "body={\"ok\":1}") == NULL) {
        fprintf(stderr, "cors preflight summary=\"%s\" error=\"%s\"\n",
                result.summary, result.error);
    }
    CHECK(preflight_evaluated
          && strstr(result.summary, "preflight:cors-method=PUT") != NULL
          && strstr(result.summary, "x-test=yes") != NULL
          && strstr(result.summary, "body={\"ok\":1}") != NULL);

    snprintf(target, sizeof(target),
             "http://127.0.0.1:%u/cors-preflight-denied", target_port);
    written = snprintf(
        source, sizeof(source),
        "globalThis.pocSummary='pending';fetch('%s',{method:'PUT',"
        "headers:{'Content-Type':'application/json','X-Test':'yes'},"
        "body:'denied'})"
        ".then(response=>response.text())"
        ".then(text=>globalThis.pocSummary='exposed:'+text)"
        ".catch(error=>globalThis.pocSummary='blocked:'+error)", target);
    CHECK(written > 0 && (size_t) written < sizeof(source)
          && script_runtime_evaluate_diagnostic(
                 runtime, source, "<cors-preflight-denied>", &result)
          && pump_script_network(runtime, &result)
          && strstr(result.summary, "blocked:TypeError: Failed to fetch")
                 != NULL
          && strstr(result.summary, "exposed:") == NULL);

    snprintf(target, sizeof(target),
             "http://127.0.0.1:%u/cors-cross-redirect", target_port);
    written = snprintf(
        source, sizeof(source),
        "globalThis.pocSummary='pending';fetch('%s')"
        ".then(response=>response.text())"
        ".then(text=>globalThis.pocSummary='exposed:'+text)"
        ".catch(error=>globalThis.pocSummary='blocked:'+error)", target);
    bool redirect_blocked = written > 0
        && (size_t) written < sizeof(source)
        && script_runtime_evaluate_diagnostic(
               runtime, source, "<cors-cross-redirect>", &result)
        && pump_script_network(runtime, &result);
    CHECK(redirect_blocked
          && strstr(result.summary, "blocked:TypeError:") != NULL
          && strstr(result.summary, "exposed:") == NULL);

    snprintf(target, sizeof(target),
             "http://127.0.0.1:%u/cors-simple", target_port);
    written = snprintf(
        source, sizeof(source),
        "(()=>{const xhr=new XMLHttpRequest;xhr.open('GET','%s',false);"
        "xhr.send();globalThis.pocSummary='xhr:'+xhr.status+':'"
        "+xhr.responseText+':visible='"
        "+xhr.getResponseHeader('x-cors-visible')+':secret='"
        "+xhr.getResponseHeader('x-cors-secret')})()", target);
    CHECK(written > 0 && (size_t) written < sizeof(source)
          && script_runtime_evaluate_diagnostic(
                 runtime, source, "<cors-sync-xhr>", &result)
          && strstr(result.summary, "xhr:200:cors-method=GET") != NULL
          && strstr(result.summary, ":visible=visible:secret=null") != NULL);

    script_runtime_destroy(runtime);
    browser_session_destroy(&session);
    document_destroy(&document);
    CHECK(budget->current == baseline);
    return true;
}

/* The slow preflight endpoint sleeps SLOW_PREFLIGHT_SECONDS (1.5 s, in
   run_fetch_redirect_test.py) before answering. */
#define CORS_SLOW_CALL_LIMIT_US UINT64_C(750000)

static size_t cors_fetch_cooperations;
static bool cors_cancel_fetch;

static bool cors_count_cooperate(void *context, const char *phase,
                                 size_t completed_work_units)
{
    (void) context;
    (void) completed_work_units;
    if (phase == NULL || strcmp(phase, "fetch") != 0) return true;
    cors_fetch_cooperations++;
    return !cors_cancel_fetch;
}

/* Evaluates source and pumps until no task is left, timing every call. */
static bool cors_run_timed(ScriptRuntime *runtime, const char *source,
                           const char *name, ScriptResult *result,
                           uint64_t *longest_us)
{
    *longest_us = 0;
    uint64_t started = tilefinch_platform_monotonic_time_us();
    bool ok = script_runtime_evaluate_diagnostic(
        runtime, source, name, result);
    uint64_t now = tilefinch_platform_monotonic_time_us();
    *longest_us = now - started;
    while (ok && result->pending_tasks != 0
           && now - started < UINT64_C(15000000)) {
        uint64_t before = now;
        ok = script_runtime_advance(runtime, 4, 4, result);
        now = tilefinch_platform_monotonic_time_us();
        if (now - before > *longest_us) *longest_us = now - before;
    }
    return ok && result->pending_tasks == 0;
}

/* NET-2: a preflight is a scheduled request, never a transfer inside the
   script call, and a sync XHR waits for its requests cooperatively. */
static bool test_javascript_cors_preflight_scheduling(
    Budget *budget, unsigned document_port, unsigned target_port)
{
    size_t baseline = budget->current;
    static const char html[] =
        "<!doctype html><title>CORS preflight</title><body></body>";
    PocDocument document = {0};
    BrowserSession session;
    ScriptResult result = {0};
    char document_url[256], source[4096];
    snprintf(document_url, sizeof(document_url),
             "http://localhost:%u/page", document_port);
    CHECK(document_parse(&document, budget, html, sizeof(html) - 1, 17));
    CHECK(browser_session_init(&session, budget, 64u * 1024u));
    ScriptRuntime *runtime = script_runtime_create_with_session(
        &document, budget, 4u * MIB, 5000, document_url, &session, &result);
    CHECK(runtime != NULL && result.success);

    /* An async fetch keeps the page running while its preflight waits on
       the slow server: no call blocks for the OPTIONS round trip. */
    uint64_t longest_us = 0;
    int written = snprintf(
        source, sizeof(source),
        "globalThis.pocSummary='pending';"
        "fetch('http://127.0.0.1:%u/cors-preflight-slow?case=async',"
        "{method:'PUT',headers:{'Content-Type':'application/json',"
        "'X-Test':'yes'},body:'async'})"
        ".then(response=>response.text())"
        ".then(text=>globalThis.pocSummary='preflight:'+text)"
        ".catch(error=>globalThis.pocSummary='blocked:'+error)",
        target_port);
    bool async_ok = written > 0 && (size_t) written < sizeof(source)
        && cors_run_timed(runtime, source, "<cors-preflight-slow>", &result,
                          &longest_us);
    if (!async_ok || longest_us >= CORS_SLOW_CALL_LIMIT_US
        || strstr(result.summary, "preflight:cors-method=PUT") == NULL) {
        fprintf(stderr, "slow async preflight longest=%llu us summary=\"%s\"\n",
                (unsigned long long) longest_us, result.summary);
    }
    CHECK(async_ok && longest_us < CORS_SLOW_CALL_LIMIT_US
          && strstr(result.summary, "preflight:cors-method=PUT") != NULL
          && strstr(result.summary, "body=async;options=1") != NULL);

    /* Access-Control-Max-Age: the second request reuses the first grant. */
    written = snprintf(
        source, sizeof(source),
        "globalThis.pocSummary='pending';"
        "const cachedUrl='http://127.0.0.1:%u/cors-preflight-cached';"
        "const cachedInit=body=>({method:'PUT',headers:{"
        "'Content-Type':'application/json','X-Test':'yes'},body});"
        "fetch(cachedUrl,cachedInit('one')).then(r=>r.text())"
        ".then(one=>fetch(cachedUrl,cachedInit('two')).then(r=>r.text())"
        ".then(two=>globalThis.pocSummary='cached:'+one+'|'+two))"
        ".catch(error=>globalThis.pocSummary='blocked:'+error)",
        target_port);
    bool cached_ok = written > 0 && (size_t) written < sizeof(source)
        && cors_run_timed(runtime, source, "<cors-preflight-cached>",
                          &result, &longest_us);
    if (!cached_ok || strstr(result.summary, "body=two;options=1") == NULL) {
        fprintf(stderr, "cached preflight summary=\"%s\"\n", result.summary);
    }
    CHECK(cached_ok && strstr(result.summary, "body=one;options=1") != NULL
          && strstr(result.summary, "body=two;options=1") != NULL);

    /* A sync XHR stays synchronous, but its preflight and request are
       scheduled transfers this thread waits for at cooperation points. */
    TilefinchPlatformServices services = {
        .cooperate = cors_count_cooperate
    };
    tilefinch_platform_set_services(&services);
    cors_fetch_cooperations = 0;
    cors_cancel_fetch = false;
    written = snprintf(
        source, sizeof(source),
        "(()=>{const xhr=new XMLHttpRequest;"
        "xhr.open('PUT','http://127.0.0.1:%u/cors-preflight-slow?case=sync',"
        "false);xhr.setRequestHeader('Content-Type','application/json');"
        "xhr.setRequestHeader('X-Test','yes');"
        "try{xhr.send('sync');globalThis.pocSummary='xhr:'+xhr.status+':'"
        "+xhr.responseText}catch(error){globalThis.pocSummary="
        "'threw:'+error}})()", target_port);
    bool sync_ok = written > 0 && (size_t) written < sizeof(source)
        && script_runtime_evaluate_diagnostic(
               runtime, source, "<cors-preflight-sync>", &result);
    size_t sync_cooperations = cors_fetch_cooperations;
    if (!sync_ok || sync_cooperations == 0
        || strstr(result.summary, "xhr:200:cors-method=PUT") == NULL) {
        fprintf(stderr, "sync preflight cooperations=%zu summary=\"%s\"\n",
                sync_cooperations, result.summary);
    }
    CHECK(sync_ok && sync_cooperations != 0
          && strstr(result.summary, "xhr:200:cors-method=PUT") != NULL
          && strstr(result.summary, "body=sync;options=2") != NULL);

    /* The frontend can cancel that wait: the XHR fails at once instead of
       holding the thread for the slow preflight. */
    cors_fetch_cooperations = 0;
    cors_cancel_fetch = true;
    written = snprintf(
        source, sizeof(source),
        "(()=>{const xhr=new XMLHttpRequest;"
        "xhr.open('PUT','http://127.0.0.1:%u/cors-preflight-slow?case=cancel',"
        "false);xhr.setRequestHeader('Content-Type','application/json');"
        "xhr.setRequestHeader('X-Test','yes');"
        "try{xhr.send('cancel');globalThis.pocSummary='xhr:'+xhr.status+':'"
        "+xhr.responseText}catch(error){globalThis.pocSummary="
        "'threw:'+error}})()", target_port);
    uint64_t cancel_started = tilefinch_platform_monotonic_time_us();
    bool cancel_ok = written > 0 && (size_t) written < sizeof(source)
        && script_runtime_evaluate_diagnostic(
               runtime, source, "<cors-preflight-cancel>", &result);
    uint64_t cancel_us =
        tilefinch_platform_monotonic_time_us() - cancel_started;
    tilefinch_platform_set_services(NULL);
    cors_cancel_fetch = false;
    if (!cancel_ok || cancel_us >= CORS_SLOW_CALL_LIMIT_US
        || strstr(result.summary, "xhr:200") != NULL) {
        fprintf(stderr, "cancelled sync preflight %llu us summary=\"%s\"\n",
                (unsigned long long) cancel_us, result.summary);
    }
    CHECK(cancel_ok && cancel_us < CORS_SLOW_CALL_LIMIT_US
          && strstr(result.summary, "xhr:200") == NULL);

    /* NW-05: a request waiting for its slow preflight does not hold up
       the realm's other requests; a same-origin fetch queued behind it
       finishes long before the preflight is answered. */
    written = snprintf(
        source, sizeof(source),
        "globalThis.pocSummary='pending';const holOrder=[];"
        "const holCross=fetch('http://127.0.0.1:%u/cors-preflight-slow"
        "?case=hol',{method:'PUT',headers:{'Content-Type':"
        "'application/json','X-Test':'yes'},body:'hol'})"
        ".then(r=>r.text()).then(()=>holOrder.push('cross'));"
        "const holSame=fetch('/final?case=hol').then(r=>r.text())"
        ".then(()=>{holOrder.push('same');"
        "if(holOrder.length===1)globalThis.pocSummary='same-done';});"
        "Promise.all([holCross,holSame]).then(()=>globalThis.pocSummary="
        "'hol:'+holOrder.join()).catch(error=>globalThis.pocSummary="
        "'hol-error:'+error)", target_port);
    uint64_t hol_started = tilefinch_platform_monotonic_time_us();
    uint64_t hol_same_us = 0;
    bool hol_ok = written > 0 && (size_t) written < sizeof(source)
        && script_runtime_evaluate_diagnostic(
               runtime, source, "<cors-preflight-hol>", &result);
    while (hol_ok && strncmp(result.summary, "hol", 3) != 0
           && tilefinch_platform_monotonic_time_us() - hol_started
                  < UINT64_C(15000000)) {
        hol_ok = script_runtime_advance(runtime, 4, 4, &result);
        if (hol_same_us == 0 && strcmp(result.summary, "same-done") == 0)
            hol_same_us = tilefinch_platform_monotonic_time_us()
                - hol_started;
    }
    if (!hol_ok || hol_same_us == 0 || hol_same_us >= CORS_SLOW_CALL_LIMIT_US
        || strcmp(result.summary, "hol:same,cross") != 0) {
        fprintf(stderr, "preflight head of line same=%llu us summary=\"%s\"\n",
                (unsigned long long) hol_same_us, result.summary);
    }
    CHECK(hol_ok && hol_same_us != 0 && hol_same_us < CORS_SLOW_CALL_LIMIT_US
          && strcmp(result.summary, "hol:same,cross") == 0);

    /* A preflight whose request is aborted is still decided when it
       completes, which releases its scheduler entry (and the page domain's
       transfer slot it holds until taken) though the page makes no further
       request. This one is refused (X-Other is not allowed), which the
       realm counts as a network failure when it decides it. */
    written = snprintf(
        source, sizeof(source),
        "globalThis.pocSummary='pending';const abortPreflight="
        "new AbortController;fetch('http://127.0.0.1:%u/cors-preflight-slow"
        "?case=abort',{method:'PUT',headers:{'Content-Type':"
        "'application/json','X-Other':'yes'},body:'abort',"
        "signal:abortPreflight.signal}).catch(()=>{});"
        "abortPreflight.abort();globalThis.pocSummary='aborted'",
        target_port);
    bool abort_ok = written > 0 && (size_t) written < sizeof(source)
        && script_runtime_evaluate_diagnostic(
               runtime, source, "<cors-preflight-abort>", &result)
        && strcmp(result.summary, "aborted") == 0;
    size_t failures_before = result.network_failures;
    uint64_t abort_started = tilefinch_platform_monotonic_time_us();
    while (abort_ok && result.network_failures == failures_before
           && tilefinch_platform_monotonic_time_us() - abort_started
                  < UINT64_C(4000000))
        abort_ok = script_runtime_advance(runtime, 4, 4, &result);
    if (!abort_ok || result.network_failures != failures_before + 1u)
        fprintf(stderr, "aborted preflight ok=%d failures=%zu->%zu\n",
                abort_ok, failures_before, result.network_failures);
    CHECK(abort_ok && result.network_failures == failures_before + 1u);

    script_runtime_destroy(runtime);
    browser_session_destroy(&session);
    document_destroy(&document);
    CHECK(budget->current == baseline);
    return true;
}

static bool sync_xhr_run(ScriptRuntime *runtime, unsigned port,
                         const char *label, ScriptResult *result,
                         uint64_t *elapsed_us)
{
    char source[1024];
    int written = snprintf(
        source, sizeof(source),
        "(()=>{const xhr=new XMLHttpRequest;"
        "xhr.open('GET','http://localhost:%u/final?case=%s',false);"
        "try{xhr.send();globalThis.pocSummary='xhr:'+xhr.status}"
        "catch(error){globalThis.pocSummary='threw:'+error.name}})()",
        port, label);
    uint64_t started = tilefinch_platform_monotonic_time_us();
    bool ok = written > 0 && (size_t) written < sizeof(source)
        && script_runtime_evaluate_diagnostic(
               runtime, source, "<sync-xhr>", result);
    *elapsed_us = tilefinch_platform_monotonic_time_us() - started;
    return ok;
}

/* NW-04: while the page's network is held for the native player, a sync
   XHR fails at once. It used to run as a direct transfer on the calling
   thread (on the PSP, DNS, TCP and TLS on the browser thread during
   playback), past the hold. */
static bool test_javascript_sync_xhr_respects_page_hold(
    Budget *budget, unsigned document_port)
{
    size_t baseline = budget->current;
    static const char html[] =
        "<!doctype html><title>sync XHR</title><body></body>";
    PocDocument document = {0};
    BrowserSession session;
    ScriptResult result = {0};
    char document_url[256];
    snprintf(document_url, sizeof(document_url),
             "http://localhost:%u/page", document_port);
    CHECK(document_parse(&document, budget, html, sizeof(html) - 1, 17));
    CHECK(browser_session_init(&session, budget, 64u * 1024u));
    FetchSchedulerDomain *domain = fetch_scheduler_domain_create(budget, 4);
    CHECK(domain != NULL);
    ViewportContext viewport;
    CHECK(viewport_context_init(&viewport, 480, 272, 480, 272));
    ScriptRuntimeOptions options = {
        .session = &session, .viewport = viewport,
        .fetch_scheduler_domain = domain
    };
    ScriptRuntime *runtime = script_runtime_create_configured(
        &document, budget, 4u * MIB, 5000, document_url, &options, &result);
    CHECK(runtime != NULL && result.success);
    uint64_t elapsed_us = 0;

    bool plain_ok = sync_xhr_run(runtime, document_port, "plain", &result,
                                 &elapsed_us);
    if (!plain_ok || strcmp(result.summary, "xhr:200") != 0)
        fprintf(stderr, "plain sync XHR summary=\"%s\"\n", result.summary);
    CHECK(plain_ok && strcmp(result.summary, "xhr:200") == 0);

    /* A failed sync XHR throws NetworkError. */
    size_t failures = result.network_failures;
    fetch_scheduler_domain_set_held(domain, true);
    bool held_ok = sync_xhr_run(runtime, document_port, "held", &result,
                                &elapsed_us);
    fetch_scheduler_domain_set_held(domain, false);
    if (!held_ok || strcmp(result.summary, "threw:NetworkError") != 0)
        fprintf(stderr, "held sync XHR %llu us summary=\"%s\"\n",
                (unsigned long long) elapsed_us, result.summary);
    CHECK(held_ok && strcmp(result.summary, "threw:NetworkError") == 0
          && result.network_failures == failures + 1u
          && elapsed_us < UINT64_C(1000000));

    /* Released: it runs again. */
    bool released_ok = sync_xhr_run(runtime, document_port, "released",
                                    &result, &elapsed_us);
    CHECK(released_ok && strcmp(result.summary, "xhr:200") == 0);

    script_runtime_destroy(runtime);
    fetch_scheduler_domain_release(domain);
    browser_session_destroy(&session);
    document_destroy(&document);
    CHECK(budget->current == baseline);
    return true;
}

static size_t sync_wait_cooperations;

static bool sync_wait_count_cooperate(void *context, const char *phase,
                                      size_t completed_work_units)
{
    (void) context;
    (void) completed_work_units;
    if (phase != NULL && strcmp(phase, "fetch") == 0)
        sync_wait_cooperations++;
    return true;
}

/* Runs one sync XHR with fetch cooperations counted. */
static bool sync_xhr_run_counted(ScriptRuntime *runtime, unsigned port,
                                 const char *label, ScriptResult *result,
                                 uint64_t *elapsed_us, size_t *cooperations)
{
    TilefinchPlatformServices services = {
        .cooperate = sync_wait_count_cooperate
    };
    tilefinch_platform_set_services(&services);
    sync_wait_cooperations = 0;
    bool ok = sync_xhr_run(runtime, port, label, result, elapsed_us);
    *cooperations = sync_wait_cooperations;
    tilefinch_platform_set_services(NULL);
    return ok;
}

/* Pumps until every listed request is complete. */
static bool sync_wait_pump_complete(FetchScheduler *scheduler,
                                    const uint64_t *ids, size_t count)
{
    for (size_t turn = 0; turn < 4000u; turn++) {
        size_t complete = 0;
        for (size_t i = 0; i < count; i++)
            if (fetch_scheduler_request_complete(scheduler, ids[i]))
                complete++;
        if (complete == count) return true;
        (void) fetch_scheduler_pump(scheduler, 1, 5);
    }
    return false;
}

static void sync_wait_take_all(FetchScheduler *scheduler,
                               const uint64_t *ids, size_t count)
{
    for (size_t i = 0; i < count; i++) {
        if (ids[i] == 0) continue;
        (void) fetch_scheduler_cancel(scheduler, ids[i], "test cleanup");
        bool success = false;
        FetchResult taken = {0};
        if (fetch_scheduler_take(scheduler, ids[i], &success, &taken))
            fetch_result_destroy(&taken);
    }
}

/* NW-04 questions 1 and 2: a sync XHR's wait for room in the realm
   scheduler does not spin. When only an owner's take could make room (here
   both of the page domain's slots hold finished, untaken responses) it
   does not wait: it runs on the slot reserved past the domain's cap, on
   the scheduler (which pumps and cooperates; the browser-thread transfer
   it used to fall back to cooperates with nothing). It used to pump and
   cooperate for the whole 2 s bound first, millions of turns with nothing
   to wait for. When the byte pool is the blocker (a response that stays in
   flight 3 s holds nearly all of it) the wait pumps at a bounded rate and
   fails at 2 s instead of running the transfer on this thread. */
static bool test_javascript_sync_xhr_blocked_wait(
    Budget *budget, unsigned document_port)
{
    size_t baseline = budget->current;
    static const char html[] =
        "<!doctype html><title>sync XHR wait</title><body></body>";
    PocDocument document = {0};
    BrowserSession session;
    ScriptResult result = {0};
    char document_url[256], url[256];
    snprintf(document_url, sizeof(document_url),
             "http://localhost:%u/page", document_port);
    CHECK(document_parse(&document, budget, html, sizeof(html) - 1, 17));
    CHECK(browser_session_init(&session, budget, 64u * 1024u));
    FetchSchedulerDomain *domain = fetch_scheduler_domain_create(budget, 2);
    CHECK(domain != NULL);
    ViewportContext viewport;
    CHECK(viewport_context_init(&viewport, 480, 272, 480, 272));
    ScriptRuntimeOptions options = {
        .session = &session, .viewport = viewport,
        .fetch_scheduler_domain = domain
    };
    ScriptRuntime *runtime = script_runtime_create_configured(
        &document, budget, 4u * MIB, 5000, document_url, &options, &result);
    CHECK(runtime != NULL && result.success);
    FetchScheduler *scheduler = script_runtime_fetch_scheduler(runtime);
    CHECK(scheduler != NULL);
    uint64_t elapsed_us = 0;
    size_t cooperations = 0;

    /* Slots: two finished responses nobody takes fill the domain. */
    uint64_t finished[2] = {0, 0};
    for (size_t i = 0; i < 2; i++) {
        snprintf(url, sizeof(url),
                 "http://localhost:%u/final?case=slot-%zu",
                 document_port, i);
        finished[i] = fetch_scheduler_enqueue(
            scheduler, url, NULL, 64u * 1024u, 5000);
        CHECK(finished[i] != 0);
    }
    CHECK(sync_wait_pump_complete(scheduler, finished, 2));
    CHECK(fetch_scheduler_enqueue_would_block(scheduler, 64u * 1024u));
    bool slots_ok = sync_xhr_run_counted(
        runtime, document_port, "slots", &result, &elapsed_us,
        &cooperations);
    fprintf(stderr,
            "sync XHR behind full slots: %llu us, %zu fetch cooperations, "
            "summary=\"%s\"\n",
            (unsigned long long) elapsed_us, cooperations, result.summary);
    CHECK(slots_ok && strcmp(result.summary, "xhr:200") == 0
          && elapsed_us < UINT64_C(1000000) && cooperations > 0u
          && cooperations < 2000u);
    sync_wait_take_all(scheduler, finished, 2);

    /* Byte pool: one held response reserves all but 1 KiB of it. */
    size_t reserved = 0, maximum = 0;
    fetch_scheduler_reservation_state(scheduler, &reserved, &maximum,
                                      NULL, NULL);
    CHECK(reserved == 0 && maximum > 2048u);
    snprintf(url, sizeof(url), "http://localhost:%u/hold", document_port);
    uint64_t held = fetch_scheduler_enqueue(
        scheduler, url, NULL, maximum - 1024u, 10000);
    size_t failures = result.network_failures;
    CHECK(held != 0);
    CHECK(fetch_scheduler_enqueue_would_block(scheduler, 64u * 1024u));
    bool pool_ok = sync_xhr_run_counted(
        runtime, document_port, "pool", &result, &elapsed_us,
        &cooperations);
    fprintf(stderr,
            "sync XHR behind a full byte pool: %llu us, %zu fetch "
            "cooperations, summary=\"%s\"\n",
            (unsigned long long) elapsed_us, cooperations, result.summary);
    CHECK(pool_ok && strcmp(result.summary, "threw:NetworkError") == 0
          && result.network_failures == failures + 1u
          && elapsed_us >= UINT64_C(1900000)
          && elapsed_us < UINT64_C(2900000) && cooperations < 2000u);
    sync_wait_take_all(scheduler, &held, 1);

    script_runtime_destroy(runtime);
    fetch_scheduler_domain_release(domain);
    browser_session_destroy(&session);
    document_destroy(&document);
    CHECK(budget->current == baseline);
    return true;
}

typedef struct {
    size_t header_calls;
    size_t body_bytes;
} CorsChainProbe;

static bool cors_chain_headers(void *opaque, const FetchResult *metadata)
{
    CorsChainProbe *probe = opaque;
    probe->header_calls++;
    return metadata->status_code == 200;
}

static bool cors_chain_body(void *opaque, const unsigned char *data,
                            size_t length)
{
    (void) data;
    CorsChainProbe *probe = opaque;
    probe->body_bytes += length;
    return true;
}

static FetchRequest cors_chain_request(char origin[128], char initiator[256],
                                       unsigned port)
{
    snprintf(origin, 128, "http://127.0.0.1:%u", port);
    snprintf(initiator, 256,
             "http://127.0.0.1:%u/page", port);
    return (FetchRequest) {
        .method = "GET", .cookie = "cors_secret=must-not-return",
        .origin = origin, .allow_http_errors = true,
        .credentials = FETCH_CREDENTIALS_SAME_ORIGIN,
        .credential_origin = origin, .initiator_url = initiator,
        .enforce_cors = true, .redirect_same_origin_only = false
    };
}

static bool run_cors_chain_case(Budget *budget, const char *url,
                                unsigned initiator_port, bool allowed)
{
    size_t baseline = budget->current;
    char origin[128], initiator[256];
    FetchRequest request = cors_chain_request(
        origin, initiator, initiator_port);
    FetchResult result = {.budget = budget};
    bool sync_success = fetch_redirect(budget, url, &request, &result);
    CHECK(sync_success == allowed && result.redirect_origin_tainted);
    if (allowed) {
        CHECK(result.data != NULL
              && strstr(result.data, "cors-chain-final") != NULL
              && strstr(result.data, "origin=null") != NULL
              && strstr(result.data, "cookie=<none>") != NULL);
    } else {
        CHECK(result.data == NULL
              && strstr(result.error, "CORS response denied") != NULL);
    }
    fetch_result_destroy(&result);

    FetchScheduler *scheduler = fetch_scheduler_create(
        budget, 1, 64u * 1024u);
    CHECK(scheduler != NULL);
    CorsChainProbe probe = {0};
    FetchStreamOptions stream = {
        .on_headers = cors_chain_headers,
        .on_body = cors_chain_body,
        .opaque = &probe
    };
    uint64_t id = fetch_scheduler_enqueue_stream(
        scheduler, url, &request, 64u * 1024u, 5000, &stream);
    bool scheduled_success = false, taken = false;
    FetchStreamMetrics metrics = {0};
    result = (FetchResult) {.budget = budget};
    for (size_t pump = 0; id != 0 && pump < 2000 && !taken; pump++) {
        (void) fetch_scheduler_pump(scheduler, 1, 4);
        taken = fetch_scheduler_take_stream(
            scheduler, id, &scheduled_success, &metrics, &result);
    }
    CHECK(id != 0 && taken && scheduled_success == allowed
          && result.redirect_origin_tainted);
    if (allowed) {
        CHECK(probe.header_calls == 1 && probe.body_bytes != 0
              && metrics.headers_delivered);
    } else {
        CHECK(probe.header_calls == 0 && probe.body_bytes == 0
              && !metrics.headers_delivered
              && strstr(result.error, "CORS response denied") != NULL);
    }
    fetch_result_destroy(&result);
    fetch_scheduler_destroy(scheduler);
    return budget->current == baseline;
}

static bool run_cors_cache_304_case(Budget *budget, const char *url,
                                    unsigned initiator_port,
                                    bool cached_validated, bool allowed)
{
    size_t baseline = budget->current;
    char origin[128], initiator[256];
    FetchRequest request = cors_chain_request(
        origin, initiator, initiator_port);
    request.credentials = FETCH_CREDENTIALS_INCLUDE;
    request.if_none_match = "\"cors-cache\"";
    request.cors_cached_response_validated = cached_validated;

    FetchResult result = {.budget = budget};
    bool success = fetch_redirect(budget, url, &request, &result);
    CHECK(success == allowed && !result.redirect_origin_tainted
          && (!allowed || result.status_code == 304));
    if (!allowed) {
        CHECK(result.data == NULL
              && strstr(result.error, "CORS response denied") != NULL);
    }
    fetch_result_destroy(&result);

    FetchScheduler *scheduler = fetch_scheduler_create(
        budget, 1, 64u * 1024u);
    CHECK(scheduler != NULL);
    result = (FetchResult) {.budget = budget};
    success = fetch_scheduler_request(
        scheduler, url, &request, 64u * 1024u, 5000, &result);
    CHECK(success == allowed && !result.redirect_origin_tainted
          && (!allowed || result.status_code == 304));
    if (!allowed) {
        CHECK(result.data == NULL
              && strstr(result.error, "CORS response denied") != NULL);
    }
    fetch_result_destroy(&result);
    fetch_scheduler_destroy(scheduler);
    return budget->current == baseline;
}

static bool test_scheduled_redirect_taint_on_terminal_failure(
    Budget *budget, unsigned port)
{
    size_t baseline = budget->current;
    char url[512], origin[128], initiator[256];
    snprintf(url, sizeof(url),
             "http://127.0.0.1:%u/cors-chain-cross-unreachable", port);
    FetchRequest request = cors_chain_request(origin, initiator, port);
    FetchScheduler *scheduler = fetch_scheduler_create(
        budget, 1, 64u * 1024u);
    CHECK(scheduler != NULL);
    FetchResult result = {.budget = budget};
    bool success = fetch_scheduler_request(
        scheduler, url, &request, 64u * 1024u, 2000, &result);
    CHECK(!success && result.redirect_origin_tainted
          && strstr(result.error, "CORS response denied") == NULL);
    fetch_result_destroy(&result);
    fetch_scheduler_destroy(scheduler);
    return budget->current == baseline;
}

static bool test_redirect_cors_final_response_boundary(
    Budget *budget, unsigned port, unsigned cross_port)
{
    char url[512];
    snprintf(url, sizeof(url),
             "http://127.0.0.1:%u/cors-chain-same-cross?allow=1", port);
    CHECK(run_cors_chain_case(budget, url, port, true));
    snprintf(url, sizeof(url),
             "http://127.0.0.1:%u/cors-chain-same-cross?allow=0", port);
    CHECK(run_cors_chain_case(budget, url, port, false));

    snprintf(url, sizeof(url),
             "http://127.0.0.1:%u/cors-chain-cross-same"
             "?allow_redirect=1&allow_final=1", cross_port);
    CHECK(run_cors_chain_case(budget, url, port, true));
    snprintf(url, sizeof(url),
             "http://127.0.0.1:%u/cors-chain-cross-same"
             "?allow_redirect=1&allow_final=0", cross_port);
    CHECK(run_cors_chain_case(budget, url, port, false));

    snprintf(url, sizeof(url),
             "http://127.0.0.1:%u/cors-chain-same-cross-same"
             "?allow_middle=1&allow_final=1", port);
    CHECK(run_cors_chain_case(budget, url, port, true));
    snprintf(url, sizeof(url),
             "http://127.0.0.1:%u/cors-chain-same-cross-same"
             "?allow_middle=1&allow_final=0", port);
    CHECK(run_cors_chain_case(budget, url, port, false));
    /* The tainted intermediate redirect is itself a CORS response and must
       fail before the final same-origin hop is attempted. */
    snprintf(url, sizeof(url),
             "http://127.0.0.1:%u/cors-chain-same-cross-same"
             "?allow_middle=0&allow_final=1", port);
    CHECK(run_cors_chain_case(budget, url, port, false));

    snprintf(url, sizeof(url),
             "http://127.0.0.1:%u/cors-cache-304", cross_port);
    CHECK(run_cors_cache_304_case(budget, url, port, false, false));
    CHECK(run_cors_cache_304_case(budget, url, port, true, true));
    snprintf(url, sizeof(url),
             "http://127.0.0.1:%u/cors-cache-304?acao=bad", cross_port);
    CHECK(run_cors_cache_304_case(budget, url, port, true, false));
    snprintf(url, sizeof(url),
             "http://127.0.0.1:%u/cors-cache-304?acao=origin", cross_port);
    CHECK(run_cors_cache_304_case(budget, url, port, true, true));
    snprintf(url, sizeof(url),
             "http://127.0.0.1:%u/cors-cache-304"
             "?acao=origin&acac=false", cross_port);
    CHECK(run_cors_cache_304_case(budget, url, port, true, false));
    snprintf(url, sizeof(url),
             "http://127.0.0.1:%u/cors-cache-304"
             "?acao=origin&acac=true", cross_port);
    CHECK(run_cors_cache_304_case(budget, url, port, true, true));
    CHECK(test_scheduled_redirect_taint_on_terminal_failure(budget, port));
    return true;
}

static bool test_redirect_cors_trace_taint(
    Budget *budget, unsigned port, const char *trace_directory)
{
    size_t baseline = budget->current;
    char url[512], origin[128], initiator[256], error[256] = {0};
    snprintf(url, sizeof(url),
             "http://127.0.0.1:%u/cors-chain-same-cross-same"
             "?allow_middle=1&allow_final=1", port);
    FetchRequest request = cors_chain_request(origin, initiator, port);
    request.if_none_match = "\"trace-cors\"";
    FetchResult result = {.budget = budget};
    CHECK(fetch_trace_capture_begin(trace_directory, error, sizeof(error))
          && fetch_redirect(budget, url, &request, &result)
          && result.redirect_origin_tainted
          && strstr(result.data, "origin=null") != NULL);
    fetch_result_destroy(&result);
    fetch_trace_end();

    result = (FetchResult) {.budget = budget};
    CHECK(fetch_trace_replay_begin(trace_directory, error, sizeof(error))
          && fetch_redirect(budget, url, &request, &result)
          && result.redirect_origin_tainted
          && strstr(result.data, "origin=null") != NULL);
    fetch_result_destroy(&result);
    fetch_trace_end();

    FetchRequest mismatch = request;
    mismatch.enforce_cors = false;
    result = (FetchResult) {.budget = budget};
    CHECK(fetch_trace_replay_begin(trace_directory, error, sizeof(error))
          && !fetch_redirect(budget, url, &mismatch, &result)
          && strstr(result.error, "does not match") != NULL);
    fetch_result_destroy(&result);
    fetch_trace_end();

    mismatch = request;
    mismatch.redirect_same_origin_only = true;
    result = (FetchResult) {.budget = budget};
    CHECK(fetch_trace_replay_begin(trace_directory, error, sizeof(error))
          && !fetch_redirect(budget, url, &mismatch, &result)
          && strstr(result.error, "does not match") != NULL);
    fetch_result_destroy(&result);
    fetch_trace_end();

    mismatch = request;
    mismatch.cors_cached_response_validated = true;
    result = (FetchResult) {.budget = budget};
    CHECK(fetch_trace_replay_begin(trace_directory, error, sizeof(error))
          && !fetch_redirect(budget, url, &mismatch, &result)
          && strstr(result.error, "does not match") != NULL);
    fetch_result_destroy(&result);
    fetch_trace_end();

    char meta_path[4096];
    int meta_written = snprintf(
        meta_path, sizeof(meta_path), "%s/0000.meta", trace_directory);
    CHECK(meta_written > 0 && (size_t) meta_written < sizeof(meta_path));

    /* Retained records which predate explicit redirect taint cannot safely be
       replayed for CORS-mode requests: a same-origin final URL does not prove
       that the redirect chain stayed same-origin. */
    CHECK(trace_rewrite_record_version(
              trace_directory, 0, "13", "7")
          && replace_trace_byte(
              meta_path, "redirect-origin-tainted", 'x')
          && trace_replay_rejects(
              budget, trace_directory, url, &request)
          && replace_trace_byte(
              meta_path, "xedirect-origin-tainted", 'r')
          && trace_rewrite_record_version(
              trace_directory, 0, "7", "13"));

    /* Corpus startup now validates the complete finalized record inventory,
       including every body, before serving requests.  With that stronger
       preflight satisfied, a metadata-denied CORS response must still reject
       before exposing any body bytes to the caller. */
    static const char allow_null[] = "access-control-allow-origin: null";
    static const char deny_null[] = "access-control-allow-origin: nulx";
    static const char typed_allow_null[] =
        "response-security-allow-origin=null";
    static const char typed_deny_null[] =
        "response-security-allow-origin=nulx";
    const size_t allow_last = sizeof(allow_null) - 2;
    bool header_denied = replace_trace_byte_at_offset(
        meta_path, allow_null, allow_last, 'x')
        && replace_trace_byte_at_offset(
            meta_path, typed_allow_null,
            sizeof(typed_allow_null) - 2, 'x');
    result = (FetchResult) {.budget = budget};
    bool denied_before_body = header_denied
        && fetch_trace_replay_begin(trace_directory, error, sizeof(error))
        && !fetch_redirect(budget, url, &request, &result)
        && result.data == NULL
        && strstr(result.error, "CORS response denied") != NULL;
    fetch_trace_end();
    fetch_result_destroy(&result);
    bool header_restored = header_denied
        && replace_trace_byte_at_offset(
            meta_path, deny_null, allow_last, 'l')
        && replace_trace_byte_at_offset(
            meta_path, typed_deny_null,
            sizeof(typed_deny_null) - 2, 'l');
    CHECK(denied_before_body && header_restored);
    return budget->current == baseline;
}

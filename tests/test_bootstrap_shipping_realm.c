/* A realm booted from the shipping copy of the bootstrap.

   The shipping PSP build embeds the bootstrap without its test-probe
   regions (src/bootstrap/README.md), and every other test boots a host
   realm from the authored program. A region that declares a name the rest
   of its module still uses therefore breaks only the binary people
   install. The generator refuses the declarations it can see
   (check_region_bindings); this test is the backstop for the rest: it
   boots realms from the shipping copy (ScriptRuntimeOptions.
   shipping_bootstrap_copy, src/js_bootstrap_shipping_twin.c) and runs a
   page that loads and uses every module with a region (canvas, cssom, dom,
   hardening, indexeddb, motion, opfs, scheduler, webgl, worker, compat and
   platform), then compares it with the full copy's realms.

   Every realm publishes __tilefinchWebGLDiagnostics, which the game
   profile documents. Without the test probes it holds only the shader
   refusal and warning counts, read-only and live; only a test-probe realm
   gets the other counters and the draw-phase profiler switch. */
#include "script_test_support.h"

#include "tilefinch/resources.h"

#include <stdint.h>

#define MIB (1024u * 1024u)

/* The page. Synchronous uses throw at once; asynchronous ones are tracked
   by name until they settle. */
static const char page_source[] =
    "(()=>{const errors=[],pending=new Set(),touched=[];"
    "globalThis.__realm={errors,pending,touched};"
    "const step=(name,fn)=>{try{fn();touched.push(name)}"
    "catch(e){errors.push(name+': '+e)}};"
    "const later=(name,value)=>{pending.add(name);"
    "Promise.resolve(value).then(()=>{pending.delete(name);touched.push(name)},"
    "e=>{pending.delete(name);errors.push(name+': '+e)})};"
    /* dom.js: dataset, wrappers, inline style hints. */
    "step('dom',()=>{const d=document.createElement('div');d.id='box';"
    "d.dataset.fooBar='1';"
    "if(d.getAttribute('data-foo-bar')!=='1'"
    "||Object.keys(d.dataset).join()!=='fooBar')throw Error('dataset');"
    "d.setAttribute('style','transition:opacity 10ms;opacity:1');"
    "document.body.appendChild(d);d.textContent='box';"
    "if(document.querySelectorAll('#box').length!==1)throw Error('qsa');"
    "if(d.cloneNode(true).dataset.fooBar!=='1')throw Error('clone')});"
    /* cssom.js: sheets, rules, keyframes, computed style, transitions. */
    "step('cssom',()=>{const s=document.createElement('style');"
    "s.textContent='#box{color:red;transition:color 10ms}"
    "@keyframes k{from{opacity:0}to{opacity:1}}';document.head.appendChild(s);"
    "const sheet=document.styleSheets[document.styleSheets.length-1];"
    "sheet.insertRule('.a{margin:1px}',0);"
    "if(!(sheet.cssRules.length>=3))throw Error('rules '+sheet.cssRules.length);"
    "const box=document.getElementById('box');getComputedStyle(box).color;"
    "box.style.color='blue';getComputedStyle(box).color});"
    /* canvas.js */
    "step('canvas',()=>{const c=document.createElement('canvas');"
    "c.width=8;c.height=8;const g=c.getContext('2d');g.fillStyle='#f00';"
    "g.fillRect(0,0,4,4);g.strokeRect(1,1,2,2);g.drawImage(c,0,0);"
    "if(g.getImageData(0,0,1,1).data.length!==4)throw Error('readback');"
    "g.measureText('x');g.save();g.translate(1,1);g.restore()});"
    /* webgl.js: a program and an indexed draw, the profiled path, and a
       program the GE cannot run, which counts a shader refusal. */
    "step('webgl',()=>{const c=document.createElement('canvas');"
    "c.width=4;c.height=4;document.body.appendChild(c);"
    "const gl=c.getContext('webgl');if(!gl)throw Error('no context');"
    "const shader=(kind,source)=>{const v=gl.createShader(kind);"
    "gl.shaderSource(v,source);gl.compileShader(v);return v};"
    "const p=gl.createProgram();"
    "gl.attachShader(p,shader(gl.VERTEX_SHADER,"
    "'attribute vec2 a;void main(){gl_Position=vec4(a,0.,1.);}'));"
    "gl.attachShader(p,shader(gl.FRAGMENT_SHADER,"
    "'uniform vec4 u;void main(){gl_FragColor=u;}'));"
    "gl.linkProgram(p);"
    "if(!gl.getProgramParameter(p,gl.LINK_STATUS))throw Error('link');"
    "gl.useProgram(p);gl.uniform4f(gl.getUniformLocation(p,'u'),1,0,0,1);"
    "const b=gl.createBuffer();gl.bindBuffer(gl.ARRAY_BUFFER,b);"
    "gl.bufferData(gl.ARRAY_BUFFER,new Float32Array([-1,-1,1,-1,0,1]),"
    "gl.STATIC_DRAW);const a=gl.getAttribLocation(p,'a');"
    "gl.vertexAttribPointer(a,2,gl.FLOAT,false,0,0);"
    "gl.enableVertexAttribArray(a);"
    "const e=gl.createBuffer();gl.bindBuffer(gl.ELEMENT_ARRAY_BUFFER,e);"
    "gl.bufferData(gl.ELEMENT_ARRAY_BUFFER,new Uint16Array([0,1,2]),"
    "gl.STATIC_DRAW);gl.clear(gl.COLOR_BUFFER_BIT);"
    "gl.drawElements(gl.TRIANGLES,3,gl.UNSIGNED_SHORT,0);"
    "gl.drawArrays(gl.TRIANGLES,0,3);gl.finish();"
    "const q=gl.createProgram();gl.attachShader(q,shader(gl.VERTEX_SHADER,"
    "'attribute vec2 a;varying vec4 c;void main(){c=vec4(a,0.,1.);"
    "gl_Position=c;}'));gl.attachShader(q,shader(gl.FRAGMENT_SHADER,"
    "'varying vec4 c;void main(){gl_FragColor=gl_FragCoord.x>2.?c:vec4(0.);}'));"
    "gl.linkProgram(q);"
    "if(gl.getProgramParameter(q,gl.LINK_STATUS))throw Error('refusal');"
    "if(gl.getError()!==gl.NO_ERROR)throw Error('gl error')});"
    /* motion.js */
    "step('motion',()=>{const box=document.getElementById('box');"
    "const animation=box.animate([{opacity:0},{opacity:1}],{duration:10});"
    "new AnimationEvent('animationstart');new TransitionEvent('transitionend');"
    "later('animation',animation.finished)});"
    /* scheduler.js */
    "later('timeout',new Promise(r=>setTimeout(r,5)));"
    "later('frame',new Promise(r=>requestAnimationFrame(r)));"
    "later('microtask',new Promise(r=>queueMicrotask(r)));"
    "if(typeof scheduler==='object'&&scheduler.postTask)"
    "later('postTask',scheduler.postTask(()=>{}));"
    /* indexeddb.js */
    "later('indexeddb',new Promise((resolve,reject)=>{"
    "const r=indexedDB.open('shipping-realm',1);"
    "r.onupgradeneeded=()=>r.result.createObjectStore('s');"
    "r.onerror=()=>reject(r.error);r.onsuccess=()=>{const db=r.result;"
    "const t=db.transaction('s','readwrite');t.objectStore('s').put(1,'k');"
    "t.oncomplete=()=>{db.close();resolve()};t.onerror=()=>reject(t.error)}}));"
    /* opfs.js: a writable that grows its buffer. */
    "later('opfs',navigator.storage.getDirectory()"
    ".then(d=>d.getFileHandle('f',{create:true}))"
    ".then(h=>h.createWritable().then(w=>w.write('x'.repeat(5000))"
    ".then(()=>w.close())).then(()=>h.getFile()))"
    ".then(f=>{if(f.size!==5000)throw Error('size '+f.size)}));"
    /* worker.js */
    "later('worker',new Promise((resolve,reject)=>{"
    "const w=new Worker(URL.createObjectURL(new Blob(['postMessage(6*7)'],"
    "{type:'text/javascript'})));"
    "w.onmessage=e=>{w.terminate();"
    "e.data===42?resolve():reject(Error('message '+e.data))};"
    "w.onerror=e=>reject(Error('error '+(e.message||e)))}));"
    /* compat.js: fetch, XMLHttpRequest, Web Crypto. */
    "const json=URL.createObjectURL(new Blob(['{\"a\":1}'],"
    "{type:'application/json'}));"
    "later('fetch',fetch(json).then(r=>r.json())"
    ".then(j=>{if(j.a!==1)throw Error('body')}));"
    "later('xhr',new Promise((resolve,reject)=>{const x=new XMLHttpRequest();"
    "x.open('GET',json);x.onload=()=>x.responseText==='{\"a\":1}'?resolve()"
    ":reject(Error('status '+x.status));x.onerror=()=>reject(Error('error'));"
    "x.send()}));"
    "later('crypto',crypto.subtle.digest('SHA-256',new Uint8Array([1,2,3])));"
    /* platform.js and frames.js */
    "step('platform',()=>{const f=document.createElement('iframe');"
    "document.body.appendChild(f);matchMedia('(min-width:1px)').matches;"
    "void history.length;void navigator.userAgent;void location.href;"
    "if(new URL('https://a.test/?y=1').searchParams.get('y')!=='1')"
    "throw Error('url');new TextEncoder().encode('x')});"
    "globalThis.pocSummary='OK'})()";

static const char pending_source[] =
    "globalThis.pocSummary=__realm.pending.size===0?'OK'"
    ":'pending: '+[...__realm.pending].join()";

/* "OK <diagnostics> <uses>". <diagnostics> is "full" for the test-probe
   object (the profiler switch and the draw counters, which the draws above
   moved), "counts" for exactly the two shader counts as live, getter-only,
   frozen properties that no write, redefinition, deletion or replacement
   changes, and otherwise names what is wrong. */
static const char verdict_source[] =
    "globalThis.pocSummary=(()=>{if(__realm.errors.length)"
    "return __realm.errors.join('; ');"
    "const g=globalThis,d=g.__tilefinchWebGLDiagnostics,bad=[];let shape;"
    "if(d===undefined)shape='absent';"
    "else if('profileDrawPhases' in d)shape=d.drawCalls>0?'full':'full-idle';"
    "else{const names=['shaderRefusals','shaderWarnings'],"
    "keys=()=>Reflect.ownKeys(d).map(String).sort().join(),"
    "r=d.shaderRefusals,w=d.shaderWarnings;"
    "if(keys()!==names.join())bad.push('keys '+keys());"
    "for(const k of names){const p=Object.getOwnPropertyDescriptor(d,k);"
    "if(!p||typeof p.get!=='function'||p.set!==undefined||p.configurable)"
    "bad.push(k+' descriptor')}"
    "if(!Object.isFrozen(d))bad.push('not frozen');"
    "const attempt=(label,fn)=>{try{fn();bad.push(label+' accepted')}catch{}};"
    "attempt('strict write',function(){'use strict';d.shaderRefusals=r+5});"
    "attempt('strict add',function(){'use strict';d.profileDrawPhases=true});"
    "attempt('redefine',()=>Object.defineProperty(d,'shaderWarnings',"
    "{value:w+5}));"
    "attempt('strict delete',function(){'use strict';delete d.shaderRefusals});"
    "attempt('strict replace',function(){'use strict';"
    "g.__tilefinchWebGLDiagnostics={shaderRefusals:r+5}});"
    "d.shaderRefusals=r+5;d.shaderWarnings=w+5;d.drawCalls=1;"
    "delete d.shaderWarnings;g.__tilefinchWebGLDiagnostics=null;"
    "if(g.__tilefinchWebGLDiagnostics!==d)bad.push('global replaced');"
    "if(d.shaderRefusals!==r||d.shaderWarnings!==w)bad.push('count written');"
    "if(keys()!==names.join())bad.push('keys after writes '+keys());"
    "if(!(r>=1))bad.push('refusals '+r);"
    "shape=bad.length?bad.join('/'):'counts'}"
    "return 'OK '+shape+' '+__realm.touched.length})()";

typedef enum {
    REALM_SHIPPING,
    REALM_FULL,
    REALM_FULL_PROBES
} RealmCopy;

static bool run_page(const char *name, RealmCopy copy)
{
    ScriptPageFixture fixture;
    /* A session: OPFS lives in it. */
    if (!script_page_fixture_open(&fixture, "<script></script>", MIB)) {
        fprintf(stderr, "%s: fixture\n", name);
        return false;
    }
    ScriptRuntimeOptions options = fixture.options;
    options.shipping_bootstrap_copy = copy == REALM_SHIPPING;
    options.omit_test_probes = copy != REALM_FULL_PROBES;
    ScriptResult result = {0};
    ScriptRuntime *runtime = script_runtime_create_configured(
        &fixture.document, &fixture.budget, 24u * MIB, 4000,
        "https://shipping-realm.test/", &options, &result);
    bool ok = runtime != NULL && result.success;
    if (!ok) fprintf(stderr, "%s: realm: %s\n", name, result.error);
    ImageResources images = {.budget = &fixture.budget};
    if (ok) script_runtime_set_images(runtime, &images);
    ok = ok && script_runtime_evaluate_diagnostic(runtime, page_source, name,
                                                  &result)
        && result.success && strcmp(result.summary, "OK") == 0;
    if (!ok) fprintf(stderr, "%s: page: summary=%s error=%s\n", name,
                     result.summary, result.error);
    bool settled = false;
    for (unsigned turn = 0; ok && !settled && turn < 400; turn++) {
        ok = script_runtime_advance(runtime, 10, 64, &result)
            && script_runtime_evaluate_diagnostic(runtime, pending_source,
                                                  name, &result)
            && result.success;
        settled = ok && strcmp(result.summary, "OK") == 0;
    }
    if (ok && !settled) {
        fprintf(stderr, "%s: never settled: %s\n", name, result.summary);
        ok = false;
    }
    ok = ok && script_runtime_evaluate_diagnostic(runtime, verdict_source,
                                                  name, &result)
        && result.success;
    /* The 16 uses above (17 with scheduler.postTask), all settled. */
    const char *expected = copy == REALM_FULL_PROBES ? "OK full "
                                                     : "OK counts ";
    if (ok && strncmp(result.summary, expected, strlen(expected)) != 0) {
        fprintf(stderr, "%s: verdict: %s (expected %s...)\n", name,
                result.summary, expected);
        ok = false;
    }
    if (ok && atoi(result.summary + strlen(expected)) < 16) {
        fprintf(stderr, "%s: only %s uses settled\n", name,
                result.summary + strlen(expected));
        ok = false;
    }
    if (ok && (result.uncaught_callback_errors != 0
               || result.bootstrap_lazy_module_failures != 0
               || result.bootstrap_bytecode_restore_failures != 0)) {
        fprintf(stderr, "%s: uncaught=%zu (%s) lazy failures=%zu "
                "restore failures=%zu\n", name,
                result.uncaught_callback_errors,
                result.last_uncaught_callback_error,
                result.bootstrap_lazy_module_failures,
                result.bootstrap_bytecode_restore_failures);
        ok = false;
    }
    size_t twins = runtime != NULL
        ? script_runtime_shipping_bootstrap_modules(runtime) : 0;
    /* Every module the realm evaluated came from the copy asked for. */
    if (ok && (copy == REALM_SHIPPING ? twins < 20 : twins != 0)) {
        fprintf(stderr, "%s: %zu modules from the shipping copy\n", name,
                twins);
        ok = false;
    }
    if (ok)
        printf("%s: lazy loads %zu, shipping-copy modules %zu, %s\n", name,
               result.bootstrap_lazy_module_loads, twins, result.summary);
    if (runtime != NULL) {
        script_runtime_set_images(runtime, NULL);
        script_runtime_destroy(runtime);
    }
    images_destroy(&images);
    bool zero = script_page_fixture_close(&fixture);
    if (!zero) fprintf(stderr, "%s: %zu bytes still lent\n", name,
                       fixture.budget.current);
    printf("%s: %s\n", name, ok && zero ? "PASS" : "FAIL");
    return ok && zero;
}

int main(void)
{
    bool ok = run_page("shipping-copy-realm", REALM_SHIPPING);
    ok &= run_page("full-copy-realm", REALM_FULL);
    ok &= run_page("full-copy-realm-with-probes", REALM_FULL_PROBES);
    return ok ? 0 : 1;
}

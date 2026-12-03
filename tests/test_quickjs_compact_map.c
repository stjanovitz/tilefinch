#include "tilefinch/budget_quickjs.h"
#include "tilefinch/js_runtime.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MIB (1024u * 1024u)

static bool run(JSContext *ctx, const char *script)
{
    JSValue result = JS_Eval(ctx, script, strlen(script), "<compact-map>", 0);
    bool ok = JS_ToBool(ctx, result) == 1;
    if (!ok) {
        JSValue err = JS_IsException(result) ? JS_GetException(ctx) : JS_UNDEFINED;
        const char *text = JS_ToCString(ctx, err);
        fprintf(stderr, "Map/Set check failed: %s\n", text ? text : "unknown");
        JS_FreeCString(ctx, text);
        JS_FreeValue(ctx, err);
    }
    JS_FreeValue(ctx, result);
    return ok;
}

static const char compatibility[] =
    "(()=>{const check=(b,s)=>{if(!b)throw Error(s)};"
    "const m=new Map();for(let i=0;i<128;i++)m.set(i,-i);"
    "const head=m.keys(),middle=m.keys(),tail=m.keys();"
    "for(let i=0;i<50;i++)middle.next();for(let i=0;i<128;i++)tail.next();"
    "for(let i=0;i<128;i++)if(i!==20&&i!==99)m.delete(i);"
    "m.set(130,9);check([...head].join()==='20,99,130','head');"
    "check([...middle].join()==='99,130','middle');"
    "check(tail.next().value===130&&tail.next().done,'tail');"
    "m.set(131,8);check(tail.next().done,'exhausted');"
    "const tiny=new Map([[1,1]]), next=tiny.keys();next.next();"
    "tiny.delete(1);tiny.set(2,2);check(next.next().value===2,'tiny cursor');"
    "check(next.next().done,'tiny exhausted');"
    "for(let i=2;i<50;i++){check(tiny.delete(i),'tiny delete');"
    "tiny.set(i+1,i);check(tiny.get(i+1)===i,'tiny reuse');}"
    "const a=m.entries();a.next();m.clear();m.set(undefined,7);"
    "const e=a.next();check(!e.done&&e.value[0]===undefined&&e.value[1]===7,'clear');"
    "m.set(NaN,1).set(-0,2);check(m.get(NaN)===1&&m.has(+0),'key equality');"
    "const got=m.getOrInsertComputed('key',()=>{m.set('key',8);m.set('after',9);return 4});"
    "check(got===4&&[...m.keys()].slice(-2).join()==='key,after','computed insert');"
    "const q=new Set(Array.from({length:64},(_,i)=>i)), seen=[];"
    "q.forEach((value,key,set)=>{check(value===key&&set===q,'foreach args');"
    "seen.push(key);if(!key){q.clear();q.add(70);q.add(71);}});"
    "check(seen.join()==='0,70,71','foreach mutation');"
    "try{q.forEach(()=>{throw 42});check(false,'foreach return');}catch(e){check(e===42,'throw');}"
    "q.delete(70);q.add(70);const p=new Set([70,72]);"
    "check([...q.union(p)].join()==='71,70,72','union');"
    "check([...q.intersection(p)].join()==='70','intersection');"
    "check([...q.difference(p)].join()==='71','difference');"
    "check([...q.symmetricDifference(p)].join()==='71,72','sym diff');"
    "check(!q.isDisjointFrom(p)&&!q.isSubsetOf(p)&&q.isSupersetOf(new Set([71])),'set tests');"
    "for(let i=0;i<200;i++){const mm=new Map(); mm.set(mm,mm.keys());}return true;})()";

static bool refusal_cases(JSContext *ctx)
{
    /* Some small reallocs fit their existing arena block. Sweep insertions
       and require refusals at both the hash threshold and a separate array
       resize; test old lookups, iteration, and retry after each refusal. */
    bool hash = false, slots = false, ok = run(ctx, "globalThis.m=new Map();true");
    JSValue global = JS_GetGlobalObject(ctx);
    JSValue map = JS_GetPropertyStr(ctx, global, "m");
    JSValue set = JS_GetPropertyStr(ctx, map, "set");
    for (int i = 0; ok && i < 257; i++) {
        JSValueConst args[] = { JS_NewInt32(ctx, i), JS_NewInt32(ctx, i + 10) };
        JS_TestRefuseAllocation(1);
        JSValue result = JS_Call(ctx, set, map, 2, args);
        bool refused = !JS_TestRefusalPending();
        JS_TestRefuseAllocation(0);
        if (JS_IsException(result)) {
            JS_FreeValue(ctx, JS_GetException(ctx));
            char verify[192];
            snprintf(verify, sizeof(verify), "m.size===%d&&[...m].every("
                     "([key,value],index)=>key===index&&value===index+10&&"
                     "m.get(key)===value)", i);
            ok = refused && run(ctx, verify);
            hash |= i == 128;
            slots |= i > 0 && (i & (i - 1)) != 0;
            if (ok)
                result = JS_Call(ctx, set, map, 2, args);
        }
        ok = !JS_IsException(result) && ok;
        JS_FreeValue(ctx, result);
    }
    JS_FreeValue(ctx, set);
    JS_FreeValue(ctx, map);
    JS_FreeValue(ctx, global);
    if (!hash || !slots)
        fprintf(stderr, "Growth refusals observed: hash=%d slots=%d\n", hash, slots);
    return hash && slots && ok && run(ctx, "m.size===257&&m.get(256)===266");
}

static bool measure(bool compact, size_t *retained, size_t *peak)
{
    Budget budget;
    budget_init(&budget, 16u * MIB);
    BudgetQuickJSPool *pool = budget_quickjs_pool_create(&budget);
    JSRuntime *rt = pool ? JS_NewRuntime2(budget_quickjs_pool_allocator(), pool) : NULL;
    JSContext *ctx = rt ? JS_NewContext(rt) : NULL;
    bool ok = ctx != NULL;
    if (ok) {
        JS_SetCompactMapSet(rt, compact);
        ok = run(ctx, compatibility) && (!compact || refusal_cases(ctx));
        if (ok) {
            ok = run(ctx, "delete globalThis.m;true");
            JS_RunGC(rt);
            budget_quickjs_pool_trim(pool, 0);
            size_t before = budget.current;
            budget.peak = before;
            ok = ok && run(ctx, "globalThis.largeMap=new Map();globalThis.largeSet=new Set();"
                  "for(let i=0;i<10000;i++){largeMap.set(i,i+1);largeSet.add(i)}"
                  "largeMap.size===10000&&largeSet.size===10000&&largeMap.get(9999)===10000");
            *peak = budget.peak - before;
            JS_RunGC(rt);
            budget_quickjs_pool_trim(pool, 0);
            *retained = budget.current - before;
            if (compact && ok) {
                /* Exhausted entries are not the only cost: surviving empty
                   collections must not hold a large bucket or slot array. */
                ok = run(ctx, "(()=>{const next=largeMap.keys();next.next();"
                    "for(let i=0;i<10000;i++)largeMap.delete(i);"
                    "largeSet.clear();largeMap.set(7,8);"
                    "const got=next.next();"
                    "return !got.done&&got.value===7&&largeSet.size===0})()");
                JS_RunGC(rt);
                budget_quickjs_pool_trim(pool, 0);
                if (budget.current > before + 16u * 1024u) {
                    fprintf(stderr, "Empty compact collections retain %zu bytes\n",
                            budget.current - before);
                    ok = false;
                }
            }
        }
        JS_FreeContext(ctx);
    }
    if (rt)
        JS_FreeRuntime(rt);
    bool empty = budget_quickjs_pool_destroy(pool) && budget.current == 0;
    if (!empty)
        fprintf(stderr, "Mode %d did not return all budget bytes: %zu\n",
                compact, budget.current);
    return empty && ok;
}

static bool weak_refusal_cases(JSContext *ctx)
{
    bool hash = false, slots = false;
    bool ok = run(ctx, "globalThis.wm=new WeakMap();"
                   "globalThis.roots=Array.from({length:257},()=>({}));true");
    JSValue global = JS_GetGlobalObject(ctx);
    JSValue map = JS_GetPropertyStr(ctx, global, "wm");
    JSValue keys = JS_GetPropertyStr(ctx, global, "roots");
    JSValue set = JS_GetPropertyStr(ctx, map, "set");
    for (int i = 0; ok && i < 257; i++) {
        JSValue key = JS_GetPropertyUint32(ctx, keys, i);
        JSValueConst args[] = { key, JS_NewInt32(ctx, i + 10) };
        JS_TestRefuseAllocation(1);
        JSValue result = JS_Call(ctx, set, map, 2, args);
        bool refused = !JS_TestRefusalPending();
        JS_TestRefuseAllocation(0);
        if (JS_IsException(result)) {
            JS_FreeValue(ctx, JS_GetException(ctx));
            char verify[192];
            snprintf(verify, sizeof(verify), "!wm.has(roots[%d])&&roots"
                     ".slice(0,%d).every((key,index)=>wm.get(key)===index+10)", i, i);
            ok = refused && run(ctx, verify);
            hash |= i == 128;
            slots |= i > 0 && (i & (i - 1)) != 0;
            if (ok)
                result = JS_Call(ctx, set, map, 2, args);
        }
        ok = ok && !JS_IsException(result);
        JS_FreeValue(ctx, result);
        JS_FreeValue(ctx, key);
    }
    JS_FreeValue(ctx, set);
    JS_FreeValue(ctx, keys);
    JS_FreeValue(ctx, map);
    JS_FreeValue(ctx, global);
    if (!hash || !slots)
        fprintf(stderr, "Weak growth refusals observed: hash=%d slots=%d\n", hash, slots);
    return ok && hash && slots && run(ctx,
        "roots.every((key,index)=>wm.get(key)===index+10)");
}

/* Both indexes must advance a single value chain. Several maps share its
   tail key, and all of them also contain an unrelated dead value cycle. */
static bool mixed_weak_chain(JSContext *ctx, JSRuntime *rt)
{
    JS_SetCompactWeakMapSet(rt, 0);
    if (!run(ctx, "globalThis.a=new WeakMap();globalThis.lateA=new WeakMap();true"))
        return false;
    JS_SetCompactWeakMapSet(rt, 1);
    if (!run(ctx, "globalThis.b=new WeakMap();globalThis.extra=[];"
             "globalThis.head=(()=>{let key={i:1024};"
             "globalThis.tailRef=new WeakRef(key);"
             "key.lateA=lateA;delete globalThis.lateA;key.lateB=new WeakMap();"
             "const later={};key.lateA.set(later,{i:1});key.lateB.set(later,{i:2});"
             "key.box={child:{later}};"
             "for(let i=0;i<96;i++){const side=new WeakMap(), dead={};"
             "side.set(key,{i});side.set(dead,{dead});extra.push(side)}"
             "for(let i=1023;i>=0;i--){const next={i};(i%2?a:b).set(next,key);key=next}"
             "return key})();true"))
        return false;
    JS_TestRefuseAllocation(1);
    JS_RunGC(rt);
    bool no_allocation = JS_TestRefusalPending();
    JS_TestRefuseAllocation(0);
    bool kept = run(ctx,
        "(()=>{let k=head;for(let i=0;i<1024;i++){if(k?.i!==i)return false;"
        "k=(i%2?a:b).get(k)}"
        "return k?.i===1024&&extra.every((map,i)=>map.get(k)?.i===i)&&"
        "k.lateA.get(k.box.child.later)?.i===1&&k.lateB.get(k.box.child.later)?.i===2})()");
    if (!no_allocation || !kept || !run(ctx, "delete globalThis.head;true"))
        return false;
    JS_RunGC(rt);
    JS_RunGC(rt);
    return run(ctx, "tailRef.deref()===undefined");
}

static bool measure_weak(bool compact, size_t *retained, size_t *peak, size_t *emptied)
{
    Budget budget;
    budget_init(&budget, 16u * MIB);
    BudgetQuickJSPool *pool = budget_quickjs_pool_create(&budget);
    JSRuntime *rt = pool ? JS_NewRuntime2(budget_quickjs_pool_allocator(), pool) : NULL;
    JSContext *ctx = rt ? JS_NewContext(rt) : NULL;
    bool ok = ctx != NULL;
    if (ok) {
        JS_SetCompactWeakMapSet(rt, compact);
        ok = run(ctx,
            "(()=>{const check=b=>{if(!b)throw Error('WeakMap/Set semantics')};"
            "const sym=Symbol(),key={},map=new WeakMap([[sym,1]]),set=new WeakSet([sym]);"
            "check(map.get(sym)===1&&set.has(sym)&&map.delete(sym)&&set.delete(sym));"
            "check(!map.has(1)&&!set.has(Symbol.for('x'))&&!map.delete(null));"
            "try{set.add(2);throw Error('invalid key accepted')}catch(e){check(e instanceof TypeError)}"
            "const value=map.getOrInsertComputed(key,()=>{map.set(key,8);"
            "for(let i=0;i<256;i++)map.set({},i);return 7});"
            "check(value===7&&map.get(key)===7&&map.delete(key)&&!map.has(key));"
            "return true})()") && (!compact || weak_refusal_cases(ctx));
        if (ok && compact)
            ok = mixed_weak_chain(ctx, rt);
        if (ok) {
            ok = run(ctx, "delete globalThis.wm;delete globalThis.roots;"
                     "delete globalThis.a;delete globalThis.b;delete globalThis.extra;"
                     "delete globalThis.tailRef;true");
            JS_RunGC(rt);
            JS_RunGC(rt);
            budget_quickjs_pool_trim(pool, 0);
            size_t before = budget.current;
            budget.peak = before;
            ok = ok && run(ctx, "globalThis.largeWeakMap=new WeakMap();"
                  "globalThis.largeWeakSet=new WeakSet();globalThis.keys=[];"
                  "for(let i=0;i<10000;i++){const key={};keys.push(key);"
                  "largeWeakMap.set(key,i);largeWeakSet.add(key)}true");
            *peak = budget.peak - before;
            JS_RunGC(rt);
            budget_quickjs_pool_trim(pool, 0);
            *retained = budget.current - before;
            ok = ok && run(ctx, "largeWeakMap.get(keys[9999])===9999&&"
                                "largeWeakSet.has(keys[9999])");
            /* Keep both collections alive: dead keys alone must release
               the entries and must not pin the compact slot high-water. */
            ok = ok && run(ctx, "globalThis.keep=keys.filter((_,i)=>i%2000===0);"
                                "delete globalThis.keys;true");
            JS_RunGC(rt);
            JS_RunGC(rt);
            ok = ok && run(ctx, "keep.every((key,i)=>largeWeakMap.get(key)===i*2000&&"
                                "largeWeakSet.has(key))&&delete globalThis.keep");
            JS_RunGC(rt);
            JS_RunGC(rt);
            budget_quickjs_pool_trim(pool, 0);
            *emptied = budget.current > before ? budget.current - before : 0;
            ok = ok && run(ctx, "(()=>{const k={};largeWeakMap.set(k,42);"
                  "largeWeakSet.add(k);return largeWeakMap.get(k)===42&&"
                  "largeWeakSet.has(k)&&largeWeakMap.delete(k)&&largeWeakSet.delete(k)})()");
        }
        JS_FreeContext(ctx);
    }
    if (rt)
        JS_FreeRuntime(rt);
    bool empty = budget_quickjs_pool_destroy(pool) && budget.current == 0;
    if (!empty)
        fprintf(stderr, "Weak mode %d did not return all budget bytes: %zu\n",
                compact, budget.current);
    return empty && ok;
}

/* Exercise the app's runtime factory, not the explicit QuickJS setters.
   Check each family independently so enabling just one cannot pass. */
static bool measure_browser_storage(bool weak, size_t *retained)
{
    Budget budget;
    budget_init(&budget, 24u * MIB);
    if (!budget_install_lexbor(&budget)) return false;
    PocDocument doc = {0};
    const char html[] = "<!doctype html><body></body>";
    bool parsed = document_parse(&doc, &budget, html, sizeof(html) - 1, 17);
    ScriptResult result = {0};
    ScriptRuntime *runtime = parsed ? script_runtime_create(
        &doc, &budget, 16u * MIB, 3000, "https://collections.test/", &result) : NULL;
    bool ok = runtime != NULL;
    if (ok) {
        (void) script_runtime_collect_and_trim(runtime);
        size_t before = budget.current;
        const char *source = weak
            ? "globalThis.m=new WeakMap();globalThis.s=new WeakSet();"
              "globalThis.keys=[];for(let i=0;i<10000;i++){const k={};"
              "keys.push(k);m.set(k,i);s.add(k)}"
              "if(m.get(keys[9999])!==9999||!s.has(keys[9999]))throw Error('weak');"
            : "globalThis.m=new Map();globalThis.s=new Set();"
              "for(let i=0;i<10000;i++){m.set(i,i+1);s.add(i)}"
              "if(m.get(9999)!==10000||!s.has(9999))throw Error('strong');";
        ok = script_runtime_evaluate_diagnostic(
            runtime, source, "<browser-collections>", &result);
        (void) script_runtime_collect_and_trim(runtime);
        ok = ok && budget.current > before;
        if (ok) *retained = budget.current - before;
        script_runtime_destroy(runtime);
    }
    if (!ok) fprintf(stderr, "Browser collection check failed: %s\n", result.error);
    if (parsed) document_destroy(&doc);
    bool empty = budget_uninstall_lexbor(&budget) && budget.current == 0;
    return empty && ok;
}

static bool browser_defaults(void)
{
    static const char *const knobs[] = {
        "TILEFINCH_JS_COMPACT_MAP_SET", "TILEFINCH_JS_COMPACT_WEAK_MAP_SET"
    };
    for (unsigned i = 0; i < 2; i++) {
        size_t linked = 0, indexed = 0;
        if (unsetenv(knobs[i]) != 0 || !measure_browser_storage(i != 0, &indexed)
            || setenv(knobs[i], "0", 1) != 0
            || !measure_browser_storage(i != 0, &linked)
            || unsetenv(knobs[i]) != 0) return false;
        printf("Browser default %s: linked %zu -> default %zu bytes\n",
               i == 0 ? "Map/Set" : "WeakMap/WeakSet", linked, indexed);
        if (indexed >= linked) return false;
    }
    return true;
}

int main(void)
{
    size_t linked = 0, indexed = 0, linked_peak = 0, indexed_peak = 0;
    if (!measure(false, &linked, &linked_peak) || !measure(true, &indexed, &indexed_peak))
        return 1;
    printf("10k Map + 10k Set: retained %zu -> %zu bytes; peak %zu -> %zu bytes\n",
           linked, indexed, linked_peak, indexed_peak);
    if (!(indexed < linked && indexed_peak < linked_peak))
        return 1;
    size_t linked_empty = 0, indexed_empty = 0;
    if (!measure_weak(false, &linked, &linked_peak, &linked_empty) ||
        !measure_weak(true, &indexed, &indexed_peak, &indexed_empty))
        return 1;
    printf("10k WeakMap + 10k WeakSet: retained %zu -> %zu bytes; peak %zu -> %zu bytes; "
           "after keys die %zu -> %zu bytes\n",
           linked, indexed, linked_peak, indexed_peak, linked_empty, indexed_empty);
    return !(indexed < linked && indexed_peak < linked_peak
             && indexed_empty <= linked_empty && browser_defaults());
}

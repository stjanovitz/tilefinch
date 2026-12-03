/* Native-call shortcuts in the vendored QuickJS (README change 28): the
   interpreter's call opcodes enter a native function without
   JS_CallInternal()'s bytecode frame (after the same interrupt poll), and
   String.prototype.charCodeAt, String.fromCharCode and Math.imul take
   their integer arguments without the general conversions. The results
   must be the general path's, every other argument shape must still be
   converted, and every native call must still consume interrupt budget. */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "tilefinch/budget.h"
#include "tilefinch/budget_quickjs.h"

#define MIB (1024u * 1024u)

static size_t test_stack_limit(void)
{
#if defined(__has_feature)
#if __has_feature(address_sanitizer)
    return 4u * MIB;
#endif
#elif defined(__SANITIZE_ADDRESS__)
    return 4u * MIB;
#endif
    return 256u * 1024u;
}

typedef struct {
    Budget budget;
    BudgetQuickJSPool *pool;
    JSRuntime *rt;
    JSContext *ctx;
} Realm;

static bool realm_open(Realm *realm)
{
    memset(realm, 0, sizeof(*realm));
    budget_init(&realm->budget, 16u * MIB);
    realm->pool = budget_quickjs_pool_create(&realm->budget);
    if (realm->pool == NULL) return false;
    realm->rt = JS_NewRuntime2(budget_quickjs_pool_allocator(), realm->pool);
    if (realm->rt == NULL) return false;
    JS_SetMaxStackSize(realm->rt, test_stack_limit());
    realm->ctx = JS_NewContext(realm->rt);
    return realm->ctx != NULL;
}

static bool realm_close(Realm *realm)
{
    if (realm->ctx) JS_FreeContext(realm->ctx);
    if (realm->rt) JS_FreeRuntime(realm->rt);
    if (realm->pool) {
        (void) budget_quickjs_pool_trim(realm->pool, 0);
        if (!budget_quickjs_pool_destroy(realm->pool)) return false;
    }
    return realm->budget.current == 0;
}

static int expect_value_ok(JSContext *ctx, const char *name, JSValue value)
{
    int failed = 1;
    if (JS_IsException(value)) {
        JSValue exception = JS_GetException(ctx);
        const char *text = JS_ToCString(ctx, exception);
        fprintf(stderr, "%s: exception %s\n", name, text ? text : "?");
        JS_FreeCString(ctx, text);
        JS_FreeValue(ctx, exception);
    } else {
        const char *text = JS_ToCString(ctx, value);
        if (text && strcmp(text, "ok") == 0) {
            failed = 0;
        } else {
            fprintf(stderr, "%s: %s\n", name, text ? text : "?");
        }
        JS_FreeCString(ctx, text);
    }
    JS_FreeValue(ctx, value);
    return failed;
}

static int expect_ok(JSContext *ctx, const char *name, const char *source)
{
    return expect_value_ok(ctx, name,
        JS_Eval(ctx, source, strlen(source), name, JS_EVAL_TYPE_GLOBAL));
}

static const char results_source[] =
    "(() => {"
    "const errs = [];"
    "const eq = (a, b, m) => { if (!Object.is(a, b)) errs.push(m + ': ' + String(a) + ' !== ' + String(b)); };"
    /* charCodeAt */
    "const s = 'aé€\\u{1F600}z';"
    "eq(s.charCodeAt(0), 97, 'latin');"
    "eq(s.charCodeAt(1), 0xe9, 'latin-1');"
    "eq(s.charCodeAt(2), 0x20ac, 'wide');"
    "eq(s.charCodeAt(3), 0xd83d, 'surrogate');"
    "eq(s.charCodeAt(5), 122, 'after pair');"
    "eq(s.charCodeAt(6), NaN, 'past end');"
    "eq(s.charCodeAt(-1), NaN, 'negative');"
    "eq(s.charCodeAt(), 97, 'no index');"
    "eq(s.charCodeAt(1.9), 0xe9, 'fractional index');"
    "eq(s.charCodeAt('2'), 0x20ac, 'string index');"
    "eq(s.charCodeAt(NaN), 97, 'NaN index');"
    "eq(''.charCodeAt(0), NaN, 'empty');"
    "const rope = 'x'.repeat(9000) + 'y'.repeat(9000);"
    "eq(rope.charCodeAt(8999), 120, 'rope left');"
    "eq(rope.charCodeAt(9000), 121, 'rope right');"
    "eq(String.prototype.charCodeAt.call(123, 1), 50, 'number receiver');"
    "eq(String.prototype.charCodeAt.call(new String('q'), 0), 113, 'wrapper receiver');"
    "let threw = false; try { String.prototype.charCodeAt.call(null, 0); } catch (e) { threw = e instanceof TypeError; }"
    "eq(threw, true, 'null receiver');"
    /* fromCharCode */
    "eq(String.fromCharCode(65), 'A', 'one unit');"
    "eq(String.fromCharCode(0), '\\0', 'zero');"
    "eq(String.fromCharCode(255), '\\xff', 'latin-1 unit');"
    "eq(String.fromCharCode(0x20ac), '€', 'wide unit');"
    "eq(String.fromCharCode(-1), '\\uffff', 'negative wraps');"
    "eq(String.fromCharCode(0x10041), 'A', 'above 16 bits wraps');"
    "eq(String.fromCharCode(65.9), 'A', 'fraction');"
    "eq(String.fromCharCode('66'), 'B', 'string unit');"
    "eq(String.fromCharCode(0xd83d, 0xde00), '\\u{1F600}', 'pair');"
    "eq(String.fromCharCode(), '', 'no units');"
    "eq(String.fromCharCode(0x20ac).length, 1, 'wide length');"
    "eq(String.fromCharCode(97) + String.fromCharCode(0x20ac), 'a€', 'concat');"
    /* Math.imul */
    "eq(Math.imul(3, 4), 12, 'small');"
    "eq(Math.imul(-5, 12), -60, 'negative');"
    "eq(Math.imul(0x40000000, 4), 0, 'wraps to zero');"
    "eq(Math.imul(0x7fffffff, 2), -2, 'wraps negative');"
    "eq(Math.imul(-2147483648, -1), -2147483648, 'min times minus one');"
    "eq(Math.imul(0xffffffff, 5), -5, 'uint32 argument');"
    "eq(Math.imul(2.7, 3), 6, 'fraction');"
    "eq(Math.imul('4', 5), 20, 'string argument');"
    "eq(Math.imul(3), 0, 'missing argument');"
    "eq(Object.is(Math.imul(-1, 0), 0), true, 'no negative zero');"
    /* native calls through every call opcode */
    "const o = { f: Math.max };"
    "eq(o.f(1, 7, 3), 7, 'method call');"
    "eq(Math.max.call(null, 2, 9), 9, 'call()');"
    "eq(((f) => f(4, 5))(Math.min), 4, 'plain call');"
    "eq([1, 2, 3].map(Math.abs).join(), '1,2,3', 'native callback');"
    "eq((() => Math.abs(-6))(), 6, 'tail call');"
    "eq(new Array(3).length, 3, 'native constructor');"
    "eq(typeof Symbol(), 'symbol', 'constructor without new');"
    "threw = false; try { Symbol.call(); new Symbol(); } catch (e) { threw = e instanceof TypeError; }"
    "eq(threw, true, 'new Symbol');"
    "return errs.join('; ') || 'ok';"
    "})()";

static uint64_t work_units(JSRuntime *rt)
{
    uint64_t counters[JS_WORK_COUNT];
    JS_GetWorkCounters(rt, counters);
    return counters[JS_WORK_UNITS];
}

/* A Number already on the stack still needs ECMAScript's modulo conversion.
   BigInt arithmetic supplies an independent oracle for the float cases. */
static const char numeric_bitops_source[] =
    "(() => {"
    "const values=[-Infinity,-1e30,-9007199254740991,-4294967297.75,"
    "-2147483648.5,-2147483648,-33,-1.5,-0,0,Number.MIN_VALUE,1.5,31,32,"
    "2147483648,4294967295.75,4294967296,9007199254740991,1e30,Infinity,NaN];"
    "const signed=x=>Number.isFinite(x)?BigInt.asIntN(32,BigInt(Math.trunc(x))):0n;"
    "for(const a of values)for(const b of values){"
    "const x=signed(a),y=signed(b),n=BigInt.asUintN(5,y);"
    "if((a>>>b)!==Number(BigInt.asUintN(32,x)>>n)"
    "||(a>>b)!==Number(x>>n)||(a<<b)!==Number(BigInt.asIntN(32,x<<n))"
    "||(a&b)!==Number(x&y)||(a|b)!==Number(x|y)||(a^b)!==Number(x^y))"
    "throw Error('Number bit operators: '+a+', '+b);}"
    "for(const f of [(a,b)=>a>>>b,(a,b)=>a<<b,(a,b)=>a>>b,"
    "(a,b)=>a&b,(a,b)=>a|b,(a,b)=>a^b]){"
    "let order='';const a={valueOf(){order+='a';return 3.5}},"
    "b={valueOf(){order+='b';return 1}};"
    "if(f(a,b)!==f(3,1)||order!=='ab')throw Error('coercion order');"
    "try{f(a,1n);throw Error('mixed operands')}catch(e){if(!(e instanceof TypeError))throw e;}}"
    "const a=2n**70n,b=3n;"
    "if((a|b)!==a+b||(a&b)!==0n||(a^b)!==a+b||(a>>b)!==2n**67n"
    "||(a<<b)!==2n**73n)throw Error('BigInt result');"
    "try{a>>>b;throw Error('BigInt unsigned shift')}catch(e){if(!(e instanceof TypeError))throw e;}"
    "return 'ok'})()";

/* Use the exact two-argument leaf, without any hash or caller hint.
   Check rotations with an independent integer oracle and exercise paths
   where both JavaScript coercions must still be observable. */
static int run_rotate_right(void)
{
    Realm realm;
    if (!realm_open(&realm)) return 1;
    static const char source[] =
        "(() => {"
        "function rotate(x,n){return (x>>>n)|(x<<(32-n));}"
        "const words=[-Infinity,Infinity,NaN,Number.MIN_VALUE,-0,0,1,-1,"
        "-1.5,2147483647,2147483648,-2147483649,4294967295,4294967296,"
        "4294967297.75,-4294967297.75,9007199254740991,1e35];"
        "for(const x of words)for(let n=0;n<32;n++){"
        "const w=Number.isFinite(x)?BigInt.asUintN(32,BigInt(Math.trunc(x))):0n;"
        "const k=BigInt(n),expect=Number(BigInt.asIntN(32,(w>>k)|(w<<(32n-k))));"
        "if(!Object.is(rotate(x,n),expect))throw Error('rotate Number');}"
        "for(const n of [-1,32,2.5,undefined,NaN,'8']){"
        "const x=0x80000001;"
        "if(rotate(x,n)!==((x>>>n)|(x<<(32-n))))throw Error('rotate distance');}"
        "const nearMatch=(x,n)=>(x>>>n)^(x<<(32-n));"
        "if(nearMatch(-1,0)!==0)throw Error('rotate accepted XOR');"
        "let order='';const x={valueOf(){order+='x';return 16385;}},"
        "n={valueOf(){order+='n';return 7.5;}};"
        "const want=(x>>>n)|(x<<(32-n)),first=order;order='';"
        "if(rotate(x,n)!==want||order!==first||first!=='xnnx')throw Error('coercions');"
        "try{rotate(1n,2);throw Error('missing error');}catch(e){if(!(e instanceof TypeError))throw e;}"
        "let calls=0;const proxy=new Proxy(rotate,{apply(){calls++;return 97;}});"
        "if(proxy(1,2)!==97||calls!==1||!(new rotate(1,2) instanceof rotate))"
        "throw Error('call kind');"
        "return 'ok';})()";
    int failed = expect_ok(realm.ctx, "<rotate>", source);
    /* The recognizer may not depend on a source-compile-only annotation. */
    JSValue code = JS_Eval(realm.ctx, source, sizeof(source) - 1u,
                           "<cached-rotate>",
                           JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_COMPILE_ONLY);
    size_t length = 0;
    uint8_t *bytes = JS_IsException(code) ? NULL
        : JS_WriteObject(realm.ctx, &length, code, JS_WRITE_OBJ_BYTECODE);
    JS_FreeValue(realm.ctx, code);
    if (bytes == NULL) {
        failed = 1;
    } else {
        code = JS_ReadObject(realm.ctx, bytes, length,
                             JS_READ_OBJ_BYTECODE);
        JSValue result = JS_IsException(code) ? code
            : JS_EvalFunction(realm.ctx, code);
        failed |= expect_value_ok(realm.ctx, "<restored-rotate>", result);
        js_free(realm.ctx, bytes);
    }
    if (!realm_close(&realm)) {
        fprintf(stderr, "rotate: memory not returned\n");
        failed = 1;
    }
    return failed;
}

#ifdef CONFIG_TILEFINCH_EXECUTION_CENSUS
static uint32_t rotate_frame_probe(void *opaque, const char *file,
    const char *name, int line, int column, int bytes)
{
    (void)opaque;
    (void)file;
    (void)name;
    (void)line;
    (void)column;
    (void)bytes;
    return 1;
}

/* Count interpreter-frame initializations rather than testing a clock.
   The instrumented opcode-count build deliberately retains all dispatches. */
static int run_rotate_frame_probe(void)
{
    Realm realm;
    if (!realm_open(&realm)) return 1;
    const char *names[256];
    uint64_t counts[256], paths[JS_CENSUS_COUNT] = {0};
    bool opcounts = JS_GetOpcodeCounts(realm.rt, names, counts, 256) != 0;
    JS_ResetExecutionCensusPaths();
    JS_SetExecutionCensusFunctionHook(realm.rt, rotate_frame_probe, NULL);
    JS_SetExecutionCensus(realm.rt, 1);
    int failed = expect_ok(realm.ctx, "<rotate-frame-probe>",
        "(()=>{const r=(x,n)=>(x>>>n)|(x<<(32-n));let a=1;"
        "for(let i=0;i<512;i++)a=r(a,9);return a===1?'ok':'rotation';})()");
    if (!opcounts && (JS_ReadExecutionCensusPaths(paths, JS_CENSUS_COUNT)
                      != JS_CENSUS_COUNT ||
                     paths[JS_CENSUS_FRAME_INITIALIZE] == 0 ||
                     paths[JS_CENSUS_FRAME_INITIALIZE] >= 16)) {
        fprintf(stderr, "rotate: unexpected interpreter frames (%llu)\n",
                (unsigned long long)paths[JS_CENSUS_FRAME_INITIALIZE]);
        failed = 1;
    }
    JS_SetExecutionCensus(realm.rt, 0);
    JS_SetExecutionCensusFunctionHook(realm.rt, NULL, NULL);
    return failed | !realm_close(&realm);
}
#endif

/* A native call consumes one unit of interrupt budget, as it did through
   JS_CallInternal(): straight-line code (no loop, no bytecode call) with
   2,000 native calls must consume at least 2,000 units more than the same
   code without them. */
static int run_interrupt_budget(void)
{
    Realm realm;
    if (!realm_open(&realm)) return 1;
    enum { CALLS = 2000 };
    static const char call[] = "Math.abs(-1);String.fromCharCode(66);";
    static const char plain[] = "void 0;void 0;";
    size_t size = sizeof(call) * CALLS / 2 + 64;
    char *with_calls = malloc(size);
    char *without = malloc(size);
    int failed = with_calls == NULL || without == NULL;
    if (!failed) {
        with_calls[0] = without[0] = '\0';
        for (int i = 0; i < CALLS / 2; i++) {
            strcat(with_calls, call);
            strcat(without, plain);
        }
        uint64_t units[2];
        const char *sources[2] = { without, with_calls };
        for (int i = 0; i < 2 && !failed; i++) {
            uint64_t before = work_units(realm.rt);
            JSValue value = JS_Eval(realm.ctx, sources[i], strlen(sources[i]),
                                    "<budget>", JS_EVAL_TYPE_GLOBAL);
            units[i] = work_units(realm.rt) - before;
            failed |= JS_IsException(value);
            JS_FreeValue(realm.ctx, value);
        }
        if (!failed && units[1] - units[0] < CALLS) {
            fprintf(stderr, "interrupt budget: %llu units for %d native calls "
                    "(%llu without them)\n",
                    (unsigned long long) units[1], CALLS,
                    (unsigned long long) units[0]);
            failed = 1;
        }
    }
    free(with_calls);
    free(without);
    if (!realm_close(&realm)) {
        fprintf(stderr, "interrupt budget: memory not returned\n");
        failed = 1;
    }
    return failed;
}

/* An interrupt handler that stops the script must stop a loop of native
   calls at a poll, as it stops any other code. */
static int stop_after(JSRuntime *rt, void *opaque)
{
    (void) rt;
    unsigned *polls = opaque;
    return ++*polls >= 3;
}

static int run_interrupt_stop(void)
{
    Realm realm;
    if (!realm_open(&realm)) return 1;
    unsigned polls = 0;
    JS_SetInterruptHandler(realm.rt, stop_after, &polls);
    static const char source[] =
        "let n = 0; while (true) { n = Math.imul(n + 1, 3) & 0xffff; }";
    JSValue value = JS_Eval(realm.ctx, source, sizeof(source) - 1,
                            "<stop>", JS_EVAL_TYPE_GLOBAL);
    int failed = !JS_IsException(value) || polls < 3;
    if (failed)
        fprintf(stderr, "interrupt stop: polls=%u\n", polls);
    JS_FreeValue(realm.ctx, value);
    JS_FreeValue(realm.ctx, JS_GetException(realm.ctx));
    JS_SetInterruptHandler(realm.rt, NULL, NULL);
    if (!realm_close(&realm)) {
        fprintf(stderr, "interrupt stop: memory not returned\n");
        failed = 1;
    }
    return failed;
}

/* Single-capture closures should need only their object and property table,
   not a separately allocated one-pointer vector. Precompile and warm the
   factory so this checks live function storage, not parser work or timings.
   The shared bytecode is already resident; only one captured variable is new. */
static int run_single_capture_storage(void)
{
    Realm realm;
    if (!realm_open(&realm)) return 1;
    static const char source[] =
        "(function(n){let x=7;const a=new Array(n);"
        "for(let i=0;i<n;i++)a[i]=()=>x;x++;return a})";
    JSValue factory = JS_Eval(realm.ctx, source, sizeof(source)-1,
                             "<capture-storage>", JS_EVAL_TYPE_GLOBAL);
    JSValue n = JS_NewInt32(realm.ctx, 1);
    JSValue warm = JS_Call(realm.ctx, factory, JS_UNDEFINED, 1, &n);
    int failed = JS_IsException(factory) || JS_IsException(warm);
    JS_FreeValue(realm.ctx, warm);
    JS_RunGC(realm.rt);
    JSMemoryUsage before, after;
    JS_ComputeMemoryUsage(realm.rt, &before);
    n = JS_NewInt32(realm.ctx, 512);
    JSValue closures = JS_Call(realm.ctx, factory, JS_UNDEFINED, 1, &n);
    JS_ComputeMemoryUsage(realm.rt, &after);
    int64_t storage = after.malloc_arena_used - before.malloc_arena_used;
    int64_t reported = after.js_func_size - before.js_func_size;
    static const char plain_source[] =
        "(function(n){const a=new Array(n);"
        "for(let i=0;i<n;i++)a[i]=()=>8;return a})";
    JSValue plain_factory = JS_Eval(realm.ctx, plain_source,
        sizeof(plain_source)-1, "<plain-storage>", JS_EVAL_TYPE_GLOBAL);
    n = JS_NewInt32(realm.ctx, 1);
    warm = JS_Call(realm.ctx, plain_factory, JS_UNDEFINED, 1, &n);
    JS_FreeValue(realm.ctx, warm);
    JS_RunGC(realm.rt);
    JS_ComputeMemoryUsage(realm.rt, &before);
    n = JS_NewInt32(realm.ctx, 512);
    JSValue plain = JS_Call(realm.ctx, plain_factory, JS_UNDEFINED, 1, &n);
    JS_ComputeMemoryUsage(realm.rt, &after);
    storage -= after.malloc_arena_used - before.malloc_arena_used;
    if (JS_IsException(closures) || JS_IsException(plain) || storage > 1024
        || reported < (int64_t) sizeof(JSValue)) {
        fprintf(stderr, "single captures: %lld extra function bytes, exception=%d\n",
                (long long) storage, JS_IsException(closures));
        failed = 1;
    }
    JS_RunGC(realm.rt);
    JSValue closure = JS_IsException(closures) ? JS_UNDEFINED
        : JS_GetPropertyUint32(realm.ctx, closures, 511);
    JSValue value = JS_IsFunction(realm.ctx, closure)
        ? JS_Call(realm.ctx, closure, JS_UNDEFINED, 0, NULL) : JS_UNDEFINED;
    int32_t actual = 0;
    failed |= JS_ToInt32(realm.ctx, &actual, value) < 0 || actual != 8;
    JS_FreeValue(realm.ctx, value);
    JS_FreeValue(realm.ctx, closure);
    JS_FreeValue(realm.ctx, closures);
    JS_FreeValue(realm.ctx, factory);
    JS_FreeValue(realm.ctx, plain);
    JS_FreeValue(realm.ctx, plain_factory);
    failed |= expect_ok(realm.ctx, "<capture-semantics>",
        "(()=>{let x=1;const get=()=>x,set=v=>x=v;set(9);"
        "if(get()!==9)throw Error('shared capture');"
        "const pair=(a,b)=>()=>a+b;if(pair(2,3)()!==5)throw Error('two');"
        "function maker(v){return function C(){this.v=v}}"
        "if(new (maker(19))().v!==19)throw Error('constructor');"
        "const base={get v(){return 4}};"
        "const obj={__proto__:base,m(){return super.v+x}};"
        "if(obj.m()!==13)throw Error('home object');"
        "class C{#v=11;read(){return ()=>this.#v}}"
        "if(new C().read()()!==11)throw Error('private brand');"
        "function outer(a){return eval('()=>a')}"
        "if(outer(6)()!==6)throw Error('eval');"
        "function make(a){return function*(){yield a}}"
        "if(make(12)().next().value!==12)throw Error('generator');"
        "const cycle=(()=>{let f=()=>f;return f})();"
        "if(cycle()!==cycle)throw Error('cycle');return 'ok'})()");
    failed |= expect_ok(realm.ctx, "<async-capture>",
        "globalThis.asyncCapture=0;(()=>{let x=23;"
        "async function f(){await 0;return x}"
        "f().then(v=>globalThis.asyncCapture=v)})();'ok'");
    JSContext *job_context = NULL;
    for (unsigned job = 0; job < 32 && JS_IsJobPending(realm.rt); job++) {
        if (JS_ExecutePendingJob(realm.rt, &job_context) < 0) {
            failed = 1;
            break;
        }
        JS_RunGC(realm.rt);
    }
    failed |= expect_ok(realm.ctx, "<async-capture-result>",
                        "asyncCapture===23?'ok':'bad async capture'");
    if (!realm_close(&realm)) failed = 1;
    return failed;
}

static int run_shared_function_metadata(void)
{
    Realm realm;
    if (!realm_open(&realm)) return 1;
    const char source[] =
        "(function(n){const a=new Array(n);"
        "for(let i=0;i<n;i++)a[i]={get:()=>1}.get;return a})";
    JSValue factory = JS_Eval(realm.ctx, source, sizeof(source)-1,
                             "<metadata-factory>", JS_EVAL_TYPE_GLOBAL);
    JSValue count = JS_NewInt32(realm.ctx, 1);
    JSValue warm = JS_Call(realm.ctx, factory, JS_UNDEFINED, 1, &count);
    int failed = JS_IsException(factory) || JS_IsException(warm);
    JS_FreeValue(realm.ctx, warm);
    JS_RunGC(realm.rt);
    JSMemoryUsage before, after;
    JS_ComputeMemoryUsage(realm.rt, &before);
    count = JS_NewInt32(realm.ctx, 512);
    JSValue functions = JS_Call(realm.ctx, factory, JS_UNDEFINED, 1, &count);
    JS_RunGC(realm.rt);
    JS_ComputeMemoryUsage(realm.rt, &after);
    int64_t properties = after.prop_size - before.prop_size;
    if (JS_IsException(functions) || properties >= 4096) {
        fprintf(stderr, "function metadata: %lld extra property bytes\n",
                (long long) properties);
        failed = 1;
    }
    JSValue global = JS_GetGlobalObject(realm.ctx);
    if (JS_SetPropertyStr(realm.ctx, global, "metadataFunctions", functions) < 0)
        failed = 1;
    JS_FreeValue(realm.ctx, global);
    JS_FreeValue(realm.ctx, factory);
    failed |= expect_ok(realm.ctx, "<metadata-mutations>",
        "(()=>{const a=metadataFunctions;const ok=(v,m)=>{if(!v)throw Error(m)};"
        "for(const f of a){const d=Object.getOwnPropertyDescriptors(f);"
        "ok(f.name==='get'&&f.length===0&&f()===1,'initial');"
        "ok(Reflect.ownKeys(f).join()==='length,name','keys');"
        "ok(d.name.configurable&&!d.name.writable&&!d.name.enumerable,'name flags');"
        "ok(d.length.configurable&&!d.length.writable&&!d.length.enumerable,'length flags')}"
        "Object.defineProperty(a[0],'name',{value:'changed',writable:true});"
        "a[0].name='second';ok(a[0].name==='second'&&a[1].name==='get','value copy');"
        "Object.defineProperty(a[0],'length',{value:2,writable:true});"
        "a[0].length=3;ok(a[0].length===3&&a[1].length===0,'length copy');"
        "delete a[2].name;ok(!Object.hasOwn(a[2],'name')&&a[3].name==='get','delete');"
        "a[3].extra=17;ok(a[3].extra===17&&!Object.hasOwn(a[4],'extra'),'add');"
        "Object.preventExtensions(a[4]);"
        "Object.defineProperty(a[4],'name',{value:'closed'});"
        "ok(a[4].name==='closed'&&!Reflect.defineProperty(a[4],'x',{value:1}),'closed');"
        "Object.freeze(a[5]);ok(Object.isFrozen(a[5])&&a[5].name==='get','freeze');"
        "const proto={custom:19};Object.setPrototypeOf(a[6],proto);"
        "ok(a[6].custom===19&&a[6].name==='get'&&a[6]()===1,'prototype');"
        "const key=Symbol();a[7][key]=23;ok(a[7][key]===23&&a[8][key]===undefined,'symbol');"
        "Object.defineProperty(a[8],'name',{get(){return 'accessor'}});"
        "ok(a[8].name==='accessor'&&a[9].name==='get','accessor');"
        "Object.defineProperty(a[9],'name',{value:{owner:a[9]}});"
        "ok(a[9].name.owner===a[9]&&a[10].name==='get','object value');"
        "const proxy=new Proxy(a[10],{});"
        "Object.defineProperty(proxy,'length',{value:99});"
        "ok(a[10].length===99&&a[11].length===0,'proxy');"
        "const b={get:(x)=>x,set:(x)=>x};"
        "ok(b.get.length===1&&b.get.name==='get'&&b.set.name==='set','arity');"
        "const g={get(){return 7},set(x){return x}};"
        "ok(g.get()===7&&g.set(8)===8,'methods');"
        "const h={__proto__:{v:11},get(){return super.v}},"
        "j={__proto__:{v:13},get(){return super.v}};"
        "Object.defineProperty(h.get,'name',{value:'other'});"
        "ok(h.get()===11&&j.get()===13&&j.get.name==='get','home objects');"
        "metadataFunctions=null;return 'ok'})()");
    JSContext *foreign = JS_NewContext(realm.rt);
    if (!foreign) failed = 1;
    if (foreign) {
        const char foreign_source[] = "({get:()=>42}).get";
        JSValue exported = JS_Eval(foreign, foreign_source,
            sizeof(foreign_source)-1, "<metadata-realm>", JS_EVAL_TYPE_GLOBAL);
        global = JS_GetGlobalObject(realm.ctx);
        if (JS_SetPropertyStr(realm.ctx, global, "foreignMetadata", exported) < 0)
            failed = 1;
        JS_FreeValue(realm.ctx, global);
        JS_FreeContext(foreign);
        JS_RunGC(realm.rt);
        failed |= expect_ok(realm.ctx, "<metadata-realm-lifetime>",
            "(()=>{const f=foreignMetadata;"
            "if(f()!==42||f.name!=='get')throw Error('foreign lifetime');"
            "Object.defineProperty(f,'name',{value:'renamed'});"
            "if(f()!==42||f.name!=='renamed')throw Error('foreign mutation');"
            "delete globalThis.foreignMetadata;return 'ok'})()");
    }
    JS_RunGC(realm.rt);
    if (!realm_close(&realm)) failed = 1;
    return failed;
}

int main(void)
{
    int failed = 0;
    Realm realm;
    if (!realm_open(&realm)) return 1;
    failed |= expect_ok(realm.ctx, "<results>", results_source);
    failed |= expect_ok(realm.ctx, "<numeric-bitops>", numeric_bitops_source);
    if (!realm_close(&realm)) {
        fprintf(stderr, "results: memory not returned\n");
        failed = 1;
    }
    failed |= run_interrupt_budget();
    failed |= run_interrupt_stop();
    failed |= run_rotate_right();
#ifdef CONFIG_TILEFINCH_EXECUTION_CENSUS
    failed |= run_rotate_frame_probe();
#endif
    failed |= run_single_capture_storage();
    failed |= run_shared_function_metadata();
    puts(failed ? "QuickJS native calls: FAIL" : "QuickJS native calls: PASS");
    return failed;
}

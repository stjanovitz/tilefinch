#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "tilefinch/budget.h"
#include "tilefinch/budget_quickjs.h"
#include "../third_party/quickjs/cutils.h"
#include "../third_party/quickjs/libregexp.h"
#include "quickjs_test_limits.h"

typedef struct {
    unsigned polls;
    unsigned stop_after;
} RepeatEvalInterrupt;

static int interrupt_repeat_eval(JSRuntime *runtime, void *opaque)
{
    (void) runtime;
    RepeatEvalInterrupt *interrupt = opaque;
    interrupt->polls++;
    return interrupt->polls >= interrupt->stop_after;
}

static int run_float_array_indexed_stores(void)
{
    Budget budget;
    budget_init(&budget, 4u * MIB);
    BudgetQuickJSPool *pool = budget_quickjs_pool_create(&budget);
    if (pool == NULL) return 1;
    JSRuntime *runtime = JS_NewRuntime2(
        budget_quickjs_pool_allocator(), pool);
    if (runtime == NULL) return 1;
    JSContext *context = JS_NewContext(runtime);
    if (context == NULL) return 1;
    const char source[] =
        "(()=>{const values=[0,-0,1,-1,16777217,2147483647,-2147483648,"
        "1/3,NaN,Infinity,-Infinity,undefined,null,true,'1.25'];"
        "for(const C of [Float32Array,Float64Array]){"
        "const a=new C(values.length),expected=new ArrayBuffer(a.byteLength),"
        "view=new DataView(expected),width=C.BYTES_PER_ELEMENT;"
        "for(let i=0;i<values.length;i++){a[i]=values[i];"
        "if(width===4)view.setFloat32(i*width,Number(values[i]),true);"
        "else view.setFloat64(i*width,Number(values[i]),true);}"
        "const actual=new Uint8Array(a.buffer),wanted=new Uint8Array(expected);"
        "for(let i=0;i<actual.length;i++)if(actual[i]!==wanted[i])"
        "throw Error('numeric representation '+C.name+' '+i);"
        "let converted=0;const object={valueOf(){converted++;return 2.5}};"
        "a[0]=object;a[-1]=object;a[a.length]=object;"
        "if(a[0]!==2.5||converted!==3||a[-1]!==undefined)"
        "throw Error('conversion order');"
        "let threw=false;try{a[0]={valueOf(){throw Error('original')}}}"
        "catch(e){threw=e.message==='original'}"
        "if(!threw)throw Error('lost coercion exception');"
        "threw=false;try{a[0]=1n}catch(e){threw=e instanceof TypeError}"
        "if(!threw)throw Error('numeric BigInt accepted');"
        "const detached=new C(2),buffer=detached.buffer;buffer.transfer();"
        "detached[0]=1;detached[1]=.5;"
        "if(detached.length!==0||detached[0]!==undefined)"
        "throw Error('detached write');"
        "const during=new C(2);during[0]={valueOf(){"
        "during.buffer.transfer();return 9}};"
        "if(during.length!==0)throw Error('detach during coercion');"
        "const resizable=new ArrayBuffer(width*2,{maxByteLength:width*4}),"
        "tracking=new C(resizable);tracking[1]=.25;"
        "resizable.resize(0);tracking[0]=1;"
        "resizable.resize(width*4);tracking[3]=16777217;"
        "tracking[0]={valueOf(){resizable.resize(0);return 3}};"
        "if(tracking.length!==0)throw Error('resize during coercion');"
        "const fixedBuffer=new ArrayBuffer(width*2,{maxByteLength:width*4}),"
        "fixed=new C(fixedBuffer,0,2);fixed[0]=.25;"
        "fixedBuffer.resize(width);fixed[0]=9;"
        "if(fixed.length!==0||new C(fixedBuffer)[0]!==.25)"
        "throw Error('out-of-bounds fixed view');"
        "Object.preventExtensions(a);a[0]=.5;"
        "if(a[0]!==.5)throw Error('non-extensible view');"
        "let trapped=0;const proxy=new Proxy(a,{set(t,k,v){"
        "trapped++;return Reflect.set(t,k,v,t)}});proxy[1]=.75;"
        "if(trapped!==1||a[1]!==.75)throw Error('proxy bypass');"
        "const revoked=Proxy.revocable(a,{});revoked.revoke();"
        "threw=false;try{revoked.proxy[0]=1}catch(e){threw=e instanceof TypeError}"
        "if(!threw)throw Error('revoked proxy');"
        "}return true})()";
    int okay = 1;
    {
        JSValue result = JS_Eval(context, source, sizeof(source) - 1,
                                "<float-array-stores>", JS_EVAL_TYPE_GLOBAL);
        okay = !JS_IsException(result) && JS_ToBool(context, result) == 1;
        if (!okay) {
            JSValue exception = JS_GetException(context);
            const char *message = JS_ToCString(context, exception);
            fprintf(stderr, "float array indexed stores: %s\n",
                    message == NULL ? "unknown failure" : message);
            JS_FreeCString(context, message);
            JS_FreeValue(context, exception);
        }
        JS_FreeValue(context, result);
    }
    JS_FreeContext(context);
    JS_FreeRuntime(runtime);
    okay = budget_quickjs_pool_destroy(pool) && budget.current == 0 && okay;
    return okay ? 0 : 1;
}

static int run_reallocation_peak_census(void)
{
    Budget budget;
    budget_init(&budget, 2u * MIB);
    BudgetQuickJSPool *pool = budget_quickjs_pool_create(&budget);
    if (pool == NULL) return 1;
    const JSMallocFunctions *allocator = budget_quickjs_pool_allocator();
    JSMallocState state = {
        .malloc_limit = MIB,
        .opaque = pool
    };
    void *allocation = allocator->js_malloc(&state, 1024u);
    if (allocation == NULL) return 1;
    allocation = allocator->js_realloc(&state, allocation, 256u * 1024u);
    int okay = allocation != NULL
        && budget_quickjs_pool_js_malloc_current(pool) == state.malloc_size
        && budget_quickjs_pool_js_malloc_peak(pool) == state.malloc_size;
    allocator->js_free(&state, allocation);
    (void) budget_quickjs_pool_trim(pool, 0);
    if (!budget_quickjs_pool_destroy(pool) || budget.current != 0)
        return 1;
    return okay ? 0 : 1;
}

static int run_shared_function_source(void)
{
    Budget budget;
    budget_init(&budget, 4u * MIB);
    BudgetQuickJSPool *pool = budget_quickjs_pool_create(&budget);
    if (!pool) return 1;
    JSRuntime *rt = JS_NewRuntime2(budget_quickjs_pool_allocator(), pool);
    if (!rt) return 1;
    JS_SetMaxStackSize(rt, test_stack_limit());
    JSContext *ctx = JS_NewContext(rt);
    if (!ctx) return 1;
    const char prefix[] = "function outer(){function middle(){function inner(){/*";
    const char suffix[] = "*/return 42}return inner}return middle}"
        "globalThis.saved=outer()();outer=null;";
    size_t length = sizeof(prefix) - 1 + 65536 + sizeof(suffix) - 1;
    char *source = malloc(length + 1);
    if (!source) return 1;
    memcpy(source, prefix, sizeof(prefix) - 1);
    memset(source + sizeof(prefix) - 1, 'x', 65536);
    memcpy(source + sizeof(prefix) - 1 + 65536, suffix, sizeof(suffix));
    JSMemoryUsage before, after;
    JS_ComputeMemoryUsage(rt, &before);
    JSValue compiled = JS_Eval(ctx, source, length, "<shared-source>",
                              JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_COMPILE_ONLY);
    JS_ComputeMemoryUsage(rt, &after);
    int okay = !JS_IsException(compiled)
        && after.malloc_size - before.malloc_size < (int64_t)(length * 2)
        && before.malloc_arena_used <= before.malloc_arena_capacity
        && after.malloc_arena_used <= after.malloc_arena_capacity
        && after.malloc_arena_capacity <= after.malloc_size;
    fprintf(stderr, "shared source: input=%zu retained-delta=%lld\n", length,
            (long long)(after.malloc_size - before.malloc_size));
    /* Cached bytecode must preserve sharing, not serialize each nested copy.
       The retained child and its toString() must outlive the parent/read buffer. */
    size_t byte_count = 0;
    uint8_t *bytes = JS_IsException(compiled) ? NULL
        : JS_WriteObject(ctx, &byte_count, compiled, JS_WRITE_OBJ_BYTECODE);
    JSValue result = JS_IsException(compiled) ? JS_UNDEFINED
        : JS_EvalFunction(ctx, compiled);
    okay = okay && !JS_IsException(result) && bytes != NULL;
    JS_FreeValue(ctx, result);
    JS_RunGC(rt);
    const char check[] = "saved()===42&&saved.toString()==="
        "'function inner(){/*'+'x'.repeat(65536)+'*/return 42}'";
    result = JS_Eval(ctx, check, sizeof(check)-1, "<source-lifetime>", 0);
    okay = okay && JS_ToBool(ctx, result) == 1;
    JS_FreeValue(ctx, result);
    const char kinds[] =
        "(()=>{function factory(){const a=x=>x+1;"
        "class C {m(){return 7}} async function f(){return 8}"
        "function* g(){yield 9}return [a,C,f,g]}"
        "const v=factory();factory=null;"
        "return v[0].toString()==='x=>x+1'&&"
        "v[1].toString()==='class C {m(){return 7}}'&&"
        "v[1].prototype.m.toString()==='m(){return 7}'&&"
        "v[2].toString()==='async function f(){return 8}'&&"
        "v[3].toString()==='function* g(){yield 9}'})()";
    result = JS_Eval(ctx, kinds, sizeof(kinds)-1, "<source-kinds>", 0);
    okay = okay && !JS_IsException(result) && JS_ToBool(ctx, result) == 1;
    JS_FreeValue(ctx, result);
    const char unicode_source[] =
        "(()=>{for(const text of ['\\u00e9','\\u20ac','\\ud83d\\ude80',"
        "'a\\u00e9b\\u20acc\\ud83d\\ude80']){"
        "const source='function exact(){/*'+text+'*/return 42}';"
        "const f=eval('('+source+')');"
        "if(f.toString()!==source||f()!==42)return false;}return true})()";
    result = JS_Eval(ctx, unicode_source, sizeof(unicode_source)-1,
                     "<unicode-function-source>", 0);
    okay = okay && !JS_IsException(result) && JS_ToBool(ctx, result) == 1;
    JS_FreeValue(ctx, result);
    const char *malformed[] = {
        "function bad(){/*\x80*/}", "function bad(){/*\xe2\x82*/}",
        "function bad(){/*\xf5\x80\x80\x80*/}",
    };
    for (size_t i = 0; i < sizeof(malformed)/sizeof(malformed[0]); ++i) {
        result = JS_Eval(ctx, malformed[i], strlen(malformed[i]),
                         "<source-comment-bytes>", 0);
        okay = okay && !JS_IsException(result);
        JS_FreeValue(ctx, result);
        result = JS_Eval(ctx, "bad.toString()", 14, "<source-replacement>", 0);
        JSValue expected = JS_NewStringLen(ctx, malformed[i], strlen(malformed[i]));
        const char *actual_text = JS_ToCString(ctx, result);
        const char *expected_text = JS_ToCString(ctx, expected);
        okay = okay && actual_text && expected_text
            && strcmp(actual_text, expected_text) == 0;
        JS_FreeCString(ctx, actual_text);
        JS_FreeCString(ctx, expected_text);
        JS_FreeValue(ctx, result);
        JS_FreeValue(ctx, expected);
    }
    if (bytes) {
        clock_t read_started = clock();
        for (unsigned iteration = 0; iteration < 128; ++iteration) {
            JSValue cached = JS_ReadObject(ctx, bytes, byte_count,
                                           JS_READ_OBJ_BYTECODE);
            okay = okay && !JS_IsException(cached);
            JS_FreeValue(ctx, cached);
        }
        fprintf(stderr, "cached shared source: 128 reads cpu-us=%.0f\n",
                (double)(clock() - read_started) * 1000000.0 / CLOCKS_PER_SEC);
        JSValue roundtrip = JS_ReadObject(ctx, bytes, byte_count,
                                          JS_READ_OBJ_BYTECODE);
        size_t rewritten_length = 0;
        uint8_t *rewritten = JS_IsException(roundtrip) ? NULL
            : JS_WriteObject(ctx, &rewritten_length, roundtrip, JS_WRITE_OBJ_BYTECODE);
        okay = okay && rewritten && rewritten_length == byte_count
            && memcmp(rewritten, bytes, byte_count) == 0;
        js_free(ctx, rewritten);
        JS_FreeValue(ctx, roundtrip);
        /* Old serialized caches are declined, not interpreted with new spans. */
        uint8_t version = bytes[0];
        bytes[0] = (uint8_t)(version - 1);
        roundtrip = JS_ReadObject(ctx, bytes, byte_count, JS_READ_OBJ_BYTECODE);
        okay = okay && JS_IsException(roundtrip);
        JS_FreeValue(ctx, roundtrip);
        JS_FreeValue(ctx, JS_GetException(ctx));
        bytes[0] = version;
        static const size_t headroom[] = {0, 32768, 65536, 69632, 73728};
        unsigned refused_reads = 0;
        for (size_t limit = 0; limit < sizeof(headroom)/sizeof(headroom[0]); ++limit) {
            JS_ComputeMemoryUsage(rt, &before);
            JS_SetMemoryLimit(rt, (size_t)before.malloc_size + headroom[limit]);
            roundtrip = JS_ReadObject(ctx, bytes, byte_count, JS_READ_OBJ_BYTECODE);
            if (JS_IsException(roundtrip)) {
                ++refused_reads;
                JS_FreeValue(ctx, JS_GetException(ctx));
            }
            JS_FreeValue(ctx, roundtrip);
            JS_SetMemoryLimit(rt, 4u * MIB);
        }
        okay = okay && refused_reads != 0;
        /* Truncation after parent adoption must unwind all child-owner refs.
           The next complete read still succeeds in this same runtime. */
        for (size_t missing = 1; missing <= 24 && missing < byte_count; ++missing) {
            JSValue partial = JS_ReadObject(ctx, bytes, byte_count - missing,
                                            JS_READ_OBJ_BYTECODE);
            okay = okay && JS_IsException(partial);
            JS_FreeValue(ctx, partial);
            JS_FreeValue(ctx, JS_GetException(ctx));
        }
        JS_ComputeMemoryUsage(rt, &before);
        compiled = JS_ReadObject(ctx, bytes, byte_count, JS_READ_OBJ_BYTECODE);
        JS_ComputeMemoryUsage(rt, &after);
        fprintf(stderr, "cached shared source: input=%zu serialized=%zu retained-delta=%lld\n",
                length, byte_count, (long long)(after.malloc_size - before.malloc_size));
        okay = okay && byte_count < length * 2
            && after.malloc_size - before.malloc_size < (int64_t)(length * 2);
        js_free(ctx, bytes);
        result = JS_IsException(compiled) ? compiled : JS_EvalFunction(ctx, compiled);
        okay = okay && !JS_IsException(result);
        JS_FreeValue(ctx, result);
        result = JS_Eval(ctx, check, sizeof(check)-1, "<source-roundtrip>", 0);
        okay = okay && JS_ToBool(ctx, result) == 1;
        JS_FreeValue(ctx, result);
    }
    /* Siblings must restore the enclosing source scope; Unicode keeps exact
       UTF-8 byte offsets rather than decoded character indexes. */
    static const char sibling_source[] =
        "(()=>{function parent(){function a(){/*\xe2\x82\xac*/return 1}"
        "function b(){function c(){/*\xf0\x9f\x9a\x80*/return 2}return c}"
        "return [a,b()]}const pair=parent();parent=null;"
        "const a=pair[0].toString(),c=pair[1].toString();"
        "return pair[0]()===1&&pair[1]()===2&&"
        "a==='function a(){/*\xe2\x82\xac*/return 1}'&&"
        "c==='function c(){/*\xf0\x9f\x9a\x80*/return 2}'})()";
    compiled = JS_Eval(ctx, sibling_source, sizeof(sibling_source) - 1,
        "<cached-source-siblings>", JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_COMPILE_ONLY);
    bytes = JS_IsException(compiled) ? NULL
        : JS_WriteObject(ctx, &byte_count, compiled, JS_WRITE_OBJ_BYTECODE);
    JS_FreeValue(ctx, compiled);
    okay = okay && bytes != NULL;
    if (bytes) {
        compiled = JS_ReadObject(ctx, bytes, byte_count, JS_READ_OBJ_BYTECODE);
        js_free(ctx, bytes);
        result = JS_IsException(compiled) ? compiled : JS_EvalFunction(ctx, compiled);
        okay = okay && !JS_IsException(result) && JS_ToBool(ctx, result) == 1;
        JS_FreeValue(ctx, result);
    }
    free(source);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    (void)budget_quickjs_pool_trim(pool, 0);
    okay = budget_quickjs_pool_destroy(pool) && budget.current == 0 && okay;
    return okay ? 0 : 1;
}

static int run_automatic_gc_near_limit(void)
{
    Budget budget;
    budget_init(&budget, 2u * MIB);
    BudgetQuickJSPool *pool = budget_quickjs_pool_create(&budget);
    if (!pool) return 1;
    JSRuntime *rt = JS_NewRuntime2(budget_quickjs_pool_allocator(), pool);
    if (!rt) return 1;
    JS_SetMemoryLimit(rt, 512u * 1024u);
    JSContext *ctx = JS_NewContext(rt);
    if (!ctx) return 1;
    /* A live graph above two thirds of the hard limit used to make the
       automatic post-GC threshold exceed that limit. One long callback then
       failed on collectible cycles before the embedder's next safe point. */
    const char source[] = "globalThis.retained=new Uint8Array(350000);"
        "(()=>{for(let i=0;i<10000;i++){const c={value:i};c.self=c;}return 42})()";
    JSValue result = JS_Eval(ctx, source, sizeof(source)-1, "<gc-headroom>", 0);
    int32_t number = 0;
    int okay = !JS_IsException(result) && !JS_ToInt32(ctx, &number, result)
        && number == 42;
    if (JS_IsException(result)) {
        JSValue exception = JS_GetException(ctx);
        const char *message = JS_ToCString(ctx, exception);
        fprintf(stderr, "automatic GC headroom: %s\n", message ? message : "exception");
        JS_FreeCString(ctx, message);
        JS_FreeValue(ctx, exception);
    }
    JS_FreeValue(ctx, result);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    (void)budget_quickjs_pool_trim(pool, 0);
    okay = budget_quickjs_pool_destroy(pool) && budget.current == 0 && okay;
    return okay ? 0 : 1;
}

static int run_dense_join_pressure(void)
{
    Budget budget;
    budget_init(&budget, 2u * MIB);
    BudgetQuickJSPool *pool = budget_quickjs_pool_create(&budget);
    if (!pool) return 1;
    JSRuntime *rt = JS_NewRuntime2(budget_quickjs_pool_allocator(), pool);
    JSContext *ctx = rt ? JS_NewContext(rt) : NULL;
    if (!ctx) return 1;
    char *text = malloc(90000);
    if (!text) return 1;
    memset(text, 'x', 90000);
    JSValue parts = JS_NewArray(ctx);
    JS_SetPropertyUint32(ctx, parts, 0, JS_NewString(ctx, "prefix"));
    JS_SetPropertyUint32(ctx, parts, 1, JS_NewStringLen(ctx, text, 90000));
    JS_SetPropertyUint32(ctx, parts, 2, JS_NewString(ctx, "suffix"));
    free(text);
    JSValue global = JS_GetGlobalObject(ctx);
    JS_SetPropertyStr(ctx, global, "parts", parts);
    JS_FreeValue(ctx, global);
    const char contracts[] =
        "(()=>{const big=parts[1];"
        "if([big,'\\u20ac'].join('|')!==big+'|\\u20ac')return false;"
        "let order='';const a=[big,'tail'];"
        "Object.defineProperty(a,1,{get(){order+='g';return 'tail'}});"
        "const sep={toString(){order+='s';return '|'}};"
        "if(a.join(sep)!==big+'|tail'||order!=='sg')return false;"
        "const b=[big,'old'];const changed=b.join({toString(){b[1]='new';return ''}});"
        "if(changed!==big+'new')return false;"
        "const many=Array(65).fill(big.slice(0,512));"
        "many[32]='\\u20ac'+many[32].slice(1);"
        "const joined=many.join('|');"
        "if(joined.length!==33344||joined[16416]!=='\\u20ac')return false;"
        "let rope=big+'\\ud83d\\ude00';let source=['head',rope,'tail'];"
        "globalThis.joinRetained=source.join('');source[1]='changed';"
        "rope=null;source=null;"
        "return b[1]==='new'&&Array(4097).fill('').join('')===''})()";
    JSValue check = JS_Eval(ctx, contracts, sizeof(contracts)-1,
                            "<join-contracts>", 0);
    bool contract_ok = !JS_IsException(check) && JS_ToBool(ctx, check) == 1;
    JS_FreeValue(ctx, check);
    JS_RunGC(rt);
    const char lifetime[] =
        "joinRetained.length===90010&&joinRetained.slice(90004)==='\\ud83d\\ude00tail'"
        "&&joinRetained.slice(0,4)==='head'";
    check = JS_Eval(ctx, lifetime, sizeof(lifetime)-1, "<join-lifetime>", 0);
    contract_ok = contract_ok && !JS_IsException(check) && JS_ToBool(ctx, check) == 1;
    JS_FreeValue(ctx, check);
    global = JS_GetGlobalObject(ctx);
    JS_SetPropertyStr(ctx, global, "joinRetained", JS_UNDEFINED);
    JS_FreeValue(ctx, global);
    JS_RunGC(rt);
    JSMemoryUsage usage;
    JS_ComputeMemoryUsage(rt, &usage);
    JS_SetMemoryLimit(rt, usage.malloc_size + 200000);
    JS_SetGCThreshold(rt, usage.malloc_size + 190000);
    const char source[] =
        "for(let i=0;i<600;i++){const cycle={};cycle.self=cycle;}parts.join('').length";
    JSValue result = JS_Eval(ctx, source, sizeof(source)-1, "<join-pressure>", 0);
    int32_t length = 0;
    int okay = contract_ok && !JS_IsException(result) && !JS_ToInt32(ctx, &length, result)
        && length == 90012;
    if (!okay) fprintf(stderr, "dense join pressure: exception=%d length=%d\n",
                       JS_IsException(result), length);
    if (JS_IsException(result)) JS_FreeValue(ctx, JS_GetException(ctx));
    JS_FreeValue(ctx, result);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    (void)budget_quickjs_pool_trim(pool, 0);
    okay = budget_quickjs_pool_destroy(pool) && budget.current == 0 && okay;
    return okay ? 0 : 1;
}

/* `s += expr` on a local grows the string in place: the pool reports its
   class capacity as the usable size, and OP_add appends to a string whose
   only other reference is the local the result replaces (checked `let`
   stores and non-constant right-hand sides, which OP_add_loc does not
   cover). Before, every append to a 512..8192-character string allocated
   and copied the whole string. Aliases, wide characters, atoms and the
   pool's realloc of engine-used slack keep their values. */
static int run_string_append_in_place(void)
{
    Budget budget;
    budget_init(&budget, 4u * MIB);
    BudgetQuickJSPool *pool = budget_quickjs_pool_create(&budget);
    if (!pool) return 1;
    const JSMallocFunctions *allocator = budget_quickjs_pool_allocator();
    /* Realloc across classes keeps bytes written into reported slack. */
    JSMallocState state = { .malloc_limit = MIB, .opaque = pool };
    unsigned char *block = allocator->js_malloc(&state, 1100u);
    size_t usable = block ? allocator->js_malloc_usable_size(block) : 0;
    bool slack_ok = usable >= 1100u;
    if (block && slack_ok) memset(block, 0x5a, usable);
    block = block ? allocator->js_realloc(&state, block, usable + 1u) : NULL;
    for (size_t i = 0; block && i < usable; i++)
        slack_ok = slack_ok && block[i] == 0x5a;
    if (block) allocator->js_free(&state, block);
    if (!slack_ok || state.malloc_size != 0) {
        fprintf(stderr, "string append: slack usable=%zu live=%zu\n",
                usable, state.malloc_size);
        return 1;
    }
    JSRuntime *rt = JS_NewRuntime2(allocator, pool);
    JSContext *ctx = rt ? JS_NewContext(rt) : NULL;
    if (!ctx) return 1;
    const char contracts[] =
        "(()=>{const ch=(i)=>String.fromCharCode(97+i%26);"
        "let s='';for(let i=0;i<6000;i++)s+=ch(i);"
        "if(s.length!==6000||s.slice(5198,5202)!=='yzab')return 1;"
        "let t='x'.repeat(700);const alias=t;t+=ch(1);"
        "if(alias.length!==700||t.length!==701||t[700]!=='b')return 2;"
        "let u='y'.repeat(900);let v;v=(u+=ch(2));u+=ch(3);"
        "if(v.length!==901||u.length!==902||v[900]!=='c')return 3;"
        "let w='z'.repeat(800);w+=String.fromCharCode(0x20ac);w+=ch(0);"
        "if(w.length!==802||w.charCodeAt(800)!==0x20ac||w[801]!=='a')return 4;"
        "let k='k'.repeat(600);const o={};o[k]=1;k+=ch(4);"
        "if(o['k'.repeat(600)]!==1||k.length!==601||o[k]!==undefined)return 5;"
        "let n='n'.repeat(600);const f=()=>n;n+=ch(5);"
        "if(f().length!==601)return 6;"
        "return 0})()";
    BudgetQuickJSActivity before, after;
    budget_quickjs_pool_activity(pool, &before);
    JSValue check = JS_Eval(ctx, contracts, sizeof(contracts) - 1,
                            "<string-append>", 0);
    budget_quickjs_pool_activity(pool, &after);
    int32_t code = -1;
    if (JS_IsException(check) || JS_ToInt32(ctx, &code, check) != 0)
        code = -1;
    JS_FreeValue(ctx, check);
    /* 6,000 single-character appends: a few dozen class steps, not one
       allocation per append past 512 characters. Shipping PSP builds keep
       no activity counters (both snapshots are zero). */
    uint64_t calls = (after.allocation_calls + after.reallocation_calls)
        - (before.allocation_calls + before.reallocation_calls);
    int okay = code == 0 && calls < 400;
    if (!okay) fprintf(stderr, "string append: code=%d allocations=%llu\n",
                       code, (unsigned long long) calls);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    (void) budget_quickjs_pool_trim(pool, 0);
    okay = budget_quickjs_pool_destroy(pool) && budget.current == 0 && okay;
    return okay ? 0 : 1;
}

static int run_function_source_allocation_pressure(bool wide)
{
    Budget budget;
    budget_init(&budget, 2u * MIB);
    BudgetQuickJSPool *pool = budget_quickjs_pool_create(&budget);
    if (!pool) return 1;
    JSRuntime *rt = JS_NewRuntime2(budget_quickjs_pool_allocator(), pool);
    if (!rt) return 1;
    JS_SetMemoryLimit(rt, 1024u * 1024u);
    JSContext *ctx = JS_NewContext(rt);
    if (!ctx) return 1;
    const char prefix[] = "function sourceCopy(){/*";
    const char suffix[] = "*/return 42}";
    size_t length = sizeof(prefix)-1 + 180000 + sizeof(suffix)-1;
    char *source = malloc(length+1);
    if (!source) return 1;
    memcpy(source, prefix, sizeof(prefix)-1);
    memset(source+sizeof(prefix)-1, 'x', 180000);
    if (wide) memcpy(source+sizeof(prefix)-1, "\xe2\x82\xac", 3);
    memcpy(source+sizeof(prefix)-1+180000, suffix, sizeof(suffix));
    JSValue value = JS_Eval(ctx, source, length, "<source-copy-pressure>", 0);
    if (JS_IsException(value)) return 1;
    JS_FreeValue(ctx, value);
    JS_RunGC(rt);
    JSMemoryUsage usage;
    JS_ComputeMemoryUsage(rt, &usage);
    JS_SetMemoryLimit(rt, usage.malloc_size + 240000);
    JS_SetGCThreshold(rt, usage.malloc_size + 230000);
    const char copy[] =
        "for(let i=0;i<600;i++){const cycle={};cycle.self=cycle;}"
        "String(sourceCopy).length";
    value = JS_Eval(ctx, copy, sizeof(copy)-1, "<source-copy-call>", 0);
    int32_t number = 0;
    int okay = !JS_IsException(value) && !JS_ToInt32(ctx, &number, value)
        && number == (int32_t)(sizeof(prefix)-1+180000+strlen("*/return 42}")
                              - (wide ? 2 : 0));
    if (!okay) fprintf(stderr,"function source pressure: exception=%d length=%d\n",
                       JS_IsException(value), number);
    if (JS_IsException(value)) {
        JSValue exception = JS_GetException(ctx);
        JS_FreeValue(ctx, exception);
    }
    JS_FreeValue(ctx, value);
    free(source);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    (void)budget_quickjs_pool_trim(pool, 0);
    okay = budget_quickjs_pool_destroy(pool) && budget.current == 0 && okay;
    return okay ? 0 : 1;
}

static int run_small_child_source_mode(unsigned mode)
{
    Budget budget;
    budget_init(&budget, 4u * MIB);
    BudgetQuickJSPool *pool = budget_quickjs_pool_create(&budget);
    JSRuntime *rt = pool ? JS_NewRuntime2(budget_quickjs_pool_allocator(), pool) : NULL;
    JSContext *ctx = rt ? JS_NewContext(rt) : NULL;
    if (!ctx) return 1;
    JS_SetMaxStackSize(rt, test_stack_limit());
    JS_SetLazyFunctionThreshold(rt, mode & 1 ? 512 : 0);
    JSMemoryUsage before, after;
    JS_RunGC(rt);
    JS_ComputeMemoryUsage(rt, &before);
    const char prefix[] = "(function outer(){const n=42;/*";
    const char suffix[] = "*/return function child(){return n}})";
    size_t padding = 128u * 1024u;
    size_t length = sizeof(prefix) - 1 + padding + sizeof(suffix) - 1;
    char *source = malloc(length + 1);
    if (!source) return 1;
    memcpy(source, prefix, sizeof(prefix) - 1);
    memset(source + sizeof(prefix) - 1, 'x', padding);
    memcpy(source + sizeof(prefix) - 1 + padding, suffix, sizeof(suffix));
    JSValue compiled = JS_Eval(ctx, source, length, "<small-child-source>",
                              JS_EVAL_FLAG_COMPILE_ONLY);
    if (mode & 2) {
        size_t size = 0;
        uint8_t *bytes = JS_WriteObject(ctx, &size, compiled, JS_WRITE_OBJ_BYTECODE);
        JS_FreeValue(ctx, compiled);
        compiled = bytes ? JS_ReadObject(ctx, bytes, size, JS_READ_OBJ_BYTECODE) : JS_EXCEPTION;
        js_free(ctx, bytes);
    }
    JSValue parent = JS_IsException(compiled) ? JS_EXCEPTION : JS_EvalFunction(ctx, compiled);
    JSValue child = JS_IsException(parent) ? JS_EXCEPTION
        : JS_Call(ctx, parent, JS_UNDEFINED, 0, NULL);
    JS_FreeValue(ctx, parent);
    bool okay = !JS_IsException(child);
    JS_RunGC(rt);
    JS_ComputeMemoryUsage(rt, &after);
    okay = okay && after.memory_used_size - before.memory_used_size < 32768;
    const char *text = JS_ToCString(ctx, child);
    okay = okay && text && strcmp(text, "function child(){return n}") == 0;
    JS_FreeCString(ctx, text);
    JSValue result = JS_Call(ctx, child, JS_UNDEFINED, 0, NULL);
    int32_t answer = 0;
    okay = okay && !JS_IsException(result) && JS_ToInt32(ctx, &answer, result) == 0 && answer == 42;
    JS_FreeValue(ctx, result);
    JS_FreeValue(ctx, child);
    free(source);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    (void)budget_quickjs_pool_trim(pool, 0);
    okay = budget_quickjs_pool_destroy(pool) && budget.current == 0 && okay;
    if (!okay) fprintf(stderr, "small child retained its large source owner: before=%lld after=%lld\n",
        (long long)before.memory_used_size, (long long)after.memory_used_size);
    return okay ? 0 : 1;
}

static int run_small_child_source_lifetime(void)
{
    for (unsigned mode = 0; mode < 4; mode++)
        if (run_small_child_source_mode(mode)) return 1;
    return 0;
}

static int run_source_snapshot_sharing(void)
{
    Budget budget;
    budget_init(&budget, 4u * MIB);
    BudgetQuickJSPool *pool = budget_quickjs_pool_create(&budget);
    if (!pool) return 1;
    JSRuntime *rt = JS_NewRuntime2(budget_quickjs_pool_allocator(), pool);
    if (!rt) return 1;
    JS_SetMaxStackSize(rt, test_stack_limit());
    JSContext *ctx = JS_NewContext(rt);
    if (!ctx) return 1;
    const char prefix[] = "function snapshotOwner(){function child(){return 42}/*";
    const char suffix[] = "*/return child}";
    size_t length = sizeof(prefix)-1 + 65536 + sizeof(suffix)-1;
    char *source = malloc(length + 1);
    if (!source) return 1;
    memcpy(source, prefix, sizeof(prefix)-1);
    memset(source + sizeof(prefix)-1, 'x', 65536);
    memcpy(source + sizeof(prefix)-1 + 65536, suffix, sizeof(suffix));
    int okay = 1;
    for (unsigned order = 0; order < 2 && okay; ++order) {
        JS_SetMemoryLimit(rt, 2u * MIB);
        JSValue value = JS_Eval(ctx, source, length, "<snapshot-owner>", 0);
        okay = !JS_IsException(value);
        JS_FreeValue(ctx, value);
        JS_RunGC(rt);
        JSMemoryUsage usage;
        JS_ComputeMemoryUsage(rt, &usage);
        JS_SetMemoryLimit(rt, usage.malloc_size + 16u * 1024u);
        const char snapshot[] = "String(snapshotOwner)";
        value = JS_Eval(ctx, snapshot, sizeof(snapshot)-1, "<shared-snapshot>", 0);
        okay = okay && !JS_IsException(value);
        JS_SetMemoryLimit(rt, 2u * MIB);
        /* Atomization must not allow concatenation or source teardown to
           modify/free the backing registered in the runtime's atom table. */
        JSAtom atom = okay ? JS_ValueToAtom(ctx, value) : JS_ATOM_NULL;
        JSValue global = JS_GetGlobalObject(ctx);
        if (order == 0)
            JS_SetPropertyStr(ctx, global, "snapshotOwner", JS_UNDEFINED);
        JS_RunGC(rt);
        const char *text = okay ? JS_ToCString(ctx, value) : NULL;
        okay = okay && atom != JS_ATOM_NULL && text && strcmp(text, source) == 0;
        JS_FreeCString(ctx, text);
        JS_FreeValue(ctx, value);
        JS_FreeAtom(ctx, atom);
        if (order == 1) {
            const char call[] = "snapshotOwner()()===42";
            value = JS_Eval(ctx, call, sizeof(call)-1, "<source-after-snapshot>", 0);
            okay = okay && !JS_IsException(value) && JS_ToBool(ctx, value) == 1;
            JS_FreeValue(ctx, value);
            JS_SetPropertyStr(ctx, global, "snapshotOwner", JS_UNDEFINED);
        }
        JS_FreeValue(ctx, global);
        JS_RunGC(rt);
    }
    const char semantics[] =
        "(()=>{let calls=0;const o={[Symbol.toPrimitive](hint){"
        "if(hint!=='string')throw Error('hint');calls++;return 'x'.repeat(12000)}};"
        "if(String(o).length!==12000||calls!==1||new String(o).valueOf().length!==12000"
        "||calls!==2||String(Symbol('x'))!=='Symbol(x)')return false;"
        "try{String({[Symbol.toPrimitive](){return Symbol()}});return false}catch(e){"
        "return e instanceof TypeError}})()";
    JSValue value = JS_Eval(ctx, semantics, sizeof(semantics)-1, "<string-coercion>", 0);
    okay = okay && !JS_IsException(value) && JS_ToBool(ctx, value) == 1;
    JS_FreeValue(ctx, value);
    const char unicode_chunks[] =
        "(()=>{const text='function chunked(){/*'+'x'.repeat(4070)+'\\u20ac'"
        "+'y'.repeat(4094)+'\\ud83d\\ude80'+'z'.repeat(8192)+'*/return 7}';"
        "const f=eval('('+text+')');return String(f)===text&&f()===7})()";
    value = JS_Eval(ctx, unicode_chunks, sizeof(unicode_chunks)-1, "<source-chunks>", 0);
    okay = okay && !JS_IsException(value) && JS_ToBool(ctx, value) == 1;
    JS_FreeValue(ctx, value);
    free(source);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    (void)budget_quickjs_pool_trim(pool, 0);
    okay = budget_quickjs_pool_destroy(pool) && budget.current == 0 && okay;
    if (!okay) fprintf(stderr, "shared source snapshot failed\n");
    return okay ? 0 : 1;
}

static int run_source_span_snapshot(void)
{
    Budget budget;
    budget_init(&budget, 8u * MIB);
    BudgetQuickJSPool *pool = budget_quickjs_pool_create(&budget);
    if (!pool) return 1;
    JSRuntime *rt = JS_NewRuntime2(budget_quickjs_pool_allocator(), pool);
    if (!rt) return 1;
    JS_SetMaxStackSize(rt, test_stack_limit());
    JSContext *ctx = JS_NewContext(rt);
    if (!ctx) return 1;
    int okay = 1;
    for (unsigned order = 0; order < 4 && okay; ++order) {
        const char setup[] =
            "globalThis.expected='function child(){/*'+'x'.repeat(32768)"
            "+'\\u20ac\\ud83d\\ude80'+'y'.repeat(32768)+'*/return 42}';"
            "globalThis.factory=eval('(function outer(){/*\\u20ac*/'+expected+';return child})');"
            "globalThis.child=factory();globalThis.snap=null;";
        JSValue value = JS_Eval(ctx, setup, sizeof(setup)-1, "<source-span-setup>", 0);
        okay = !JS_IsException(value);
        JS_FreeValue(ctx, value);
        if (order >= 2) {
            /* No nested functions: the source has no shared owner until its
               first toString call, which must adopt rather than duplicate it. */
            const char standalone[] =
                "child=eval('('+expected+')');factory=()=>child";
            value = JS_Eval(ctx, standalone, sizeof(standalone)-1,
                "<standalone-source>", 0);
            okay = okay && !JS_IsException(value);
            JS_FreeValue(ctx, value);
        }
        JS_RunGC(rt);
        JSMemoryUsage usage;
        JS_ComputeMemoryUsage(rt, &usage);
        JS_SetMemoryLimit(rt, usage.malloc_size + 16u * 1024u);
        const char capture[] = "snap=String(child);snap.length===expected.length";
        value = JS_Eval(ctx, capture, sizeof(capture)-1, "<source-span-snapshot>", 0);
        okay = okay && !JS_IsException(value) && JS_ToBool(ctx, value) == 1;
        JS_FreeValue(ctx, value);
        JS_SetMemoryLimit(rt, 6u * MIB);
        const char release_first[] = "factory=null;child=null";
        if ((order & 1u) == 0) {
            value = JS_Eval(ctx, release_first, sizeof(release_first)-1, "<source-span-release>", 0);
            JS_FreeValue(ctx, value);
            JS_RunGC(rt);
        }
        const char check[] =
            "(()=>{if(snap!==expected||snap[9]!=='c'||snap.charCodeAt(9)!==99)return false;"
            "if(new Map([[snap,42]]).get(expected)!==42)return false;"
            "let joined=['(',snap,')'].join('');if(eval(joined)()!==42)return false;"
            "let rope=snap;const tail='z'.repeat(1024);for(let i=0;i<100;i++)rope=rope+tail;"
            "if(rope.length!==snap.length+102400)return false;"
            "if(rope.slice(0,snap.length)!==expected)return false;"
            "const o={[snap]:42};if(o[expected]!==42)return false;"
            "if(JSON.parse(JSON.stringify([snap]))[0]!==expected)return false;"
            "if(!/return 42/.test(snap)||String(snap).indexOf('child')!==9)return false;"
            "return eval(' '.repeat(140000)+'('+snap+')')()===42})()";
        value = JS_Eval(ctx, check, sizeof(check)-1, "<source-span-semantics>", 0);
        okay = okay && !JS_IsException(value) && JS_ToBool(ctx, value) == 1;
        JS_FreeValue(ctx, value);
        const char release[] = "snap=null;expected=null";
        value = JS_Eval(ctx, release, sizeof(release)-1, "<source-span-drop>", 0);
        JS_FreeValue(ctx, value);
        JS_RunGC(rt);
        if ((order & 1u) != 0) {
            const char call[] = "child()===42&&factory()()===42";
            value = JS_Eval(ctx, call, sizeof(call)-1, "<source-span-survives>", 0);
            okay = okay && !JS_IsException(value) && JS_ToBool(ctx, value) == 1;
            JS_FreeValue(ctx, value);
        }
        value = JS_Eval(ctx, release_first, sizeof(release_first)-1, "<source-span-final>", 0);
        JS_FreeValue(ctx, value);
        JS_RunGC(rt);
    }
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    (void)budget_quickjs_pool_trim(pool, 0);
    okay = budget_quickjs_pool_destroy(pool) && budget.current == 0 && okay;
    if (!okay) fprintf(stderr, "source span snapshot failed\n");
    return okay ? 0 : 1;
}

static int run_large_repeat_eval(void)
{
    static const char memory_source[] =
        "let local=40;eval(' '.repeat(1337331)+'local+2')";
    static const char semantic_source[] =
        "(()=>{let local=40;"
        "const direct=eval(' '.repeat(1337331)+'local+2');"
        "const tabs=eval(' \\t'.repeat(668666)+'40+2');"
        "const astral=eval(' '.repeat(1337331)+"
        "\"'\\ud83d\\ude00'.length\");"
        "let column=0;try{eval(' '.repeat(1337331)+'!')}"
        "catch(e){column=e.columnNumber}"
        "const repeated='ab'.repeat(70000);"
        "const newline=eval(' '.repeat(1337331)+'\\n7');"
        "const longLeaf='/*'.padEnd(9002,'x')+'*/21*2';"
        "const pollLeaf='/*'.padEnd(5002,'y')+'*/6*7';"
        "const longResult=eval(' '.repeat(1337331)+longLeaf);"
        "const pollResult=eval(' '.repeat(1337331)+pollLeaf);"
        "return [direct,tabs,astral,repeated.length,repeated.charAt(139999),"
        "newline,column,longResult,pollResult].join(',')})()";
    Budget budget;
    budget_init(&budget, 8u * MIB);
    BudgetQuickJSPool *pool = budget_quickjs_pool_create(&budget);
    if (pool == NULL) return 1;
    JSRuntime *runtime = JS_NewRuntime2(
        budget_quickjs_pool_allocator(), pool);
    if (runtime == NULL) return 1;

    /* The pre-fix implementation constructs and then linearizes a 1.3 MiB
       flat repeat result and cannot run this under 2.5 MiB. A balanced repeat
       rope plus prefix-aware eval stays well inside the same hard ceiling. */
    JS_SetMemoryLimit(runtime, 2560u * 1024u);
    JS_SetMaxStackSize(runtime, test_stack_limit());
    JSContext *context = JS_NewContext(runtime);
    if (context == NULL) return 1;
    JSValue value = JS_Eval(context, memory_source,
                            sizeof(memory_source) - 1u,
                            "<large-repeat-eval-memory>",
                            JS_EVAL_TYPE_GLOBAL);
    int32_t result = 0;
    if (JS_IsException(value) || JS_ToInt32(context, &result, value)
        || result != 42) {
        if (JS_IsException(value)) {
            JSValue exception = JS_GetException(context);
            const char *message = JS_ToCString(context, exception);
            fprintf(stderr, "repeat memory check: %s\n", message ? message : "exception");
            JS_FreeCString(context, message);
            JS_FreeValue(context, exception);
        } else {
            JS_FreeValue(context, value);
        }
        return 1;
    }
    JS_FreeValue(context, value);
#ifdef CONFIG_TILEFINCH_EVAL_ROPE_TEST
    {
        uint64_t physical_work = JS_GetEvalRopePhysicalWork(runtime);
        if (physical_work == 0 || physical_work >= 10000u) {
            fprintf(stderr, "repeat eval physical work: %llu\n",
                    (unsigned long long) physical_work);
            return 1;
        }
    }
#endif

    /* Large repeat remains an ordinary ECMAScript string. The compact eval
       path preserves direct-eval scope, does not discard a newline, and keeps
       the same one-based syntax-error column as the flat-string path. */
    JS_SetMemoryLimit(runtime, 6u * MIB);
    value = JS_Eval(context, semantic_source,
                    sizeof(semantic_source) - 1u,
                    "<large-repeat-eval-semantics>",
                    JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(value)) {
        JSValue exception = JS_GetException(context);
        const char *message = JS_ToCString(context, exception);
        fprintf(stderr, "repeat semantics check: %s\n", message ? message : "exception");
        JS_FreeCString(context, message);
        JS_FreeValue(context, exception);
        return 1;
    }
    const char *text = JS_ToCString(context, value);
    int okay = text != NULL
        && strcmp(text, "42,42,2,140000,b,7,1337333,42,42") == 0;
    if (!okay) fprintf(stderr, "repeat semantics result: %s\n", text ? text : "null");
    JS_FreeCString(context, text);
    JS_FreeValue(context, value);
    if (!okay) return 1;

    /* A hostile virtual prefix must not make native compaction scan toward
       the one-billion-code-unit string limit. The rope stays virtual, the
       bounded refusal is catchable, and the realm remains usable. */
    static const char bounded_source[] =
        "(()=>{const exact=eval(' '.repeat(4194304));"
        "let bounded=false;try{eval(' '.repeat(4194304)+'0')}"
        "catch(error){bounded=error instanceof RangeError;}"
        "return exact===undefined&&bounded&&eval('40+2')===42;})()";
    value = JS_Eval(context, bounded_source,
                    sizeof(bounded_source) - 1u,
                    "<bounded-repeat-eval-scan>",
                    JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(value) || JS_ToBool(context, value) != 1) {
        if (JS_IsException(value)) {
            JSValue exception = JS_GetException(context);
            JS_FreeValue(context, exception);
        } else {
            JS_FreeValue(context, value);
        }
        return 1;
    }
    JS_FreeValue(context, value);

    /* Cached subtree accounting remains a logical scan: it must continue to
       poll at the ordinary interval even though it no longer revisits every
       virtual character. An interrupted eval must not poison its runtime. */
    static const char prepare_interrupt_source[] =
        "globalThis.__repeatInterrupt="
        "' '.repeat(1337331)+'40+2'";
    value = JS_Eval(context, prepare_interrupt_source,
                    sizeof(prepare_interrupt_source) - 1u,
                    "<repeat-eval-interrupt-prepare>",
                    JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(value)) return 1;
    JS_FreeValue(context, value);
    RepeatEvalInterrupt interrupt = { .stop_after = 1u };
    JS_SetInterruptHandler(runtime, interrupt_repeat_eval, &interrupt);
    static const char interrupt_source[] =
        "eval(globalThis.__repeatInterrupt)";
    value = JS_Eval(context, interrupt_source,
                    sizeof(interrupt_source) - 1u,
                    "<repeat-eval-interrupt>", JS_EVAL_TYPE_GLOBAL);
    if (!JS_IsException(value) || interrupt.polls == 0) {
        JS_FreeValue(context, value);
        return 1;
    }
    JS_FreeValue(context, JS_GetException(context));
    JS_SetInterruptHandler(runtime, NULL, NULL);
    static const char after_interrupt_source[] = "40+2";
    value = JS_Eval(context, after_interrupt_source,
                    sizeof(after_interrupt_source) - 1u,
                    "<repeat-eval-after-interrupt>",
                    JS_EVAL_TYPE_GLOBAL);
    result = 0;
    if (JS_IsException(value) || JS_ToInt32(context, &result, value)
        || result != 42) {
        JS_FreeValue(context, value);
        return 1;
    }
    JS_FreeValue(context, value);
    JS_FreeContext(context);
    JS_FreeRuntime(runtime);
    (void) budget_quickjs_pool_trim(pool, 0);
    if (!budget_quickjs_pool_destroy(pool) || budget.current != 0)
        return 1;
    return okay ? 0 : 1;
}

static int run_compact_character_array(void)
{
    static const char memory_source[] =
        "(()=>{const n=617000;const chars=[];"
        "for(let i=0;i<n;i++)chars.push(String.fromCharCode((i*29+7)&255));"
        "const joined=chars.join('');"
        "return [joined.length,joined.charCodeAt(0),"
        "joined.charCodeAt(12345),joined.charCodeAt(n-1)].join(':')})()";
    static const char semantic_source[] =
        "(()=>{const n=128;const chars=[];"
        "for(let i=0;i<n;i++)chars.push(String.fromCharCode((i*29+7)&255));"
        "const joined=chars.join('');"
        "chars[3]='Z';if(chars[3]!=='Z')return 'set';"
        "delete chars[n-1];chars[n-1]=String.fromCharCode(202);"
        "if(chars.length!==n||chars[n-1].charCodeAt(0)!==202)return 'append';"
        "chars.length=64;chars.copyWithin(8,0,8);"
        "const copied=chars[8].charCodeAt(0)===7&&"
        "chars[15].charCodeAt(0)===210;"
        "const removed=chars.splice(4,2,'X','Y');"
        "chars.reverse();"
        "const applied=String.prototype.concat.apply('',chars.slice(0,4));"
        "Object.defineProperty(chars,'1',{value:'K',writable:true,"
        "enumerable:true,configurable:true});"
        "chars.push('wide');"
        "let sparse=[];sparse.unshift('9');sparse.length=70;"
        "sparse.fill('q',1,45);sparse.splice(23,4,'N');"
        "sparse.reverse();sparse.reverse();sparse.length=1;"
        "if(sparse.length!==1||Object.keys(sparse).join(',')!=='0'"
        "||sparse.join('')!=='9')return 'length-shrink';"
        "const copiedArray=[],copiedProto=Object.create(Array.prototype);"
        "copiedArray.length=3;Object.defineProperty(copiedProto,'1',{"
        "configurable:true,get(){delete copiedProto[1];copiedArray.length=0;"
        "copiedArray.push('a','b','c');return 'X'}});"
        "Object.setPrototypeOf(copiedArray,copiedProto);"
        "copiedArray.copyWithin(0,1,3);"
        "if(JSON.stringify(copiedArray)!=='[\"X\",\"c\",\"c\"]')"
        "return 'copy-within-transition';"
        "const preserved=joined.length===n&&joined.charCodeAt(3)===94;"
        "return [preserved?1:0,copied?1:0,removed[0].charCodeAt(0),"
        "removed[1].charCodeAt(0),applied.length,chars[1],"
        "chars[64],chars.length].join(':')})()";
    static const char ownership_source[] =
        "(()=>{let atomChars=[];for(let i=0;i<96;i++)"
        "atomChars.push(String.fromCharCode(65+i%26));"
        "let atomString=atomChars.join('');const atomLength=atomString.length,"
        "atomFirst=atomString.charCodeAt(0),holder={};"
        "holder[atomString]=17;atomString=null;"
        "for(let i=0;i<96;i++)atomChars.push(String.fromCharCode(97+i%26));"
        "atomChars.length=40;atomChars.push('q');"
        "const retainedKey=Object.keys(holder)[0],atomSafe="
        "holder[retainedKey]===17&&retainedKey.length===atomLength"
        "&&retainedKey.charCodeAt(0)===atomFirst;"
        "let wide=[];for(let i=0;i<48;i++)wide.push('a');"
        "wide[7]='Ā';const wideSafe=wide[7]==='Ā'&&wide.length===48;"
        "let astral=[];for(let i=0;i<48;i++)astral.push('b');"
        "astral[9]='😀';const astralSafe=astral[9]==='😀'&&astral.length===48;"
        "let shared=[];for(let i=0;i<128;i++)shared.push('c');"
        "const beforeGrowth=shared.join('');for(let i=0;i<160;i++)shared.push('d');"
        "const afterGrowth=shared.join('');shared.length=8;"
        "const cowSafe=beforeGrowth.length===128&&beforeGrowth[127]==='c'"
        "&&afterGrowth.length===288&&afterGrowth[287]==='d'"
        "&&shared.length===8&&shared.join('')==='cccccccc';"
        "let arrayFirst=[];for(let i=0;i<32;i++)arrayFirst.push('e');"
        "const survivesArray=arrayFirst.join('');arrayFirst=null;"
        "const arrayFirstSafe=survivesArray==='e'.repeat(32);"
        "let stringFirst=[];for(let i=0;i<32;i++)stringFirst.push('f');"
        "let released=stringFirst.join('');released=null;stringFirst.push('g');"
        "const stringFirstSafe=stringFirst.length===33"
        "&&stringFirst[32]==='g';"
        "return [atomSafe,wideSafe,astralSafe,cowSafe,arrayFirstSafe,"
        "stringFirstSafe].map(Number).join(':')})()";
    static const char byte_memory_source[] =
        "(()=>{const n=617000,bytes=[];"
        "for(let i=0;i<n;i++)bytes.push((i*29+7)&255);"
        "return [bytes.length,bytes[0],bytes[12345],bytes[n-1]]"
        ".join(':')})()";
    static const char byte_semantic_source[] =
        "(()=>{const bytes=[];for(let i=0;i<128;i++)bytes.push((i*29+7)&255);"
        "if(bytes[3]!==94)return 'get';bytes[3]=90;"
        "delete bytes[127];bytes[127]=202;bytes.length=64;"
        "bytes.copyWithin(8,0,8);const copied=bytes[8]===7&&bytes[15]===210;"
        "const removed=bytes.splice(4,2,88,89);bytes.reverse();"
        "Object.defineProperty(bytes,'1',{value:75,writable:true,"
        "enumerable:true,configurable:true});bytes.push(300);"
        "const deopt=bytes[64]===300;bytes.push('wide');"
        "const json=JSON.stringify(bytes.slice(-3));"
        "return [copied?1:0,removed[0],removed[1],bytes[1],deopt?1:0,"
        "json,bytes.length].join(':')})()";
    static const char byte_repack_setup_source[] =
        "globalThis.byteRepackProbe=[];"
        "for(let i=0;i<256;i++)byteRepackProbe.push((i*29+7)&255);"
        "byteRepackProbe[0]={temporary:true};byteRepackProbe[0]=65;";
    static const char byte_repack_memory_source[] =
        "(()=>{const n=120000,bytes=byteRepackProbe;"
        "for(let i=256;i<n;i++)bytes.push((i*29+7)&255);"
        "return [bytes.length,bytes[0],bytes[12345],bytes[n-1]]"
        ".join(':')})()";
    static const char byte_deopt_limit_source[] =
        "(()=>{const bytes=[];for(let i=0;i<200000;i++)bytes.push(i&255);"
        "try{bytes[0]={temporary:true};return 'accepted'}catch(error){"
        "return [error.name,bytes.length,bytes[0]].join(':')}})()";
    static const char capacity_repack_source[] =
        "(()=>{globalThis.capacityRepack=Array(70000).fill(65);"
        "capacityRepack.push(66,67,68);return [capacityRepack.length,"
        "capacityRepack[0],capacityRepack[70000],capacityRepack[70002]]"
        ".join(':')})()";
    static const char signed_byte_memory_source[] =
        "(()=>{const n=617000,bytes=[];"
        "for(let i=0;i<n;i++)bytes.push(((i*29+7)&255)-128);"
        "return [bytes.length,bytes[0],bytes[12345],bytes[n-1]]"
        ".join(':')})()";
    static const char signed_byte_semantic_source[] =
        "(()=>{const bytes=[];for(let i=0;i<128;i++)bytes.push(i-128);"
        "if(bytes[3]!==-125)return 'get';bytes[3]=-90;"
        "delete bytes[127];bytes[127]=-5;bytes.length=64;"
        "bytes.copyWithin(8,0,8);const copied=bytes[8]===-128&&bytes[15]===-121;"
        "const removed=bytes.splice(4,2,-88,-89);bytes.reverse();"
        "Object.defineProperty(bytes,'1',{value:-75,writable:true,"
        "enumerable:true,configurable:true});"
        "const deopt=[];deopt.push(-1);deopt.push(-2);deopt.push(128);"
        "return [copied?1:0,removed[0],removed[1],bytes[1],bytes.length,"
        "deopt.join(':')==='-1:-2:128'?1:0].join(':')})()";
    static const char short_memory_source[] =
        "(()=>{const n=617000,values=[];"
        "for(let i=0;i<n;i++)values.push(((i*29+7)&255)-(i&1?128:0));"
        "return [values.length,values[0],values[12345],values[n-1]]"
        ".join(':')})()";
    static const char short_semantic_source[] =
        "(()=>{const values=[];values.push(-1);values.push(200);"
        "for(let i=2;i<128;i++)values.push((i&1)?i-128:i+128);"
        "if(values[0]!==-1||values[1]!==200||values[2]!==130)return 'get';"
        "values[3]=-300;delete values[127];values[127]=255;values.length=64;"
        "values.copyWithin(8,0,8);const copied=values[8]===-1&&values[9]===200;"
        "const removed=values.splice(4,2,-1000,1000);values.reverse();"
        "Object.defineProperty(values,'1',{value:-200,writable:true,"
        "enumerable:true,configurable:true});values.push(40000);"
        "return [copied?1:0,removed[0],removed[1],values[1],"
        "values[64],values.length].join(':')})()";
    Budget budget;
    budget_init(&budget, 8u * MIB);
    if (setenv("TILEFINCH_JS_ARRAY_CAP_KB", "1280", 1) != 0) return 1;
    BudgetQuickJSPool *pool = budget_quickjs_pool_create(&budget);
    if (pool == NULL) {
        unsetenv("TILEFINCH_JS_ARRAY_CAP_KB");
        return 1;
    }
    JSRuntime *runtime = JS_NewRuntime2(
        budget_quickjs_pool_allocator(), pool);
    if (runtime == NULL) {
        unsetenv("TILEFINCH_JS_ARRAY_CAP_KB");
        return 1;
    }

    /* The response decoder used by large challenge scripts builds a dense
       character array before joining it. Normal JSValue storage exceeds this
       ceiling, while the bounded compact representation retains ordinary
       Array semantics and deoptimizes before unsupported mutations. */
    JS_SetMemoryLimit(runtime, 2u * MIB);
    JS_SetMaxStackSize(runtime, test_stack_limit());
    JSContext *context = JS_NewContext(runtime);
    if (context == NULL) {
        unsetenv("TILEFINCH_JS_ARRAY_CAP_KB");
        return 1;
    }
    int okay = 0;
    JSValue value = JS_Eval(context, memory_source,
                            sizeof(memory_source) - 1u,
                            "<compact-character-array-memory>",
                            JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(value)) {
        JSValue exception = JS_GetException(context);
        const char *message = JS_ToCString(context, exception);
        fprintf(stderr, "compact character-array memory exception: %s\n",
                message != NULL ? message : "<unprintable>");
        JS_FreeCString(context, message);
        JS_FreeValue(context, exception);
        goto cleanup;
    }
    const char *text = JS_ToCString(context, value);
    if (text == NULL || strcmp(text, "617000:7:124:114") != 0) {
        fprintf(stderr, "compact character-array memory result: %s\n",
                text != NULL ? text : "<unprintable>");
        JS_FreeCString(context, text);
        JS_FreeValue(context, value);
        goto cleanup;
    }
    JS_FreeCString(context, text);
    JS_FreeValue(context, value);

    value = JS_Eval(context, semantic_source,
                    sizeof(semantic_source) - 1u,
                    "<compact-character-array-semantics>",
                    JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(value)) {
        JSValue exception = JS_GetException(context);
        const char *message = JS_ToCString(context, exception);
        fprintf(stderr, "compact character-array semantic exception: %s\n",
                message != NULL ? message : "<unprintable>");
        JS_FreeCString(context, message);
        JS_FreeValue(context, exception);
        goto cleanup;
    }
    text = JS_ToCString(context, value);
    okay = text != NULL
        && strcmp(text, "1:1:123:152:4:K:wide:65") == 0;
    if (!okay)
        fprintf(stderr, "compact character-array semantic result: %s\n",
                text != NULL ? text : "<unprintable>");
    JS_FreeCString(context, text);
    JS_FreeValue(context, value);

    value = JS_Eval(context, ownership_source,
                    sizeof(ownership_source) - 1u,
                    "<compact-character-array-ownership>",
                    JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(value)) {
        JSValue exception = JS_GetException(context);
        const char *message = JS_ToCString(context, exception);
        fprintf(stderr, "compact character-array ownership exception: %s\n",
                message != NULL ? message : "<unprintable>");
        JS_FreeCString(context, message);
        JS_FreeValue(context, exception);
        goto cleanup;
    }
    text = JS_ToCString(context, value);
    bool ownership_ok = text != NULL
        && strcmp(text, "1:1:1:1:1:1") == 0;
    if (!ownership_ok)
        fprintf(stderr, "compact character-array ownership result: %s\n",
                text != NULL ? text : "<unprintable>");
    okay = okay && ownership_ok;
    JS_FreeCString(context, text);
    JS_FreeValue(context, value);

    value = JS_Eval(context, byte_memory_source,
                    sizeof(byte_memory_source) - 1u,
                    "<compact-byte-array-memory>",
                    JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(value)) {
        JSValue exception = JS_GetException(context);
        const char *message = JS_ToCString(context, exception);
        fprintf(stderr, "compact byte-array memory exception: %s\n",
                message != NULL ? message : "<unprintable>");
        JS_FreeCString(context, message);
        JS_FreeValue(context, exception);
        goto cleanup;
    }
    text = JS_ToCString(context, value);
    bool byte_memory_ok = text != NULL
        && strcmp(text, "617000:7:124:114") == 0;
    if (!byte_memory_ok)
        fprintf(stderr, "compact byte-array memory result: %s\n",
                text != NULL ? text : "<unprintable>");
    JS_FreeCString(context, text);
    JS_FreeValue(context, value);

    value = JS_Eval(context, byte_semantic_source,
                    sizeof(byte_semantic_source) - 1u,
                    "<compact-byte-array-semantics>",
                    JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(value)) {
        JSValue exception = JS_GetException(context);
        const char *message = JS_ToCString(context, exception);
        fprintf(stderr, "compact byte-array semantic exception: %s\n",
                message != NULL ? message : "<unprintable>");
        JS_FreeCString(context, message);
        JS_FreeValue(context, exception);
        goto cleanup;
    }
    text = JS_ToCString(context, value);
    bool byte_semantic_ok = text != NULL
        && strcmp(text, "1:123:152:75:1:[7,300,\"wide\"]:66") == 0;
    if (!byte_semantic_ok)
        fprintf(stderr, "compact byte-array semantic result: %s\n",
                text != NULL ? text : "<unprintable>");
    okay = okay && byte_memory_ok && byte_semantic_ok;
    JS_FreeCString(context, text);
    JS_FreeValue(context, value);

    value = JS_Eval(context, byte_repack_setup_source,
                    sizeof(byte_repack_setup_source) - 1u,
                    "<compact-byte-array-repack-setup>",
                    JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(value)) {
        JS_FreeValue(context, JS_GetException(context));
        okay = 0;
        goto cleanup;
    }
    JS_FreeValue(context, value);
    JSValue global = JS_GetGlobalObject(context);
    JSValue repacked_array = JS_GetPropertyStr(
        context, global, "byteRepackProbe");
    uint32_t generic_capacity = JS_GetFastArrayCapacityForTest(repacked_array);
    JS_FreeValue(context, repacked_array);
    JS_FreeValue(context, global);
    if (generic_capacity == 0) {
        fprintf(stderr, "compact byte-array did not deoptimize to fast storage\n");
        okay = 0;
        goto cleanup;
    }

    value = JS_Eval(context, byte_repack_memory_source,
                    sizeof(byte_repack_memory_source) - 1u,
                    "<compact-byte-array-repack>",
                    JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(value)) {
        JSValue exception = JS_GetException(context);
        const char *message = JS_ToCString(context, exception);
        fprintf(stderr, "compact byte-array repack exception: %s\n",
                message != NULL ? message : "<unprintable>");
        JS_FreeCString(context, message);
        JS_FreeValue(context, exception);
        okay = 0;
        goto cleanup;
    }
    text = JS_ToCString(context, value);
    bool byte_repack_ok = text != NULL
        && strcmp(text, "120000:65:124:170") == 0;
    global = JS_GetGlobalObject(context);
    repacked_array = JS_GetPropertyStr(
        context, global, "byteRepackProbe");
    byte_repack_ok = byte_repack_ok
        && JS_GetFastArrayCapacityForTest(repacked_array) == 0;
    (void)JS_SetPropertyStr(context, global, "byteRepackProbe",
                            JS_UNDEFINED);
    JS_FreeValue(context, repacked_array);
    JS_FreeValue(context, global);
    if (!byte_repack_ok)
        fprintf(stderr, "compact byte-array repack result: %s\n",
                text != NULL ? text : "<unprintable>");
    okay = okay && byte_repack_ok;
    JS_FreeCString(context, text);
    JS_FreeValue(context, value);

    value = JS_Eval(context, byte_deopt_limit_source,
                    sizeof(byte_deopt_limit_source) - 1u,
                    "<compact-byte-array-deopt-limit>",
                    JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(value)) {
        JS_FreeValue(context, JS_GetException(context));
        okay = 0;
        goto cleanup;
    }
    text = JS_ToCString(context, value);
    bool byte_deopt_limit_ok = text != NULL
        && strcmp(text, "RangeError:200000:0") == 0;
    if (!byte_deopt_limit_ok)
        fprintf(stderr, "compact byte-array deopt limit result: %s\n",
                text != NULL ? text : "<unprintable>");
    okay = okay && byte_deopt_limit_ok;
    JS_FreeCString(context, text);
    JS_FreeValue(context, value);

    value = JS_Eval(context, capacity_repack_source,
                    sizeof(capacity_repack_source) - 1u,
                    "<compact-byte-array-capacity-repack>",
                    JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(value)) {
        JS_FreeValue(context, JS_GetException(context));
        okay = 0;
        goto cleanup;
    }
    text = JS_ToCString(context, value);
    global = JS_GetGlobalObject(context);
    JSValue capacity_repacked = JS_GetPropertyStr(
        context, global, "capacityRepack");
    bool capacity_repack_ok = text != NULL
        && strcmp(text, "70003:65:66:68") == 0
        && JS_GetFastArrayCapacityForTest(capacity_repacked) == 0;
    (void)JS_SetPropertyStr(context, global, "capacityRepack", JS_UNDEFINED);
    JS_FreeValue(context, capacity_repacked);
    JS_FreeValue(context, global);
    if (!capacity_repack_ok)
        fprintf(stderr, "compact capacity repack result: %s\n",
                text != NULL ? text : "<unprintable>");
    okay = okay && capacity_repack_ok;
    JS_FreeCString(context, text);
    JS_FreeValue(context, value);

    value = JS_Eval(context, signed_byte_memory_source,
                    sizeof(signed_byte_memory_source) - 1u,
                    "<compact-signed-byte-array-memory>",
                    JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(value)) {
        JSValue exception = JS_GetException(context);
        const char *message = JS_ToCString(context, exception);
        fprintf(stderr, "compact signed-byte-array memory exception: %s\n",
                message != NULL ? message : "<unprintable>");
        JS_FreeCString(context, message);
        JS_FreeValue(context, exception);
        goto cleanup;
    }
    text = JS_ToCString(context, value);
    bool signed_byte_memory_ok = text != NULL
        && strcmp(text, "617000:-121:-4:-14") == 0;
    if (!signed_byte_memory_ok)
        fprintf(stderr, "compact signed-byte-array memory result: %s\n",
                text != NULL ? text : "<unprintable>");
    JS_FreeCString(context, text);
    JS_FreeValue(context, value);

    value = JS_Eval(context, signed_byte_semantic_source,
                    sizeof(signed_byte_semantic_source) - 1u,
                    "<compact-signed-byte-array-semantics>",
                    JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(value)) {
        JSValue exception = JS_GetException(context);
        const char *message = JS_ToCString(context, exception);
        fprintf(stderr, "compact signed-byte-array semantic exception: %s\n",
                message != NULL ? message : "<unprintable>");
        JS_FreeCString(context, message);
        JS_FreeValue(context, exception);
        goto cleanup;
    }
    text = JS_ToCString(context, value);
    bool signed_byte_semantic_ok = text != NULL
        && strcmp(text, "1:-124:-123:-75:64:1") == 0;
    if (!signed_byte_semantic_ok)
        fprintf(stderr, "compact signed-byte-array semantic result: %s\n",
                text != NULL ? text : "<unprintable>");
    okay = okay && signed_byte_memory_ok && signed_byte_semantic_ok;
    JS_FreeCString(context, text);
    JS_FreeValue(context, value);

    value = JS_Eval(context, short_memory_source,
                    sizeof(short_memory_source) - 1u,
                    "<compact-short-array-memory>",
                    JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(value)) {
        JSValue exception = JS_GetException(context);
        const char *message = JS_ToCString(context, exception);
        fprintf(stderr, "compact short-array memory exception: %s\n",
                message != NULL ? message : "<unprintable>");
        JS_FreeCString(context, message);
        JS_FreeValue(context, exception);
        goto cleanup;
    }
    text = JS_ToCString(context, value);
    bool short_memory_ok = text != NULL
        && strcmp(text, "617000:7:-4:-14") == 0;
    if (!short_memory_ok)
        fprintf(stderr, "compact short-array memory result: %s\n",
                text != NULL ? text : "<unprintable>");
    JS_FreeCString(context, text);
    JS_FreeValue(context, value);

    value = JS_Eval(context, short_semantic_source,
                    sizeof(short_semantic_source) - 1u,
                    "<compact-short-array-semantics>",
                    JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(value)) {
        JSValue exception = JS_GetException(context);
        const char *message = JS_ToCString(context, exception);
        fprintf(stderr, "compact short-array semantic exception: %s\n",
                message != NULL ? message : "<unprintable>");
        JS_FreeCString(context, message);
        JS_FreeValue(context, exception);
        goto cleanup;
    }
    text = JS_ToCString(context, value);
    bool short_semantic_ok = text != NULL
        && strcmp(text, "1:132:-123:-200:40000:65") == 0;
    if (!short_semantic_ok)
        fprintf(stderr, "compact short-array semantic result: %s\n",
                text != NULL ? text : "<unprintable>");
    okay = okay && short_memory_ok && short_semantic_ok;
    JS_FreeCString(context, text);
    JS_FreeValue(context, value);

cleanup:
    unsetenv("TILEFINCH_JS_ARRAY_CAP_KB");
    JS_FreeContext(context);
    JS_FreeRuntime(runtime);
    (void) budget_quickjs_pool_trim(pool, 0);
    if (!budget_quickjs_pool_destroy(pool) || budget.current != 0)
        return 1;
    return okay ? 0 : 1;
}

static int run_native_string_gc_headroom(void)
{
    Budget budget;
    budget_init(&budget, 8u * MIB);
    BudgetQuickJSPool *pool = budget_quickjs_pool_create(&budget);
    if (pool == NULL) return 1;
    JSRuntime *runtime = JS_NewRuntime2(
        budget_quickjs_pool_allocator(), pool);
    if (runtime == NULL) return 1;
    JS_SetMemoryLimit(runtime, 4u * MIB);
    JS_SetMaxStackSize(runtime, test_stack_limit());
    JS_SetGCThreshold(runtime, SIZE_MAX);
    JSContext *context = JS_NewContext(runtime);
    if (context == NULL) return 1;

    static const char cycles_source[] =
        "(()=>{for(let i=0;i<12000;i++){const a={},b={};"
        "a.peer=b;b.peer=a}})()";
    JSValue value = JS_Eval(context, cycles_source,
                            sizeof(cycles_source) - 1u,
                            "<native-string-gc-headroom>",
                            JS_EVAL_TYPE_GLOBAL);
    int okay = !JS_IsException(value);
    JS_FreeValue(context, value);
    JSMemoryUsage usage;
    JS_ComputeMemoryUsage(runtime, &usage);
    JS_SetMemoryLimit(runtime, (size_t)usage.malloc_size + 64u * 1024u);
    JS_SetGCThreshold(runtime, 0u);
    uint64_t gc_before = JS_GetGCRunCount(runtime);
    uint8_t *storage = NULL;
    value = JS_NewStringLenLatin1UninitializedPortable(
        context, 512u * 1024u, &storage);
    uint64_t gc_delta = JS_GetGCRunCount(runtime) - gc_before;
    okay &= !JS_IsException(value) && storage != NULL && gc_delta != 0u;
    if (!JS_IsException(value) && storage != NULL) {
        storage[0] = 7u;
        storage[512u * 1024u - 1u] = 11u;
    }
    JS_FreeValue(context, value);
    JS_SetMemoryLimit(runtime, 4u * MIB);
    JS_FreeContext(context);
    JS_FreeRuntime(runtime);
    (void)budget_quickjs_pool_trim(pool, 0);
    okay &= budget_quickjs_pool_destroy(pool) && budget.current == 0;
    if (!okay)
        fprintf(stderr, "native string GC headroom failed gc-runs=%llu\n",
                (unsigned long long)gc_delta);
    return okay ? 0 : 1;
}

static int run_optional_numeric_repack_refusal(void)
{
    Budget budget;
    budget_init(&budget, 8u * MIB);
    BudgetQuickJSPool *pool = budget_quickjs_pool_create(&budget);
    if (pool == NULL) return 1;
    JSRuntime *runtime = JS_NewRuntime2(
        budget_quickjs_pool_allocator(), pool);
    if (runtime == NULL) return 1;
    JS_SetMemoryLimit(runtime, 4u * MIB);
    JS_SetMaxStackSize(runtime, test_stack_limit());
    JS_SetGCThreshold(runtime, SIZE_MAX);
    JSContext *context = JS_NewContext(runtime);
    if (context == NULL) return 1;

    static const char prepare[] =
        "(()=>{const a=Array(8192).fill(40000);"
        "for(let i=0;i<4096;i++)a[i]=65;a.length=4096;return a})()";
    int okay = 1;
    for (unsigned use_push = 0; use_push < 2; use_push++) {
        JSValue array = JS_Eval(context, prepare, sizeof(prepare) - 1u,
                                "<optional-repack-refusal>",
                                JS_EVAL_TYPE_GLOBAL);
        JSValue push = JS_IsException(array) ? JS_UNDEFINED
            : JS_GetPropertyStr(context, array, "push");
        uint32_t capacity = JS_IsException(array) ? 0u
            : JS_GetFastArrayCapacityForTest(array);
        bool case_ok = !JS_IsException(array) && JS_IsFunction(context, push)
            && capacity >= 4098u;

        JS_RunGC(runtime);
        JS_SetMemoryLimit(runtime, 1u);
        int append_result = -1;
        JSValue call_result = JS_UNDEFINED;
        if (case_ok && use_push) {
            JSValue arguments[2] = {
                JS_NewInt32(context, 66), JS_NewInt32(context, 67)
            };
            call_result = JS_Call(context, push, array, 2, arguments);
            append_result = JS_IsException(call_result) ? -1 : 0;
        } else if (case_ok) {
            append_result = JS_SetPropertyUint32(
                context, array, 4096u, JS_NewInt32(context, 66));
        }
        bool had_exception = JS_HasException(context);
        JS_SetMemoryLimit(runtime, 4u * MIB);
        if (had_exception)
            JS_FreeValue(context, JS_GetException(context));
        case_ok &= append_result >= 0 && !had_exception;
        JS_FreeValue(context, call_result);

        JSValue length_value = JS_GetPropertyStr(context, array, "length");
        JSValue first_appended = JS_GetPropertyUint32(context, array, 4096u);
        JSValue second_appended = use_push
            ? JS_GetPropertyUint32(context, array, 4097u) : JS_UNDEFINED;
        int32_t length = -1, first = -1, second = 67;
        uint32_t capacity_after = JS_GetFastArrayCapacityForTest(array);
        case_ok &= JS_ToInt32(context, &length, length_value) == 0
            && JS_ToInt32(context, &first, first_appended) == 0
            && (!use_push || JS_ToInt32(context, &second, second_appended) == 0)
            && length == (use_push ? 4098 : 4097)
            && first == 66 && second == 67
            && capacity_after == capacity;
        if (!case_ok) {
            fprintf(stderr,
                    "optional repack case=%s result=%d exception=%d "
                    "length=%d values=%d/%d capacity=%u/%u\n",
                    use_push ? "push" : "set", append_result,
                    had_exception, length, first, second,
                    capacity, capacity_after);
        }
        okay &= case_ok;
        JS_FreeValue(context, second_appended);
        JS_FreeValue(context, first_appended);
        JS_FreeValue(context, length_value);
        JS_FreeValue(context, push);
        JS_FreeValue(context, array);
    }
    JSValue recovery = JS_Eval(context, "6*7", 3,
                               "<optional-repack-recovery>",
                               JS_EVAL_TYPE_GLOBAL);
    int32_t answer = 0;
    okay &= !JS_IsException(recovery)
        && JS_ToInt32(context, &answer, recovery) == 0 && answer == 42;
    JS_FreeValue(context, recovery);
    JS_FreeContext(context);
    JS_FreeRuntime(runtime);
    (void)budget_quickjs_pool_trim(pool, 0);
    okay &= budget_quickjs_pool_destroy(pool) && budget.current == 0;
    if (!okay)
        fprintf(stderr, "optional compact-array repack refusal failed\n");
    return okay ? 0 : 1;
}

static int run_property_growth_gc_headroom(void)
{
    enum { PROPERTY_COUNT = 128 };
    Budget budget;
    budget_init(&budget, 8u * MIB);
    BudgetQuickJSPool *pool = budget_quickjs_pool_create(&budget);
    if (pool == NULL) return 1;
    JSRuntime *runtime = JS_NewRuntime2(
        budget_quickjs_pool_allocator(), pool);
    if (runtime == NULL) return 1;
    JS_SetMemoryLimit(runtime, 4u * MIB);
    JS_SetMaxStackSize(runtime, test_stack_limit());
    JS_SetGCThreshold(runtime, SIZE_MAX);
    JSContext *context = JS_NewContext(runtime);
    if (context == NULL) return 1;

    JSValue target = JS_NewObject(context);
    JSAtom atoms[PROPERTY_COUNT];
    int okay = !JS_IsException(target);
    for (unsigned i = 0; i < PROPERTY_COUNT; i++) {
        char name[16];
        snprintf(name, sizeof(name), "field%03u", i);
        atoms[i] = JS_NewAtom(context, name);
        okay &= atoms[i] != JS_ATOM_NULL;
    }
    static const char cycles_source[] =
        "(()=>{for(let i=0;i<12000;i++){const a={},b={};"
        "a.peer=b;b.peer=a}})()";
    JSValue value = JS_Eval(context, cycles_source,
                            sizeof(cycles_source) - 1u,
                            "<property-growth-gc-headroom>",
                            JS_EVAL_TYPE_GLOBAL);
    okay &= !JS_IsException(value);
    JS_FreeValue(context, value);
    JSMemoryUsage usage;
    JS_ComputeMemoryUsage(runtime, &usage);
    JS_SetMemoryLimit(runtime, (size_t)usage.malloc_size + 1u);
    JS_SetGCThreshold(runtime, 0u);
    uint64_t gc_before = JS_GetGCRunCount(runtime);
    for (unsigned i = 0; okay && i < PROPERTY_COUNT; i++) {
        okay = JS_DefinePropertyValue(
            context, target, atoms[i], JS_NewInt32(context, (int32_t)i),
            JS_PROP_CONFIGURABLE | JS_PROP_WRITABLE | JS_PROP_ENUMERABLE) >= 0;
    }
    uint64_t gc_delta = JS_GetGCRunCount(runtime) - gc_before;
    JSValue last = okay
        ? JS_GetProperty(context, target, atoms[PROPERTY_COUNT - 1u])
        : JS_UNDEFINED;
    int32_t last_value = -1;
    okay &= !JS_IsException(last)
        && JS_ToInt32(context, &last_value, last) == 0
        && last_value == PROPERTY_COUNT - 1 && gc_delta != 0u;
    JS_FreeValue(context, last);
    if (!okay && JS_HasException(context))
        JS_FreeValue(context, JS_GetException(context));
    JS_SetMemoryLimit(runtime, 4u * MIB);
    for (unsigned i = 0; i < PROPERTY_COUNT; i++)
        JS_FreeAtom(context, atoms[i]);
    JS_FreeValue(context, target);
    JS_FreeContext(context);
    JS_FreeRuntime(runtime);
    (void)budget_quickjs_pool_trim(pool, 0);
    okay &= budget_quickjs_pool_destroy(pool) && budget.current == 0;
    if (!okay)
        fprintf(stderr, "property growth GC headroom failed gc-runs=%llu\n",
                (unsigned long long)gc_delta);
    return okay ? 0 : 1;
}

static int run_failure_boundary(size_t successful_allocations)
{
    static const char source[] =
        "(()=>{function descend(depth){if(depth!==0)"
        "return descend(depth-1);const value=null;return value.missing}"
        "return descend(64)})()";
    Budget budget;
    budget_init(&budget, 8u * MIB);
    BudgetQuickJSPool *pool = budget_quickjs_pool_create(&budget);
    if (pool == NULL) return 1;
    JSRuntime *runtime = JS_NewRuntime2(
        budget_quickjs_pool_allocator(), pool);
    if (runtime == NULL) return 1;
    JS_SetMemoryLimit(runtime, 4u * MIB);
    JS_SetMaxStackSize(runtime, test_stack_limit());
    JSContext *context = JS_NewContext(runtime);
    if (context == NULL) return 1;

    JSValue compiled = JS_Eval(
        context, source, sizeof(source) - 1u, "<oom-backtrace>",
        JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_COMPILE_ONLY);
    if (JS_IsException(compiled)) return 1;
    budget_inject_failure_after(&budget, successful_allocations);
    JSValue value = JS_EvalFunction(context, compiled);
    budget_clear_failure_injection(&budget);
    if (!JS_IsException(value)) {
        JS_FreeValue(context, value);
        return 1;
    }
    JSValue exception = JS_GetException(context);
    JS_FreeValue(context, exception);
    JS_FreeContext(context);
    JS_FreeRuntime(runtime);
    (void) budget_quickjs_pool_trim(pool, 0);
    if (!budget_quickjs_pool_destroy(pool) || budget.current != 0) return 1;
    return 0;
}

static int run_scope_resolution_memory_limit(size_t allowance)
{
    char source[8192];
    size_t used = (size_t) snprintf(source, sizeof(source),
                                  "function labels(){return function(){return function(){return ");
    for (unsigned i = 0; i < 256; i++) {
        used += (size_t) snprintf(source + used, sizeof(source) - used,
                                 "%slabel%u", i ? "+" : "", i);
    }
    used += (size_t) snprintf(source + used, sizeof(source) - used, ";};};}labels;");
    Budget budget;
    budget_init(&budget, 8u * MIB);
    BudgetQuickJSPool *pool = budget_quickjs_pool_create(&budget);
    if (pool == NULL) return 1;
    JSRuntime *runtime = JS_NewRuntime2(budget_quickjs_pool_allocator(), pool);
    if (runtime == NULL) return 1;
    JSContext *context = JS_NewContext(runtime);
    if (context == NULL) { JS_FreeRuntime(runtime); return 1; }
    JSMemoryUsage usage;
    JS_ComputeMemoryUsage(runtime, &usage);
    JS_SetMemoryLimit(runtime, usage.malloc_size + allowance);
    JSValue compiled = JS_Eval(context, source, used, "<scope-memory-limit>",
                              JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_COMPILE_ONLY);
    JS_SetMemoryLimit(runtime, (size_t) -1);
    if (JS_IsException(compiled)) {
        JSValue exception = JS_GetException(context);
        JS_FreeValue(context, exception);
    } else JS_FreeValue(context, compiled);
    JSValue next = JS_Eval(context, "6*7", 3, "<after-refusal>", JS_EVAL_TYPE_GLOBAL);
    int32_t value = 0;
    int failed = JS_IsException(next) || JS_ToInt32(context, &value, next) || value != 42;
    JS_FreeValue(context, next);
    JS_FreeContext(context);
    JS_FreeRuntime(runtime);
    (void) budget_quickjs_pool_trim(pool, 0);
    if (!budget_quickjs_pool_destroy(pool) || budget.current != 0) failed = 1;
    return failed;
}

static int run_parse_failure_boundary(size_t successful_allocations)
{
    /* Enough functions, literals, and containers that parsing itself
       performs many budgeted allocations before any bytecode runs. */
    static const char source[] =
        "(()=>{function a(x){return {p:x,q:'text-'+x,r:[x,x+1,x+2]};}"
        "function b(y){return a(y).r.map(v=>v*2).join(',');}"
        "class C{constructor(v){this.v=v;}method(){return b(this.v);}}"
        "return new C(3).method();})()";
    Budget budget;
    budget_init(&budget, 8u * MIB);
    BudgetQuickJSPool *pool = budget_quickjs_pool_create(&budget);
    if (pool == NULL) return 1;
    JSRuntime *runtime = JS_NewRuntime2(
        budget_quickjs_pool_allocator(), pool);
    if (runtime == NULL) return 1;
    JS_SetMemoryLimit(runtime, 4u * MIB);
    JS_SetMaxStackSize(runtime, test_stack_limit());
    JSContext *context = JS_NewContext(runtime);
    if (context == NULL) return 1;

    budget_inject_failure_after(&budget, successful_allocations);
    JSValue compiled = JS_Eval(
        context, source, sizeof(source) - 1u, "<parse-oom>",
        JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_COMPILE_ONLY);
    budget_clear_failure_injection(&budget);
    if (JS_IsException(compiled)) {
        JSValue exception = JS_GetException(context);
        JS_FreeValue(context, exception);
    } else {
        /* Boundaries past the parse's allocation count compile normally;
           the invariant under test is clean unwind and zero owned bytes. */
        JS_FreeValue(context, compiled);
    }
    JS_FreeContext(context);
    JS_FreeRuntime(runtime);
    (void) budget_quickjs_pool_trim(pool, 0);
    if (!budget_quickjs_pool_destroy(pool) || budget.current != 0) return 1;
    return 0;
}

/* A parse that loses a bytecode-buffer allocation fails with "out of
   memory", never with a SyntaxError about the author's code: the emitter
   keeps going after a refused growth, and the parser used to read the lost
   opcode back as an invalid assignment target. Returns 1 on a SyntaxError
   (or an unclean unwind), 0 otherwise; *refused counts boundaries that
   failed at all. */
static int run_parse_failure_is_out_of_memory(size_t successful_allocations,
                                              size_t *refused)
{
    char source[16384];
    size_t used = (size_t) snprintf(source, sizeof(source),
        "(()=>{var o={},x=0,y=1;");
    for (int i = 0; i < 400 && used < sizeof(source) - 64u; i++)
        used += (size_t) snprintf(source + used, sizeof(source) - used,
                                  "o.p%d=x+%d;y=o.p%d;", i, i, i);
    used += (size_t) snprintf(source + used, sizeof(source) - used,
                              "return y;})()");
    Budget budget;
    budget_init(&budget, 8u * MIB);
    BudgetQuickJSPool *pool = budget_quickjs_pool_create(&budget);
    if (pool == NULL) return 1;
    JSRuntime *runtime = JS_NewRuntime2(
        budget_quickjs_pool_allocator(), pool);
    if (runtime == NULL) return 1;
    JS_SetMemoryLimit(runtime, 4u * MIB);
    JS_SetMaxStackSize(runtime, test_stack_limit());
    JSContext *context = JS_NewContext(runtime);
    if (context == NULL) return 1;
    int failed = 0;
    budget_inject_failure_after(&budget, successful_allocations);
    JSValue compiled = JS_Eval(
        context, source, used, "<parse-oom-message>",
        JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_COMPILE_ONLY);
    budget_clear_failure_injection(&budget);
    if (JS_IsException(compiled)) {
        (*refused)++;
        JSValue exception = JS_GetException(context);
        const char *text = JS_ToCString(context, exception);
        /* Too little memory may remain for an error object at all; the
           failure under test is a SyntaxError blaming the source. */
        if (text != NULL && strstr(text, "SyntaxError") != NULL) {
            fprintf(stderr, "parse refused after %zu allocations reported "
                    "\"%s\"\n", successful_allocations,
                    text == NULL ? "(none)" : text);
            failed = 1;
        }
        JS_FreeCString(context, text);
        JS_FreeValue(context, exception);
    } else {
        JS_FreeValue(context, compiled);
    }
    JS_FreeContext(context);
    JS_FreeRuntime(runtime);
    (void) budget_quickjs_pool_trim(pool, 0);
    if (!budget_quickjs_pool_destroy(pool) || budget.current != 0) return 1;
    return failed;
}

static int run_retired_callable_contract(void)
{
    static const char *sources[] = {
        "(async function task(value){return value})",
        "(function* task(value){yield value})",
        "(async function* task(value){yield value})"
    };
    Budget budget;
    budget_init(&budget, 8u * MIB);
    BudgetQuickJSPool *pool = budget_quickjs_pool_create(&budget);
    if (!pool) return 1;
    JSRuntime *rt = JS_NewRuntime2(budget_quickjs_pool_allocator(), pool);
    if (!rt) return 1;
    JS_SetMaxStackSize(rt, test_stack_limit());
    JSContext *caller = JS_NewContext(rt);
    int failed = caller == NULL;
    for (unsigned i = 0; !failed && i < 3; ++i) {
        JSContext *realm = JS_NewContext(rt);
        if (!realm) { failed = 1; break; }
        JSValue fn = JS_Eval(realm, sources[i], strlen(sources[i]),
                             "<callable-lifecycle>", JS_EVAL_TYPE_GLOBAL);
        JSValue arg = JS_NewInt32(caller, 42);
        JSValue live = JS_Call(caller, fn, JS_UNDEFINED, 1, &arg);
        failed |= JS_IsException(live);
        JSValue next = JS_UNDEFINED;
        if (i == 1) {
            const char *get_next = "Object.getPrototypeOf((function*(){})()).next";
            next = JS_Eval(caller, get_next, strlen(get_next),
                           "<live-generator-method>", JS_EVAL_TYPE_GLOBAL);
            JSValue yielded = JS_Call(caller, next, live, 0, NULL);
            JSValue value = JS_GetPropertyStr(caller, yielded, "value");
            int32_t number = 0;
            failed |= JS_IsException(yielded)
                || JS_ToInt32(caller, &number, value) != 0 || number != 42;
            JS_FreeValue(caller, value);
            JS_FreeValue(caller, yielded);
        }
        JS_RetireContext(realm);
        if (i == 1) {
            JSValue stopped = JS_Call(caller, next, live, 0, NULL);
            failed |= !JS_IsException(stopped);
            JS_FreeValue(caller, stopped);
            JS_FreeValue(caller, JS_GetException(caller));
        }
        JS_FreeValue(caller, next);
        JS_FreeValue(caller, live);
        JSValue retired = JS_Call(caller, fn, JS_UNDEFINED, 1, &arg);
        failed |= !JS_IsException(retired);
        JS_FreeValue(caller, retired);
        JSValue exception = JS_GetException(caller);
        failed |= JS_IsNull(exception);
        JS_FreeValue(caller, exception);
        JS_FreeValue(caller, fn);
        JS_FreeContext(realm);
    }
    if (caller) {
        JSValue check = JS_Eval(caller, "6*7", 3, "<live-control>", JS_EVAL_TYPE_GLOBAL);
        int32_t value = 0;
        failed |= JS_ToInt32(caller, &value, check) != 0 || value != 42;
        JS_FreeValue(caller, check);
        JS_FreeContext(caller);
    }
    JS_FreeRuntime(rt);
    failed |= !budget_quickjs_pool_destroy(pool) || budget.current != 0;
    return failed;
}

static int run_utf8_pressure_sizing(void)
{
    const char *suffixes[] = {"\xe2\x82\xac", "\xf0\x9f\x98\x80", "\xff", "\xe0", "\x80\x80Z"};
    int okay = 1;
    for (size_t which = 0; which < sizeof(suffixes) / sizeof(suffixes[0]); ++which) {
        Budget budget;
        budget_init(&budget, 4u * MIB);
        BudgetQuickJSPool *pool = budget_quickjs_pool_create(&budget);
        if (!pool) return 1;
        JSRuntime *rt = JS_NewRuntime2(budget_quickjs_pool_allocator(), pool);
        if (!rt) return 1;
        JSContext *ctx = JS_NewContext(rt);
        if (!ctx) return 1;
        char input[18008];
        memset(input, 'a', 9000);
        for (size_t i = 9000; i < 18000; i += 3) memcpy(input + i, "\xe2\x82\xac", 3);
        size_t suffix = strlen(suffixes[which]);
        memcpy(input + 18000, suffixes[which], suffix);
        JSValue expected = JS_NewStringLen(ctx, input, 18000 + suffix);
        okay &= !JS_IsException(expected);
        JS_RunGC(rt);
        JS_SetGCThreshold(rt, SIZE_MAX);
        size_t live = budget_quickjs_pool_js_malloc_current(pool);
        JS_SetMemoryLimit(rt, live + 24500u);
        BudgetQuickJSActivity before, after;
        budget_quickjs_pool_activity(pool, &before);
        JSValue actual = JS_NewStringLen(ctx, input, 18000 + suffix);
        budget_quickjs_pool_activity(pool, &after);
        okay &= !JS_IsException(actual) && JS_StrictEq(ctx, actual, expected)
            && after.reallocation_calls == before.reallocation_calls;
        JS_FreeValue(ctx, actual);
        JSValue chunked = JS_NewStringLenUTF8RopePortable(ctx, input, 18000 + suffix);
        okay &= budget_quickjs_pool_js_malloc_current(pool) <= live + 22000u;
        JS_SetMemoryLimit(rt, 4u * MIB);
        okay &= !JS_IsException(chunked) && JS_StrictEq(ctx, chunked, expected);
        JS_FreeValue(ctx, chunked);
        JS_FreeValue(ctx, expected);
        JS_SetMemoryLimit(rt, 4u * MIB);
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
        (void)budget_quickjs_pool_trim(pool, 0);
        okay &= budget_quickjs_pool_destroy(pool) && budget.current == 0;
    }
    if (!okay) fprintf(stderr, "UTF-8 pressure sizing/chunking changed output or retained a growth copy\n");
    return okay ? 0 : 1;
}

static int run_string_buffer_growth_collection(void)
{
    int okay = 1;
    for (unsigned wide = 0; wide < 2; ++wide) {
        for (unsigned scenario = 0; scenario < 3u; ++scenario) {
            bool garbage = scenario == 1;
            bool spare_only = scenario == 2;
            Budget budget;
            budget_init(&budget, 8u * MIB);
            BudgetQuickJSPool *pool = budget_quickjs_pool_create(&budget);
            if (!pool) return 1;
            JSRuntime *rt = JS_NewRuntime2(budget_quickjs_pool_allocator(), pool);
            if (!rt) return 1;
            JSContext *ctx = JS_NewContext(rt);
            if (!ctx) return 1;
            JS_SetGCThreshold(rt, SIZE_MAX);
            const char *prepare = "globalThis.produce=()=>JSON.stringify(input);";
            JSValue result = JS_Eval(ctx, prepare, strlen(prepare),
                                    "<string-buffer-prepare>", JS_EVAL_TYPE_GLOBAL);
            okay &= !JS_IsException(result);
            JS_FreeValue(ctx, result);
            JSValue global = JS_GetGlobalObject(ctx);
            size_t input_length = wide ? 500000u : 1000000u;
            char *input = malloc(input_length + 2u);
            if (!input) return 1;
            memset(input, 'a', input_length);
            if (wide) { input[input_length] = (char)0xc4; input[input_length + 1] = (char)0x80; }
            JSValue input_value = JS_NewStringLen(ctx, input, input_length + (wide ? 2u : 0u));
            free(input);
            okay &= !JS_IsException(input_value)
                && JS_SetPropertyStr(ctx, global, "input", input_value) >= 0;
            JSValue fn = JS_GetPropertyStr(ctx, global, "produce");
            JS_FreeValue(ctx, global);
            JS_RunGC(rt);
            if (garbage) {
                const char cycles[] =
                    "(()=>{let a={buffer:new ArrayBuffer(2000000)};a.self=a;})()";
                result = JS_Eval(ctx, cycles, sizeof(cycles) - 1,
                                 "<string-buffer-garbage>", JS_EVAL_TYPE_GLOBAL);
                okay &= !JS_IsException(result);
                JS_FreeValue(ctx, result);
            }
            size_t live = budget_quickjs_pool_js_malloc_current(pool);
            JS_SetMemoryLimit(rt, live + (spare_only ? 1050000u : 750000u));
            JS_SetGCThreshold(rt, spare_only ? SIZE_MAX : live + 600000u);
            uint64_t before = JS_GetGCRunCount(rt);
            result = JS_Call(ctx, fn, JS_UNDEFINED, 0, NULL);
            if (garbage || spare_only) {
                okay &= !JS_IsException(result)
                    && (garbage ? JS_GetGCRunCount(rt) > before
                                : JS_GetGCRunCount(rt) == before);
                /* Verify the complete output, including the late wide code
                   unit that forces a narrow buffer to change representation. */
                JS_SetMemoryLimit(rt, 8u * MIB);
                const char *text = JS_ToCString(ctx, result);
                size_t count = wide ? 500000u : 1000000u;
                okay &= text != NULL;
                if (text) {
                    okay &= text[0] == '"';
                    for (size_t i = 1; i <= count; ++i) okay &= text[i] == 'a';
                    okay &= wide
                        ? strcmp(text + count + 1, "\xc4\x80\"") == 0
                        : strcmp(text + count + 1, "\"") == 0;
                    JS_FreeCString(ctx, text);
                }
            } else {
                okay &= JS_IsException(result);
            }
            if (JS_IsException(result)) {
                JSValue exception = JS_GetException(ctx);
                okay &= !JS_IsNull(exception);
                JS_FreeValue(ctx, exception);
            }
            JS_FreeValue(ctx, result);
            JS_SetMemoryLimit(rt, 8u * MIB);
            global = JS_GetGlobalObject(ctx);
            okay &= JS_SetPropertyStr(ctx, global, "input", JS_NewString(ctx, "next")) >= 0;
            JS_FreeValue(ctx, global);
            result = JS_Call(ctx, fn, JS_UNDEFINED, 0, NULL);
            const char *next = JS_ToCString(ctx, result);
            okay &= !JS_IsException(result) && next != NULL
                && strcmp(next, "\"next\"") == 0;
            JS_FreeCString(ctx, next);
            JS_FreeValue(ctx, result);
            JS_FreeValue(ctx, fn);
            JS_FreeContext(ctx);
            JS_FreeRuntime(rt);
            (void)budget_quickjs_pool_trim(pool, 0);
            okay &= budget_quickjs_pool_destroy(pool) && budget.current == 0;
        }
    }
    if (!okay) fprintf(stderr, "string buffer growth did not reclaim cycles safely\n");
    return okay ? 0 : 1;
}

static int run_cstring_refusal_lifetime(void)
{
    Budget budget;
    budget_init(&budget, 2u * MIB);
    BudgetQuickJSPool *pool = budget_quickjs_pool_create(&budget);
    if (!pool) return 1;
    JSRuntime *rt = JS_NewRuntime2(budget_quickjs_pool_allocator(), pool);
    if (!rt) return 1;
    JSContext *ctx = JS_NewContext(rt);
    if (!ctx) return 1;
    int okay = 1;
    /* Both Latin-1 expansion and UTF-16 conversion duplicate the input
       before allocating output. Refusal must release that duplicate. */
    for (unsigned wide = 0; wide < 2; ++wide) {
        char bytes[16384];
        for (size_t i = 0; i < sizeof(bytes); i += 2) {
            bytes[i] = wide ? (char)0xc4 : (char)0xc3;
            bytes[i + 1] = (char)0xa9;
        }
        JSValue input = JS_NewStringLen(ctx, bytes, sizeof(bytes));
        okay &= !JS_IsException(input);
        JSMemoryUsage usage;
        JS_ComputeMemoryUsage(rt, &usage);
        JS_SetMemoryLimit(rt, (size_t)usage.malloc_size);
        for (unsigned attempt = 0; attempt < 3; ++attempt) {
            size_t length = 1;
            const char *text = JS_ToCStringLen(ctx, &length, input);
            okay &= text == NULL && length == 0;
            JS_FreeCString(ctx, text);
            JSValue exception = JS_GetException(ctx);
            okay &= !JS_IsNull(exception);
            JS_FreeValue(ctx, exception);
        }
        JS_SetMemoryLimit(rt, 2u * MIB);
        const char *text = JS_ToCString(ctx, input);
        okay &= text != NULL && memcmp(text, bytes, sizeof(bytes)) == 0;
        JS_FreeCString(ctx, text);
        JS_FreeValue(ctx, input);
    }
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    (void)budget_quickjs_pool_trim(pool, 0);
    okay &= budget_quickjs_pool_destroy(pool) && budget.current == 0;
    if (!okay) fprintf(stderr, "CString refusal leaked its source\n");
    return okay ? 0 : 1;
}

static int run_bytecode_refusal_atomicity(void)
{
    Budget budget;
    budget_init(&budget, 4u * MIB);
    BudgetQuickJSPool *pool = budget_quickjs_pool_create(&budget);
    if (!pool) return 1;
    JSRuntime *rt = JS_NewRuntime2(budget_quickjs_pool_allocator(), pool);
    if (!rt) return 1;
    JSContext *ctx = JS_NewContext(rt);
    if (!ctx) return 1;
    char source[10000];
    const char prefix[] = "function retained(){return '";
    const char suffix[] = "'};retained()";
    memcpy(source, prefix, sizeof(prefix)-1);
    memset(source + sizeof(prefix)-1, 'x', 9000);
    memcpy(source + sizeof(prefix)-1 + 9000, suffix, sizeof(suffix));
    size_t source_length = sizeof(prefix)-1 + 9000 + sizeof(suffix)-1;
    JSValue compiled = JS_Eval(ctx, source, source_length, "<writer-refusal>",
        JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_COMPILE_ONLY);
    int okay = !JS_IsException(compiled);
    if (!okay) {
        JSValue exception = JS_GetException(ctx);
        const char *message = JS_ToCString(ctx, exception);
        fprintf(stderr, "writer compile: %s\n", message ? message : "no message");
        JS_FreeCString(ctx, message);
        JS_FreeValue(ctx, exception);
    }
    size_t expected_length = 0;
    uint8_t *expected = okay ? JS_WriteObject(ctx, &expected_length, compiled,
        JS_WRITE_OBJ_BYTECODE) : NULL;
    okay &= expected != NULL;
    unsigned refused = 0, accepted = 0;
    for (size_t allowance = 0; okay && allowance <= 65536; allowance += 512) {
        JSMemoryUsage usage;
        JS_ComputeMemoryUsage(rt, &usage);
        JS_SetMemoryLimit(rt, (size_t)usage.malloc_size + allowance);
        size_t length = 1;
        uint8_t *bytes = JS_WriteObject(ctx, &length, compiled, JS_WRITE_OBJ_BYTECODE);
        JS_SetMemoryLimit(rt, 4u * MIB);
        if (bytes) {
            accepted++;
            if (length != expected_length || memcmp(bytes, expected, length) != 0)
                fprintf(stderr, "writer allowance=%zu got=%zu expected=%zu\n",
                    allowance, length, expected_length);
            okay &= length == expected_length && memcmp(bytes, expected, length) == 0;
        } else {
            refused++;
            okay &= length == 0;
            JSValue exception = JS_GetException(ctx);
            JS_FreeValue(ctx, exception);
        }
        js_free(ctx, bytes);
    }
    okay &= refused != 0 && accepted != 0;
    js_free(ctx, expected);
    JS_FreeValue(ctx, compiled);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    (void)budget_quickjs_pool_trim(pool, 0);
    okay &= budget_quickjs_pool_destroy(pool) && budget.current == 0;
    if (!okay) fprintf(stderr, "Bytecode writer published a partial artifact (accepted=%u refused=%u expected=%zu)\n", accepted, refused, expected_length);
    return okay ? 0 : 1;
}

static int run_sparse_bytecode_atoms(void)
{
    Budget budget;
    budget_init(&budget, 8u * MIB);
    BudgetQuickJSPool *pool = budget_quickjs_pool_create(&budget);
    if (!pool) return 1;
    JSRuntime *rt = JS_NewRuntime2(budget_quickjs_pool_allocator(), pool);
    if (!rt) return 1;
    JSContext *ctx = JS_NewContext(rt);
    if (!ctx) return 1;
    enum { COUNT = 20000 };
    JSAtom *atoms = malloc(COUNT * sizeof(*atoms));
    if (!atoms) return 1;
    int okay = 1;
    for (unsigned i = 0; i < COUNT; ++i) {
        char name[40];
        snprintf(name, sizeof(name), "earlier_page_property_%u", i);
        atoms[i] = JS_NewAtom(ctx, name);
        okay &= atoms[i] != JS_ATOM_NULL;
    }
    const char source[] = "(()=>{const lateValue=40;return {lateResult:lateValue+2}})()";
    JSValue compiled = JS_Eval(ctx, source, sizeof(source)-1,
        "<late-small-script>", JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_COMPILE_ONLY);
    okay &= !JS_IsException(compiled);
    JSMemoryUsage usage;
    JS_ComputeMemoryUsage(rt, &usage);
    JS_SetMemoryLimit(rt, (size_t)usage.malloc_size + 16u * 1024u);
    size_t rejects = budget_quickjs_pool_rejection_count(pool), length = 0;
    uint8_t *bytes = JS_IsException(compiled) ? NULL
        : JS_WriteObject(ctx, &length, compiled, JS_WRITE_OBJ_BYTECODE);
    okay &= bytes != NULL && length != 0
        && budget_quickjs_pool_rejection_count(pool) == rejects;
    JS_SetMemoryLimit(rt, 8u * MIB);
    if (bytes) {
        JSValue restored = JS_ReadObject(ctx, bytes, length, JS_READ_OBJ_BYTECODE);
        JSValue result = JS_IsException(restored) ? restored : JS_EvalFunction(ctx, restored);
        JSValue field = JS_IsException(result) ? JS_UNDEFINED
            : JS_GetPropertyStr(ctx, result, "lateResult");
        int32_t answer = 0;
        okay &= !JS_IsException(result) && JS_ToInt32(ctx, &answer, field) == 0 && answer == 42;
        JS_FreeValue(ctx, field);
        JS_FreeValue(ctx, result);
    }
    js_free(ctx, bytes);
    JS_FreeValue(ctx, compiled);
    for (unsigned i = 0; i < COUNT; ++i) JS_FreeAtom(ctx, atoms[i]);
    free(atoms);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    (void)budget_quickjs_pool_trim(pool, 0);
    okay &= budget_quickjs_pool_destroy(pool) && budget.current == 0;
    if (!okay) fprintf(stderr, "Bytecode cache scaled with unrelated page atoms\n");
    return okay ? 0 : 1;
}

static int run_near_limit_array_growth(void)
{
#ifndef CONFIG_TILEFINCH_EVAL_ROPE_TEST
    return 0;
#else
    Budget budget;
    budget_init(&budget, 8u * MIB);
    BudgetQuickJSPool *pool = budget_quickjs_pool_create(&budget);
    if (pool == NULL) return 1;
    JSRuntime *runtime = JS_NewRuntime2(
        budget_quickjs_pool_allocator(), pool);
    if (runtime == NULL) return 1;
    JS_SetMemoryLimit(runtime, 4u * MIB);
    JS_SetMaxStackSize(runtime, test_stack_limit());
    JSContext *context = JS_NewContext(runtime);
    if (context == NULL) return 1;

    static const char prepare[] =
        /* 94215 is an exact fast-array capacity reached after the host's
           large-array growth cap takes over. */
        /* Keep this generic-growth test on boxed storage; byte-only Arrays
           have their own compact-representation coverage below. */
        "globalThis.nearLimitArray=Array(94215).fill(40000);";
    JSValue value = JS_Eval(context, prepare, sizeof(prepare) - 1u,
                            "<near-limit-array-prepare>",
                            JS_EVAL_TYPE_GLOBAL);
    int okay = !JS_IsException(value);
    JS_FreeValue(context, value);
    JSValue global = JS_GetGlobalObject(context);
    JSValue array = JS_GetPropertyStr(context, global, "nearLimitArray");
    uint32_t capacity = JS_GetFastArrayCapacityForTest(array);
    okay &= capacity >= 94215u
        && JS_SetPropertyStr(context, global, "nearLimitCapacity",
                            JS_NewUint32(context, capacity)) >= 0;
    JS_FreeValue(context, array);
    JS_FreeValue(context, global);
    static const char fill_capacity[] =
        "while(nearLimitArray.length<nearLimitCapacity)"
        "nearLimitArray.push(256);";
    value = JS_Eval(context, fill_capacity, sizeof(fill_capacity) - 1u,
                    "<near-limit-array-fill-capacity>",
                    JS_EVAL_TYPE_GLOBAL);
    okay &= !JS_IsException(value);
    JS_FreeValue(context, value);
    JS_RunGC(runtime);
    /* Isolate the explicit array-growth collection from the ordinary
       allocator threshold. */
    JS_SetGCThreshold(runtime, SIZE_MAX);

    size_t live = budget_quickjs_pool_js_malloc_current(pool);
    JS_SetMemoryLimit(runtime, live + 96u * 1024u);
    uint64_t gc_before = JS_GetGCRunCount(runtime);
    static const char grow[] =
        "for(let i=0;i<4096;i++)nearLimitArray.push(i);"
        "nearLimitArray.length";
    value = JS_Eval(context, grow, sizeof(grow) - 1u,
                    "<near-limit-array-grow>", JS_EVAL_TYPE_GLOBAL);
    int32_t length = 0;
    okay &= !JS_IsException(value)
        && JS_ToInt32(context, &length, value) == 0
        && length == (int32_t)(capacity + 4096u);
    uint64_t gc_delta = JS_GetGCRunCount(runtime) - gc_before;
    okay &= gc_delta == 0u;
    JS_FreeValue(context, value);

    JS_SetMemoryLimit(runtime, 4u * MIB);
    JS_FreeContext(context);
    JS_FreeRuntime(runtime);
    (void)budget_quickjs_pool_trim(pool, 0);
    okay &= budget_quickjs_pool_destroy(pool) && budget.current == 0;
    if (!okay) {
        fprintf(stderr,
                "near-limit array growth failed length=%d gc-runs=%llu\n",
                length, (unsigned long long)gc_delta);
    }
    return okay ? 0 : 1;
#endif
}

/* A small module map for the restore tests: sources are compiled from text
   exactly as the browser loader does, and loads are counted so a test can
   tell a fresh load from a module the context still had registered. */
typedef struct {
    const char *names[3];
    const char *sources[3];
    bool available[3];
    unsigned loads[3];
} ModuleFixture;

static JSModuleDef *fixture_module_loader(JSContext *ctx, const char *name,
                                          void *opaque)
{
    ModuleFixture *fixture = opaque;
    for (size_t i = 0; i < 3 && fixture->names[i] != NULL; i++) {
        if (strcmp(name, fixture->names[i]) != 0) continue;
        if (!fixture->available[i]) break;
        fixture->loads[i]++;
        JSValue value = JS_Eval(ctx, fixture->sources[i],
                                strlen(fixture->sources[i]), name,
                                JS_EVAL_TYPE_MODULE
                                    | JS_EVAL_FLAG_COMPILE_ONLY);
        if (JS_IsException(value)) return NULL;
        JSModuleDef *module = JS_VALUE_GET_PTR(value);
        JS_FreeValue(ctx, value);
        return module;
    }
    JS_ThrowReferenceError(ctx, "could not load module '%s'", name);
    return NULL;
}

typedef struct {
    Budget budget;
    BudgetQuickJSPool *pool;
    JSRuntime *rt;
    JSContext *ctx;
} ModuleRealm;

static bool module_realm_open(ModuleRealm *realm, ModuleFixture *fixture)
{
    memset(realm, 0, sizeof(*realm));
    budget_init(&realm->budget, 8u * MIB);
    realm->pool = budget_quickjs_pool_create(&realm->budget);
    if (realm->pool == NULL) return false;
    realm->rt = JS_NewRuntime2(budget_quickjs_pool_allocator(), realm->pool);
    if (realm->rt == NULL) return false;
    JS_SetMaxStackSize(realm->rt, test_stack_limit());
    realm->ctx = JS_NewContext(realm->rt);
    if (realm->ctx == NULL) return false;
    JS_SetModuleLoaderFunc(realm->rt, NULL, fixture_module_loader, fixture);
    return true;
}

static bool module_realm_close(ModuleRealm *realm)
{
    if (realm->ctx != NULL) JS_FreeContext(realm->ctx);
    if (realm->rt != NULL) JS_FreeRuntime(realm->rt);
    if (realm->pool == NULL) return false;
    (void) budget_quickjs_pool_trim(realm->pool, 0);
    return budget_quickjs_pool_destroy(realm->pool)
        && realm->budget.current == 0;
}

static void clear_exception(JSContext *ctx)
{
    JSValue exception = JS_GetException(ctx);
    JS_FreeValue(ctx, exception);
}

/* Evaluate `import "<name>"` in a fresh probe module and return
   globalThis.result, or INT32_MIN when the import did not complete. */
static int32_t module_import_result(ModuleRealm *realm, const char *name)
{
    char source[128];
    int written = snprintf(source, sizeof(source),
                           "import \"%s\"; globalThis.done = true;", name);
    if (written <= 0 || (size_t) written >= sizeof(source)) return INT32_MIN;
    JSValue promise = JS_Eval(realm->ctx, source, (size_t) written,
                              "<import-probe>", JS_EVAL_TYPE_MODULE);
    if (JS_IsException(promise)) {
        clear_exception(realm->ctx);
        return INT32_MIN;
    }
    JS_FreeValue(realm->ctx, promise);
    JSContext *job_context = NULL;
    for (unsigned turns = 0; turns < 64
         && JS_ExecutePendingJob(realm->rt, &job_context) > 0; turns++) {}
    JSValue global = JS_GetGlobalObject(realm->ctx);
    JSValue done = JS_GetPropertyStr(realm->ctx, global, "done");
    JSValue result = JS_GetPropertyStr(realm->ctx, global, "result");
    int32_t value = INT32_MIN;
    if (JS_ToBool(realm->ctx, done) != 1
        || JS_ToInt32(realm->ctx, &value, result) != 0) value = INT32_MIN;
    JS_FreeValue(realm->ctx, done);
    JS_FreeValue(realm->ctx, result);
    JS_FreeValue(realm->ctx, global);
    return value;
}

static uint8_t *module_bytecode(ModuleFixture *fixture, size_t index,
                                size_t *length)
{
    ModuleRealm realm;
    uint8_t *copy = NULL;
    *length = 0;
    if (module_realm_open(&realm, fixture)) {
        const char *source = fixture->sources[index];
        JSValue compiled = JS_Eval(realm.ctx, source, strlen(source),
                                   fixture->names[index],
                                   JS_EVAL_TYPE_MODULE
                                       | JS_EVAL_FLAG_COMPILE_ONLY);
        size_t written = 0;
        uint8_t *bytes = JS_IsException(compiled) ? NULL
            : JS_WriteObject(realm.ctx, &written, compiled,
                             JS_WRITE_OBJ_BYTECODE);
        if (bytes != NULL && (copy = malloc(written)) != NULL) {
            memcpy(copy, bytes, written);
            *length = written;
        }
        js_free(realm.ctx, bytes);
        if (JS_IsException(compiled)) clear_exception(realm.ctx);
        else JS_FreeValue(realm.ctx, compiled);
    }
    if (!module_realm_close(&realm)) {
        free(copy);
        return NULL;
    }
    memset(fixture->loads, 0, sizeof(fixture->loads));
    return copy;
}

/* The browser restores a cached module and falls back to its source when the
   restore fails (typically under JS heap pressure). A failed read must not
   leave the half-read module registered: a later import of that URL has to
   load and compile it, not link the fragment. */
static int run_module_restore_failure_unregisters(void)
{
    ModuleFixture fixture = {
        .names = { "dep" },
        .sources = { "export const value = 42; globalThis.result = value;" },
        .available = { true }
    };
    size_t length = 0;
    uint8_t *bytes = module_bytecode(&fixture, 0, &length);
    if (bytes == NULL) return 1;
    int failed = 0;
    unsigned refusals = 0;
    for (size_t allowance = 0; allowance <= 65536 && !failed;
         allowance += 64) {
        memset(fixture.loads, 0, sizeof(fixture.loads));
        ModuleRealm realm;
        if (!module_realm_open(&realm, &fixture)) {
            failed = 1;
            module_realm_close(&realm);
            break;
        }
        JSMemoryUsage usage;
        JS_ComputeMemoryUsage(realm.rt, &usage);
        JS_SetMemoryLimit(realm.rt, (size_t) usage.malloc_size + allowance);
        JSValue restored = JS_ReadObject(realm.ctx, bytes, length,
                                         JS_READ_OBJ_BYTECODE);
        JS_SetMemoryLimit(realm.rt, 8u * MIB);
        bool refused = JS_IsException(restored);
        if (refused) {
            refusals++;
            clear_exception(realm.ctx);
            int32_t result = module_import_result(&realm, "dep");
            if (result != 42 || fixture.loads[0] != 1) {
                fprintf(stderr, "module restore refusal at allowance=%zu "
                        "left it registered: result=%d loads=%u\n",
                        allowance, (int) result, fixture.loads[0]);
                failed = 1;
            }
        } else {
            JS_FreeValue(realm.ctx, restored);
        }
        if (!module_realm_close(&realm)) failed = 1;
        if (!refused) break;
    }
    free(bytes);
    if (refusals == 0) failed = 1;
    return failed;
}

/* A restored module resolves its imports after the read. When one of them
   cannot load, it must end up where a failed source compile leaves it:
   unregistered, so that a retry loads it again once the dependency can. */
static int run_module_restore_resolution_failure_unregisters(void)
{
    ModuleFixture fixture = {
        .names = { "dep", "main" },
        .sources = {
            "export const value = 42;",
            "import { value } from 'dep'; globalThis.result = value + 1;"
        },
        .available = { true, true }
    };
    size_t length = 0;
    uint8_t *bytes = module_bytecode(&fixture, 1, &length);
    if (bytes == NULL) return 1;
    int failed = 0;
    for (int restore = 0; restore <= 1 && !failed; restore++) {
        memset(fixture.loads, 0, sizeof(fixture.loads));
        fixture.available[0] = false;
        ModuleRealm realm;
        if (!module_realm_open(&realm, &fixture)) {
            module_realm_close(&realm);
            failed = 1;
            break;
        }
        bool resolution_failed = false;
        if (restore) {
            JSValue module = JS_ReadObject(realm.ctx, bytes, length,
                                           JS_READ_OBJ_BYTECODE);
            if (JS_IsException(module)) {
                clear_exception(realm.ctx);
            } else {
                resolution_failed = JS_ResolveModule(realm.ctx, module) < 0;
                if (resolution_failed) clear_exception(realm.ctx);
                JS_FreeValue(realm.ctx, module);
            }
        } else {
            const char *source = fixture.sources[1];
            JSValue module = JS_Eval(realm.ctx, source, strlen(source),
                                     "main", JS_EVAL_TYPE_MODULE
                                         | JS_EVAL_FLAG_COMPILE_ONLY);
            resolution_failed = JS_IsException(module);
            if (resolution_failed) clear_exception(realm.ctx);
            else JS_FreeValue(realm.ctx, module);
        }
        fixture.available[0] = true;
        int32_t result = resolution_failed
            ? module_import_result(&realm, "main") : INT32_MIN;
        if (!resolution_failed || result != 43 || fixture.loads[1] != 1
            || fixture.loads[0] != 1) {
            fprintf(stderr, "module %s resolution failure left it "
                    "registered: failed=%d result=%d loads=%u/%u\n",
                    restore ? "restore" : "compile", resolution_failed,
                    (int) result, fixture.loads[0], fixture.loads[1]);
            failed = 1;
        }
        if (!module_realm_close(&realm)) failed = 1;
    }
    free(bytes);
    return failed;
}

/* Guarded allocator for the regexp-compiler and function-compile refusal
   sweeps.  Every block
   carries a trailing guard; bytes past the requested size (fresh growth and
   guard alike) read as 0xff, so a never-written jump-chain slot reads as -1
   and an overrun is a clean, detectable guard change rather than a wild
   write.  Allocation number `refuse_from` and every later growth fail;
   with `refuse_min` set, only requests of at least that many bytes do (a
   memory ceiling refuses a big buffer's growth while small blocks still
   fit), and with `refuse_count` set only that many allocations from
   `refuse_from` on do (a refusal the code ignores and recovers from). */
#define REGEXP_GUARD_BYTES 32u
typedef struct {
    size_t calls;
    size_t refuse_from;
    size_t live;
    unsigned corrupted;
    size_t refuse_min;
    size_t refuse_count;
} RegexpGuardState;

typedef struct {
    size_t size;
    size_t pad;
} RegexpGuardHeader;

static bool regexp_guard_intact(const RegexpGuardHeader *header)
{
    const unsigned char *guard =
        (const unsigned char *)(header + 1) + header->size;
    for (size_t i = 0; i < REGEXP_GUARD_BYTES; i++)
        if (guard[i] != 0xffu) return false;
    return true;
}

static void *regexp_guard_place(RegexpGuardState *state,
                                RegexpGuardHeader *header, size_t old_size,
                                size_t size)
{
    if (header == NULL) return NULL;
    header->size = size;
    unsigned char *user = (unsigned char *)(header + 1);
    if (size > old_size)
        memset(user + old_size, 0xff, size - old_size);
    memset(user + size, 0xff, REGEXP_GUARD_BYTES);
    (void) state;
    return user;
}

static bool regexp_guard_refuse(RegexpGuardState *state, size_t size)
{
    size_t call = state->calls++;
    return call >= state->refuse_from && size >= state->refuse_min
        && (state->refuse_count == 0
            || call - state->refuse_from < state->refuse_count);
}

static void *regexp_guard_malloc(JSMallocState *ms, size_t size)
{
    RegexpGuardState *state = ms->opaque;
    if (regexp_guard_refuse(state, size)) return NULL;
    RegexpGuardHeader *header =
        malloc(sizeof(*header) + size + REGEXP_GUARD_BYTES);
    if (header == NULL) return NULL;
    state->live++;
    return regexp_guard_place(state, header, 0, size);
}

static void regexp_guard_free(JSMallocState *ms, void *ptr)
{
    RegexpGuardState *state = ms->opaque;
    if (ptr == NULL) return;
    RegexpGuardHeader *header = (RegexpGuardHeader *)ptr - 1;
    if (!regexp_guard_intact(header)) state->corrupted++;
    state->live--;
    free(header);
}

static void *regexp_guard_realloc(JSMallocState *ms, void *ptr, size_t size)
{
    RegexpGuardState *state = ms->opaque;
    if (ptr == NULL) return regexp_guard_malloc(ms, size);
    if (size == 0) {
        regexp_guard_free(ms, ptr);
        return NULL;
    }
    RegexpGuardHeader *header = (RegexpGuardHeader *)ptr - 1;
    if (!regexp_guard_intact(header)) state->corrupted++;
    size_t old_size = header->size;
    if (size > old_size && regexp_guard_refuse(state, size)) return NULL;
    RegexpGuardHeader *moved =
        realloc(header, sizeof(*header) + size + REGEXP_GUARD_BYTES);
    if (moved == NULL) return NULL;
    return regexp_guard_place(state, moved, old_size, size);
}

static size_t regexp_guard_usable_size(const void *ptr)
{
    (void) ptr;
    return 0;
}

static const JSMallocFunctions regexp_guard_functions = {
    regexp_guard_malloc, regexp_guard_free, regexp_guard_realloc,
    regexp_guard_usable_size,
};

static int run_capture_spare_pressure(void)
{
    static const char seed[] = "(()=>{let captured = 7; return () => captured})()";
#if !defined(__SANITIZE_ADDRESS__)
    /* A refusal that releases the spare can open a slot in a full arena
       without returning any backing bytes. This same request can use it.
       Sweep the small size classes instead of exposing JSVarRef's ABI. */
    bool recovered = false;
    for (size_t size = 8; size <= 64 && !recovered; size += 8) {
        RegexpGuardState state = { .refuse_from = SIZE_MAX };
        JSRuntime *rt = JS_NewRuntime2(&regexp_guard_functions, &state);
        JSContext *ctx = rt ? JS_NewContext(rt) : NULL;
        if (!ctx) { if (rt) JS_FreeRuntime(rt); return 1; }
        JS_RunGC(rt);
        JSValue closure = JS_Eval(ctx, seed, sizeof(seed) - 1,
                                  "<small-capture>", JS_EVAL_TYPE_GLOBAL);
        bool ok = JS_IsFunction(ctx, closure);
        JS_FreeValue(ctx, closure);
        state.refuse_from = state.calls;
        void *held[512];
        size_t count = 0;
        while (ok && count < sizeof(held) / sizeof(held[0])) {
            size_t before = state.calls;
            void *block = js_malloc_rt(rt, size);
            if (!block) break;
            held[count++] = block;
            if (state.calls != before) { recovered = true; break; }
        }
        state.refuse_from = SIZE_MAX;
        while (count) js_free_rt(rt, held[--count]);
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
        if (!ok || state.live || state.corrupted) return 1;
    }
    if (!recovered) {
        fprintf(stderr, "capture spare did not serve the pending small allocation\n");
        return 1;
    }
#endif
    for (unsigned mode = 0; mode < 3; mode++) {
        RegexpGuardState state = { .refuse_from = SIZE_MAX };
        JSRuntime *rt = JS_NewRuntime2(&regexp_guard_functions, &state);
        JSContext *ctx = rt ? JS_NewContext(rt) : NULL;
        if (!ctx) {
            if (rt) JS_FreeRuntime(rt);
            return 1;
        }
        unsigned char *old = mode ? js_malloc_rt(rt, 4096) : NULL;
        if (old)
            old[0] = 0x5a;
        JS_RunGC(rt);
        JSValue closure = JS_Eval(ctx, seed, sizeof(seed) - 1,
                                  "<dead-capture>", JS_EVAL_TYPE_GLOBAL);
        bool okay = JS_IsFunction(ctx, closure) && (!mode || old);
        JS_FreeValue(ctx, closure); /* leaves one dead cell, not a live value */
        if (okay) {
            size_t start = state.calls;
            state.refuse_from = start;
            state.refuse_count = mode == 2 ? 2u : 1u;
            unsigned char *result = mode ? js_realloc_rt(rt, old, 8192)
                                         : js_malloc_rt(rt, 8192);
            state.refuse_from = SIZE_MAX;
            okay = state.calls == start + 2
                && ((result != NULL) == (mode != 2));
            if (mode)
                okay = okay && (result ? result[0] : old[0]) == 0x5a;
            js_free_rt(rt, result ? result : old);
        } else if (old) {
            js_free_rt(rt, old);
        }
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
        if (!okay || state.live != 0 || state.corrupted) {
            fprintf(stderr, "capture spare backing refusal mode=%u live=%zu\n",
                    mode, state.live);
            return 1;
        }
    }
    return 0;
}

static int run_regexp_name_refusals(void)
{
    /* The name is longer than the instructions, forcing a final growth
       after the compiler has already emitted the match. */
    static const char pattern[] =
        "(?<abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789>a)";
    RegexpGuardState state = { .refuse_from = (size_t)-1 };
    JSRuntime *rt = JS_NewRuntime2(&regexp_guard_functions, &state);
    if (!rt) return 1;
    JS_SetMaxStackSize(rt, test_stack_limit());
    JSContext *ctx = JS_NewContext(rt);
    if (!ctx) { JS_FreeRuntime(rt); return 1; }
    bool done = false;
    int failed = 0;
    for (unsigned i = 1; i <= 64 && !done; i++) {
        char error[128] = {0};
        int length = -1;
        JS_TestRefuseAllocation(i);
        uint8_t *code = lre_compile(&length, error, sizeof(error), pattern,
                                    sizeof(pattern) - 1, 0, ctx);
        bool refused = !JS_TestRefusalPending();
        JS_TestRefuseAllocation(0);
        done = !refused;
        if (refused ? (code || length || !error[0])
                    : (!code || length <= 0 || !(lre_get_flags(code) & LRE_FLAG_NAMED_GROUPS))) {
            fprintf(stderr, "regexp name allocation %u: refused=%d length=%d error=%s\n",
                    i, refused, length, error);
            failed = 1;
        }
        lre_realloc(ctx, code, 0);
    }
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    return failed || !done || state.live || state.corrupted;
}

/* One RegExp construction with growth refused from host allocation number
   `refuse_after` on (counted from the call).  Returns 0 when the compile
   either succeeds or raises cleanly with every guard intact; *completed
   reports whether the refusal point lay past the compile. */
static int run_regexp_compile_refusal(size_t refuse_after, bool *completed)
{
    RegexpGuardState state = { 0, (size_t) -1, 0, 0 };
    JSRuntime *runtime = JS_NewRuntime2(&regexp_guard_functions, &state);
    if (runtime == NULL) return 1;
    JS_SetMaxStackSize(runtime, test_stack_limit());
    JSContext *context = JS_NewContext(runtime);
    if (context == NULL) { JS_FreeRuntime(runtime); return 1; }
    /* A class with properties of strings compiles through the string-list
       emitter: one split/goto pair per string, patched as it goes. */
    static const char maker[] =
        "(function(){return new RegExp('\\\\p{RGI_Emoji}|:([a-z0-9_]+):',"
        "'giv')})";
    JSValue make = JS_Eval(context, maker, sizeof(maker) - 1u,
                           "<regexp-refusal>", JS_EVAL_TYPE_GLOBAL);
    int failed = JS_IsException(make);
    if (!failed) {
        JSValue tester = JS_UNDEFINED;
        state.refuse_from = state.calls + refuse_after;
        JSValue regexp = JS_Call(context, make, JS_UNDEFINED, 0, NULL);
        *completed = !JS_IsException(regexp);
        state.refuse_from = (size_t) -1;
        if (JS_IsException(regexp)) {
            JSValue exception = JS_GetException(context);
            JS_FreeValue(context, exception);
        } else {
            /* A compile that fit must also match correctly. */
            static const char check[] =
                "(function(r){return '\\u{1F600} :ok:'.match(r).join()})";
            tester = JS_Eval(context, check, sizeof(check) - 1u,
                             "<regexp-check>", JS_EVAL_TYPE_GLOBAL);
            JSValue result = JS_IsException(tester) ? JS_EXCEPTION
                : JS_Call(context, tester, JS_UNDEFINED, 1, &regexp);
            const char *text = JS_IsException(result) ? NULL
                : JS_ToCString(context, result);
            failed = text == NULL || strcmp(text, "\xF0\x9F\x98\x80,:ok:") != 0;
            if (failed)
                fprintf(stderr, "regexp refusal: match was %s\n",
                        text == NULL ? "(exception)" : text);
            JS_FreeCString(context, text);
            JS_FreeValue(context, result);
        }
        JS_FreeValue(context, tester);
        JS_FreeValue(context, regexp);
    }
    JS_FreeValue(context, make);
    JS_FreeContext(context);
    JS_FreeRuntime(runtime);
    if (state.corrupted != 0) {
        fprintf(stderr,
                "regexp refusal after %zu allocations overran %u block(s)\n",
                refuse_after, state.corrupted);
        failed = 1;
    }
    if (state.live != 0) failed = 1;
    return failed;
}

/* A large function body whose compile runs every bytecode pass: forward
   and backward jumps of every size (labels, loops, switch, try/catch,
   optional chains), atoms the peephole optimizer rewrites or drops
   (typeof comparisons, .length, push/drop pairs), and enough source lines
   for a long line table. */
static char *function_compile_source(unsigned blocks)
{
    size_t capacity = 2048u + (size_t) blocks * 720u;
    char *source = malloc(capacity);
    if (source == NULL) return NULL;
    size_t used = (size_t) snprintf(source, capacity,
        "var gl = 5;\n"
        "function big(a) {\n  var o = {}, s = 0, t = '';\n"
        "  for (var i = 0; i < a; i++) {\n");
    for (unsigned b = 0; b < blocks && used < capacity; b++) {
        used += (size_t) snprintf(source + used, capacity - used,
            "    L%u: { if (typeof a === 'undefined') break L%u;\n"
            "      o.p%u = (o.p%u || 0) + i; s += o.p%u; 'unused';\n"
            "      if (s > 1e9) { t += 'big'; } else if (s < -1e9) t += 's';"
            " else t += '%u';\n"
            "      switch ((i + %u) & 3) { case 0: s++; break; case 1: s--;"
            " break; case 2: s += 2; break; default: s -= 2; }\n"
            "      for (var j%u = 0; j%u < 2; j%u++) { if (j%u === 1) continue;"
            " s += j%u + t.length; }\n"
            "      try { s += o?.q%u?.r ?? %u; } catch (e) { s = -1; }\n"
            "      s += ((x) => x + i + o.p%u + gl)(1);\n"
            "      s = a ? s : -s; }\n",
            b, b, b, b, b, b % 10u, b, b, b, b, b, b, b, b, b);
    }
    /* once: classes (constructor patch, private brand), for-in/of (moved
       loop code), defaulted destructuring, a switch default patch and
       closures two levels deep */
    used += (size_t) snprintf(source + used, capacity - used,
        "  }\n"
        "  class C { #p = 1; constructor(v) { this.v = v; }\n"
        "    get p() { return this.#p + this.v; } }\n"
        "  for (var k in o) s += k.length;\n"
        "  for (var v of [1, 2]) s += v;\n"
        "  var { a1 = 1, b1 = 2 } = o; s += a1 + b1;\n"
        "  switch (s & 1) { default: s += 1; case 5: s += 2; }\n"
        "  var f = function(y) { return function(z) { return y + z + a + gl; };"
        " };\n"
        "  s += new C(2).p + f(1)(2);\n"
        "  return s + ':' + t.length;\n}\n");
    if (used >= capacity) { free(source); return NULL; }
    return source;
}

/* Refused growth while a function is compiled must fail the compile with
   "out of memory" or, when the refusal is survivable, produce a function
   that runs correctly; it must never write past the end of a buffer that
   did not grow (resolve_labels() moved the code after a short jump by a
   negative length - a saved GitLab page lazily compiling a large function
   under the PSP page ceiling crashed in that memmove), leave the parser's
   scope stack unbalanced (an unchecked push_scope() made the matching pop
   leave the parent scope; the scope index -1 then read far outside the
   scope array and looped forever), keep a closure variable or constant
   pool index of -1, or report a SyntaxError for a full heap.
   One fresh runtime per refusal point: the function big() is defined
   lazily (its body compiles on the first call) or eagerly (the refusal
   covers the script's compile), allocation `point` of that call and
   either every later one or only that one are refused, for every request
   or only requests of at least `refuse_min` bytes. Returns 0 when clean;
   *reached tells whether the call made allocation `point` at all. */
static int run_function_compile_refusal_point(const char *source,
                                              const char *expected,
                                              size_t refuse_min,
                                              size_t refuse_count, bool lazy,
                                              size_t point, bool *reached)
{
    RegexpGuardState state = { 0, (size_t) -1, 0, 0, 0, 0 };
    JSRuntime *runtime = JS_NewRuntime2(&regexp_guard_functions, &state);
    if (runtime == NULL) return 1;
    JS_SetMaxStackSize(runtime, test_stack_limit());
    /* only what big() uses: thousands of runtimes are made */
    JSContext *context = JS_NewContextRaw(runtime);
    if (context == NULL || JS_AddIntrinsicBaseObjects(context) != 0
        || JS_AddIntrinsicEval(context) != 0) {
        if (context != NULL) JS_FreeContext(context);
        JS_FreeRuntime(runtime);
        return 1;
    }
    int failed = 0;
    static const char call[] = "big(3)";
    JSLazyFunctionStats before, after;
    JSValue result = JS_UNDEFINED, big = JS_UNDEFINED;
    if (lazy) {
        JS_SetLazyFunctionThreshold(runtime, 1u);
        JSValue defined = JS_Eval(context, source, strlen(source),
                                  "<compile-lazy>", JS_EVAL_TYPE_GLOBAL);
        failed = JS_IsException(defined);
        JS_FreeValue(context, defined);
        JSValue global = JS_GetGlobalObject(context);
        big = JS_GetPropertyStr(context, global, "big");
        JS_FreeValue(context, global);
    } else {
        JS_SetLazyFunctionThreshold(runtime, 0u);
    }
    JS_GetLazyFunctionStats(runtime, &before);
    size_t start = state.calls;
    if (!failed) {
        state.refuse_min = refuse_min;
        state.refuse_count = refuse_count;
        state.refuse_from = start + point;
        if (!lazy) {
            JSValue defined = JS_Eval(context, source, strlen(source),
                                      "<compile-eager>", JS_EVAL_TYPE_GLOBAL);
            if (JS_IsException(defined)) result = JS_EXCEPTION;
            JS_FreeValue(context, defined);
        }
        if (lazy) {
            /* called directly: the first allocations are the compile's */
            JSValue three = JS_NewInt32(context, 3);
            result = JS_Call(context, big, JS_UNDEFINED, 1, &three);
        } else if (!JS_IsException(result)) {
            result = JS_Eval(context, call, sizeof(call) - 1u,
                             "<compile-call>", JS_EVAL_TYPE_GLOBAL);
        }
        state.refuse_from = (size_t) -1;
        *reached = state.calls - start > point;
    }
    JS_GetLazyFunctionStats(runtime, &after);
    if (!failed && JS_IsException(result)) {
        JSValue exception = JS_GetException(context);
        /* An error object may not fit at all (nothing, or null, is thrown
           then); anything else must be an honest "out of memory", not a
           syntax error or a broken body. */
        const char *text = JS_IsUninitialized(exception)
            || JS_IsNull(exception) ? NULL : JS_ToCString(context, exception);
        if (text != NULL && strstr(text, "out of memory") == NULL) {
            fprintf(stderr, "compile refused at %zu (min %zu, count %zu, "
                    "%s) reported \"%s\"\n", point, refuse_min, refuse_count,
                    lazy ? "lazy" : "eager", text);
            failed = 1;
        }
        if (lazy && text != NULL && after.compiled == before.compiled
            && after.memory_failures == before.memory_failures) {
            fprintf(stderr, "lazy compile refused at %zu (min %zu, count "
                    "%zu) was not counted as a memory failure\n", point,
                    refuse_min, refuse_count);
            failed = 1;
        }
        JS_FreeCString(context, text);
        JS_FreeValue(context, exception);
        /* with memory back, the function compiles and runs */
        if (!lazy) {
            JSValue defined = JS_Eval(context, source, strlen(source),
                                      "<compile-eager>", JS_EVAL_TYPE_GLOBAL);
            JS_FreeValue(context, defined);
        }
        result = JS_Eval(context, call, sizeof(call) - 1u, "<compile-call>",
                         JS_EVAL_TYPE_GLOBAL);
    }
    if (!failed) {
        const char *text = JS_IsException(result) ? NULL
            : JS_ToCString(context, result);
        if (text == NULL || strcmp(text, expected) != 0) {
            fprintf(stderr, "compile refused at %zu (min %zu, count %zu, %s):"
                    " big(3) was %s, not %s\n", point, refuse_min,
                    refuse_count, lazy ? "lazy" : "eager",
                    text == NULL ? "(exception)" : text, expected);
            failed = 1;
        }
        JS_FreeCString(context, text);
    }
    JS_FreeValue(context, result);
    JS_FreeValue(context, big);
    JS_FreeContext(context);
    JS_FreeRuntime(runtime);
    if (state.corrupted != 0 || state.live != 0) {
        fprintf(stderr, "compile refused at %zu (min %zu, count %zu, %s): "
                "%u block(s) overrun, %zu leaked\n", point, refuse_min,
                refuse_count, lazy ? "lazy" : "eager", state.corrupted,
                state.live);
        failed = 1;
    }
    return failed;
}

/* Many three-part loop heads with names not seen before: the parser's
   lookahead scan of each `for (...)` head is the first to intern them, so
   a refused allocation can land inside the scan, before it has seen the
   ';' that tells the loop from a for-in/of. */
static char *for_heads_source(unsigned loops)
{
    size_t capacity = 256u + (size_t) loops * 120u;
    char *source = malloc(capacity);
    if (source == NULL) return NULL;
    size_t used = (size_t) snprintf(source, capacity,
        "function big(a) {\n  var s = 0;\n");
    for (unsigned n = 0; n < loops && used < capacity; n++)
        used += (size_t) snprintf(source + used, capacity - used,
            "  for (var headName%u = %u; headName%u < %u + 1; headName%u++)"
            " s += a + headName%u;\n", n, n, n, n, n, n);
    used += (size_t) snprintf(source + used, capacity - used,
        "  return s + ':' + a;\n}\n");
    if (used >= capacity) { free(source); return NULL; }
    return source;
}

/* Every refusal point of one source and refusal kind (see above), until
   the call makes no allocation at the point; *points is their number. */
static int run_function_compile_refusal(bool for_heads, size_t refuse_min,
                                        size_t refuse_count, bool lazy,
                                        size_t *points)
{
    char *source = for_heads ? for_heads_source(400u)
        : function_compile_source(24u);
    if (source == NULL) return 1;
    int failed = 0;
    /* The reference result, with nothing refused. */
    char *expected = NULL;
    {
        JSRuntime *runtime = JS_NewRuntime();
        JSContext *context = runtime ? JS_NewContext(runtime) : NULL;
        if (context != NULL) {
            JS_SetMaxStackSize(runtime, test_stack_limit());
            JSValue defined = JS_Eval(context, source, strlen(source),
                                      "<compile-reference>",
                                      JS_EVAL_TYPE_GLOBAL);
            JSValue result = JS_IsException(defined) ? JS_EXCEPTION
                : JS_Eval(context, "big(3)", 6u, "<compile-call>",
                          JS_EVAL_TYPE_GLOBAL);
            JS_FreeValue(context, defined);
            const char *text = JS_IsException(result) ? NULL
                : JS_ToCString(context, result);
            expected = text == NULL ? NULL : strdup(text);
            JS_FreeCString(context, text);
            JS_FreeValue(context, result);
            JS_FreeContext(context);
        }
        if (runtime != NULL) JS_FreeRuntime(runtime);
    }
    if (expected == NULL) failed = 1;
    size_t point = 0;
    for (bool reached = true; !failed && reached; point++) {
        reached = false;
        failed = run_function_compile_refusal_point(
            source, expected, refuse_min, refuse_count, lazy, point,
            &reached);
    }
    *points = point;
    free(expected);
    free(source);
    return failed;
}

static int run_context_creation_refusals(void)
{
    for (unsigned raw = 0; raw < 2; raw++) {
        for (unsigned once = 0; once < 2; once++) {
            bool reached = true;
            size_t point;
            for (point = 0; reached && point < 8192; point++) {
                RegexpGuardState state = { .refuse_from = SIZE_MAX };
                JSRuntime *runtime = JS_NewRuntime2(&regexp_guard_functions, &state);
                if (runtime == NULL) return 1;
                size_t start = state.calls;
                state.refuse_from = start + point;
                state.refuse_count = once ? 1u : 0u;
                fprintf(stderr, "context boundary raw=%u once=%u point=%zu\n",
                        raw, once, point);
                JSContext *context = raw ? JS_NewContextRaw(runtime) : JS_NewContext(runtime);
                reached = state.calls > start + point;
                state.refuse_from = SIZE_MAX;
                bool okay = true;
                if (context != NULL) {
                    JSValue object = JS_NewObject(context);
                    okay = !JS_IsException(object);
                    JS_FreeValue(context, object);
                    JS_FreeContext(context);
                }
                JS_FreeRuntime(runtime);
                if (!okay || state.corrupted != 0 || state.live != 0) {
                    fprintf(stderr, "context refusal raw=%u once=%u point=%zu live=%zu\n",
                            raw, once, point, state.live);
                    return 1;
                }
            }
            if (reached) return 1;
            printf("context-refusal raw=%u once=%u points=%zu\n", raw, once, point);
        }
    }
    return 0;
}

static JSValue autoinit_fixture_function(JSContext *context, JSValueConst self,
                                         int argc, JSValueConst *argv)
{
    (void) context; (void) self; (void) argc; (void) argv;
    return JS_UNDEFINED;
}

static int run_bigint_decrement(void)
{
    RegexpGuardState state = { .refuse_from = SIZE_MAX };
    JSRuntime *runtime = JS_NewRuntime2(&regexp_guard_functions, &state);
    JSContext *context = runtime ? JS_NewContext(runtime) : NULL;
    if (!context) return 1;
    const char source[] =
        "(()=>{const n=1n<<80n;let a=n,b=-n;--a;--b;"
        "return a===n-1n&&b===-n-1n})()";
    JSValue result = JS_Eval(context, source, sizeof(source) - 1,
                             "<bigint-decrement>", JS_EVAL_TYPE_GLOBAL);
    bool okay = !JS_IsException(result) && JS_ToBool(context, result) == 1;
    JS_FreeValue(context, result);
    if (JS_HasException(context))
        JS_FreeValue(context, JS_GetException(context));
    JS_FreeContext(context);
    JS_FreeRuntime(runtime);
    if (!okay) fprintf(stderr, "wide bigint decrement changed the wrong amount\n");
    return !okay || state.corrupted || state.live;
}

static int run_inherited_autoinit_refusals(void)
{
    unsigned refusals = 0;
    bool reached = true;
    for (size_t point = 0; reached && point < 64; point++) {
        RegexpGuardState state = { .refuse_from = SIZE_MAX };
        JSRuntime *runtime = JS_NewRuntime2(&regexp_guard_functions, &state);
        JSContext *context = runtime ? JS_NewContext(runtime) : NULL;
        if (!context) return 1;
        JSValue prototype = JS_NewObject(context);
        char names[128][24];
        JSCFunctionListEntry entries[128];
        JSValue children[128], values[128];
        for (unsigned i = 0; i < 128; i++) {
            snprintf(names[i], sizeof(names[i]), "lazyInherited%u", i);
            entries[i] = (JSCFunctionListEntry) JS_CFUNC_DEF(
                names[i], 0, autoinit_fixture_function);
            children[i] = JS_NewObjectProto(context, prototype);
            values[i] = JS_NewObject(context);
            if (JS_IsException(children[i]) || JS_IsException(values[i])) return 1;
        }
        if (JS_SetPropertyFunctionList(context, prototype, entries, 128) < 0)
            return 1;
        size_t start = state.calls;
        state.refuse_from = start + point;
        for (unsigned i = 0; i < 128; i++) {
            if (JS_SetPropertyStr(context, children[i], names[i], values[i]) < 0) {
                refusals++;
                JS_FreeValue(context, JS_GetException(context));
            }
        }
        reached = state.calls > start + point;
        state.refuse_from = SIZE_MAX;
        /* The write consumes its value even if materializing the inherited
           lazy property fails. The prototype must remain retryable. */
        bool okay = true;
        for (unsigned i = 0; i < 128; i++) {
            JSValue retry = JS_GetPropertyStr(context, prototype, names[i]);
            okay = JS_IsFunction(context, retry) && okay;
            JS_FreeValue(context, retry);
            JS_FreeValue(context, children[i]);
        }
        JS_FreeValue(context, prototype);
        JS_FreeContext(context);
        JS_FreeRuntime(runtime);
        if (!okay || state.corrupted || state.live) {
            fprintf(stderr, "inherited autoinit point=%zu live=%zu\n",
                    point, state.live);
            return 1;
        }
    }
    return reached || !refusals;
}

static int run_global_autoinit_refusals(void)
{
    for (unsigned once = 0; once < 2; once++) {
        bool reached = true;
        size_t point;
        for (point = 0; reached && point < 64; point++) {
            RegexpGuardState state = { .refuse_from = SIZE_MAX };
            JSRuntime *runtime = JS_NewRuntime2(&regexp_guard_functions, &state);
            JSContext *context = runtime == NULL ? NULL : JS_NewContext(runtime);
            if (context == NULL) return 1;
            JSValue global = JS_GetGlobalObject(context);
            /* A single built-in may fit in existing arenas. Materialize
               enough lazy global functions to cross every arena boundary. */
            char names[128][24];
            JSCFunctionListEntry entries[128];
            for (unsigned i = 0; i < 128; i++) {
                snprintf(names[i], sizeof(names[i]), "autoinitFixture%u", i);
                entries[i] = (JSCFunctionListEntry) JS_CFUNC_DEF(
                    names[i], 0, autoinit_fixture_function);
            }
            if (JS_SetPropertyFunctionList(context, global, entries, 128) < 0)
                return 1;
            size_t start = state.calls;
            state.refuse_from = start + point;
            state.refuse_count = once ? 1u : 0u;
            bool okay = true;
            for (unsigned i = 0; i < 128; i++) {
                JSValue value = JS_GetPropertyStr(context, global, names[i]);
                bool exception = JS_IsException(value);
                okay = exception || JS_IsFunction(context, value);
                JS_FreeValue(context, value);
                if (exception || !okay) break;
            }
            reached = state.calls > start + point;
            state.refuse_from = SIZE_MAX;
            if (JS_HasException(context)) {
                JSValue exception = JS_GetException(context);
                okay = !JS_IsUndefined(exception);
                JS_FreeValue(context, exception);
            }
            /* A refused materialization keeps the property lazy: once
               memory is available every name is still a function, on the
               global (variable references) and on an ordinary object. */
            JS_RunGC(runtime);
            for (unsigned i = 0; okay && i < 128; i++) {
                JSValue value = JS_GetPropertyStr(context, global, names[i]);
                okay = JS_IsFunction(context, value);
                JS_FreeValue(context, value);
                if (!okay)
                    fprintf(stderr, "global autoinit %s lost after refusal\n",
                            names[i]);
            }
            JSValue holder = JS_NewObject(context);
            okay = okay && !JS_IsException(holder)
                && JS_SetPropertyFunctionList(context, holder, entries, 128) == 0;
            if (okay) {
                state.refuse_from = state.calls + point;
                state.refuse_count = once ? 1u : 0u;
                for (unsigned i = 0; i < 128; i++) {
                    JSValue value = JS_GetPropertyStr(context, holder, names[i]);
                    bool exception = JS_IsException(value);
                    JS_FreeValue(context, value);
                    if (exception) break;
                }
                state.refuse_from = SIZE_MAX;
                if (JS_HasException(context))
                    JS_FreeValue(context, JS_GetException(context));
                JS_RunGC(runtime);
                for (unsigned i = 0; okay && i < 128; i++) {
                    JSValue value = JS_GetPropertyStr(context, holder, names[i]);
                    okay = JS_IsFunction(context, value);
                    JS_FreeValue(context, value);
                    if (!okay)
                        fprintf(stderr, "object autoinit %s lost after refusal\n",
                                names[i]);
                }
            }
            JS_FreeValue(context, holder);
            JS_FreeValue(context, global);
            JS_FreeContext(context);
            JS_FreeRuntime(runtime);
            if (!okay || state.corrupted != 0 || state.live != 0) {
                fprintf(stderr, "global autoinit refusal once=%u point=%zu live=%zu\n",
                        once, point, state.live);
                return 1;
            }
        }
        if (reached) return 1;
    }
    return 0;
}

static int run_function_metadata_refusals(void)
{
    for (unsigned mutation = 0; mutation < 2; mutation++) {
        for (unsigned once = 0; once < 2; once++) {
            bool reached = true;
            unsigned refusals = 0;
            for (size_t point = 0; reached && point < 128; point++) {
                RegexpGuardState state = { .refuse_from = SIZE_MAX };
                JSRuntime *runtime = JS_NewRuntime2(&regexp_guard_functions, &state);
                JSContext *context = runtime ? JS_NewContext(runtime) : NULL;
                if (!context) return 1;
                JS_SetMaxStackSize(runtime, test_stack_limit());
                const char source[] =
                    "(function(){const a=[];for(let i=0;i<512;i++)"
                    "a.push({get:()=>1}.get);return a})";
                const char change[] =
                    "(function(a){const d={value:71};"
                    "for(let i=0;i<a.length;i++)Object.defineProperty(a[i],'name',d);"
                    "return a})";
                JSValue factory = JS_Eval(context, source, sizeof(source)-1,
                    "<metadata-create-refusal>", JS_EVAL_TYPE_GLOBAL);
                JSValue mutator = JS_Eval(context, change, sizeof(change)-1,
                    "<metadata-change-refusal>", JS_EVAL_TYPE_GLOBAL);
                if (JS_IsException(factory) || JS_IsException(mutator)) return 1;
                JSValue functions = mutation
                    ? JS_Call(context, factory, JS_UNDEFINED, 0, NULL)
                    : JS_UNDEFINED;
                if (JS_IsException(functions)) return 1;
                size_t start = state.calls;
                state.refuse_from = start + point;
                state.refuse_count = once ? 1u : 0u;
                JSValue result = mutation
                    ? JS_Call(context, mutator, JS_UNDEFINED, 1, &functions)
                    : JS_Call(context, factory, JS_UNDEFINED, 0, NULL);
                reached = state.calls > start + point;
                state.refuse_from = SIZE_MAX;
                bool okay = true;
                if (JS_IsException(result)) {
                    refusals++;
                    JSValue exception = JS_GetException(context);
                    okay = !JS_IsUndefined(exception);
                    JS_FreeValue(context, exception);
                }
                JSValueConst list = mutation ? functions : result;
                if (JS_IsObject(list)) {
                    JS_RunGC(runtime);
                    for (unsigned i = 0; i < 512 && okay; i++) {
                        JSValue f = JS_GetPropertyUint32(context, list, i);
                        JSValue name = JS_GetPropertyStr(context, f, "name");
                        JSValue called = JS_Call(context, f, JS_UNDEFINED, 0, NULL);
                        int32_t value = 0;
                        okay = JS_ToInt32(context, &value, called) == 0 && value == 1;
                        if (JS_VALUE_GET_TAG(name) == JS_TAG_INT) {
                            okay = okay && mutation && JS_VALUE_GET_INT(name) == 71;
                        } else {
                            const char *text = JS_IsString(name)
                                ? JS_ToCString(context, name) : NULL;
                            okay = okay && text && !strcmp(text, "get");
                            JS_FreeCString(context, text);
                        }
                        JS_FreeValue(context, name);
                        JS_FreeValue(context, called);
                        JS_FreeValue(context, f);
                    }
                }
                JS_FreeValue(context, result);
                JS_FreeValue(context, functions);
                JS_FreeValue(context, factory);
                JS_FreeValue(context, mutator);
                JS_RunGC(runtime);
                JS_FreeContext(context);
                JS_FreeRuntime(runtime);
                if (!okay || state.live || state.corrupted) {
                    fprintf(stderr, "metadata refusal mutation=%u once=%u point=%zu live=%zu\n",
                            mutation, once, point, state.live);
                    return 1;
                }
            }
            if (reached || !refusals) return 1;
        }
    }
    return 0;
}

static int run_single_capture_refusals(void)
{
    for (unsigned once = 0; once < 2; once++) {
        bool reached = true;
        unsigned refusals = 0;
        for (size_t point = 0; reached && point < 512; point++) {
            RegexpGuardState state = { .refuse_from = SIZE_MAX };
            JSRuntime *runtime = JS_NewRuntime2(&regexp_guard_functions, &state);
            JSContext *context = runtime ? JS_NewContext(runtime) : NULL;
            if (!context) return 1;
            JS_SetMaxStackSize(runtime, test_stack_limit());
            const char source[] =
                "(function(){let x={};const a=[];"
                "for(let i=0;i<32;i++)a.push(()=>x);"
                "x.a=a;return a})";
            JSValue factory = JS_Eval(context, source, sizeof(source)-1,
                "<capture-refusal>", JS_EVAL_TYPE_GLOBAL);
            if (JS_IsException(factory)) return 1;
            size_t start = state.calls;
            state.refuse_from = start + point;
            state.refuse_count = once ? 1u : 0u;
            JS_SetGCThreshold(runtime, 0);
            JSValue captures = JS_Call(context, factory, JS_UNDEFINED, 0, NULL);
            reached = state.calls > start + point;
            state.refuse_from = SIZE_MAX;
            bool okay = true;
            if (JS_IsException(captures)) {
                refusals++;
                JSValue exception = JS_GetException(context);
                okay = !JS_IsUndefined(exception);
                JS_FreeValue(context, exception);
            } else {
                JS_RunGC(runtime);
                JSValue closure = JS_GetPropertyUint32(context, captures, 31);
                JSValue value = JS_Call(context, closure, JS_UNDEFINED, 0, NULL);
                okay = JS_IsObject(value);
                JS_FreeValue(context, value);
                JS_FreeValue(context, closure);
            }
            JS_FreeValue(context, captures);
            JS_FreeValue(context, factory);
            JS_RunGC(runtime);
            JS_FreeContext(context);
            JS_FreeRuntime(runtime);
            if (!okay || state.live || state.corrupted) {
                fprintf(stderr, "capture refusal once=%u point=%zu live=%zu\n",
                        once, point, state.live);
                return 1;
            }
        }
        if (reached || !refusals) return 1;
    }
    return 0;
}

static int run_bound_function_refusals(void)
{
    bool reached = true;
    unsigned refusals = 0;
    for (size_t point = 0; reached && point < 64; point++) {
        RegexpGuardState state = { .refuse_from = SIZE_MAX };
        JSRuntime *runtime = JS_NewRuntime2(&regexp_guard_functions, &state);
        JSContext *context = runtime == NULL ? NULL : JS_NewContext(runtime);
        if (context == NULL) return 1;
        const char source[] = "(function(){return arguments.length})";
        JSValue target = JS_Eval(context, source, sizeof(source) - 1,
                                 "<bind-refusal>", JS_EVAL_TYPE_GLOBAL);
        JSValue bind = JS_GetPropertyStr(context, target, "bind");
        if (JS_IsException(target) || JS_IsException(bind)) return 1;
        JSValue args[257];
        args[0] = JS_NULL;
        for (size_t i = 1; i < 257; i++) args[i] = JS_NewInt32(context, (int)i);
        size_t start = state.calls;
        state.refuse_from = start + point;
        JSValue bound = JS_Call(context, bind, target, 257, args);
        reached = state.calls > start + point;
        state.refuse_from = SIZE_MAX;
        bool okay = true;
        if (JS_IsException(bound)) {
            refusals++;
            JSValue exception = JS_GetException(context);
            okay = !JS_IsUndefined(exception);
            JS_FreeValue(context, exception);
        } else {
            JSValue result = JS_Call(context, bound, JS_UNDEFINED, 0, NULL);
            int32_t length = 0;
            okay = !JS_IsException(result)
                && JS_ToInt32(context, &length, result) == 0 && length == 256;
            JS_FreeValue(context, result);
        }
        JS_FreeValue(context, bound);
        JS_FreeValue(context, bind);
        JS_FreeValue(context, target);
        JS_RunGC(runtime);
        JS_FreeContext(context);
        JS_FreeRuntime(runtime);
        if (!okay || state.live != 0 || state.corrupted != 0) return 1;
    }
    return reached || refusals == 0;
}

static int run_set_prototype_refusals(void)
{
    size_t refusals = 0, successes = 0;
    for (size_t boundary = 0; boundary < 4; boundary++) {
        Budget budget;
        budget_init(&budget, 4u * MIB);
        BudgetQuickJSPool *pool = budget_quickjs_pool_create(&budget);
        if (pool == NULL) return 1;
        JSRuntime *runtime = JS_NewRuntime2(budget_quickjs_pool_allocator(), pool);
        if (runtime == NULL) return 1;
        JSContext *context = JS_NewContext(runtime);
        if (context == NULL) return 1;
        JSValue target = JS_NewObject(context), sibling = JS_NewObject(context),
            prototype = JS_NewObject(context);
        int okay = !JS_IsException(target) && !JS_IsException(sibling)
            && !JS_IsException(prototype);
        /* Identical, shared shapes force copy-on-write. Make the clone
           larger than a small-allocation arena slot so refusal is observed
           by the host allocator, not absorbed by an existing arena. */
        for (unsigned property = 0; okay && property < 128; property++) {
            char name[32];
            snprintf(name, sizeof(name), "field%u", property);
            okay = JS_SetPropertyStr(context, target, name,
                        JS_NewUint32(context, property)) >= 0
                && JS_SetPropertyStr(context, sibling, name,
                        JS_NewUint32(context, property)) >= 0;
        }
        if (okay) {
            budget_inject_failure_after(&budget, boundary);
            int changed = JS_SetPrototype(context, target, prototype);
            budget_clear_failure_injection(&budget);
            JSValue actual = JS_GetPrototype(context, target);
            if (changed < 0) {
                refusals++;
                JSValue exception = JS_GetException(context);
                okay = !JS_IsNull(exception)
                    && JS_VALUE_GET_PTR(actual) != JS_VALUE_GET_PTR(prototype);
                JS_FreeValue(context, exception);
            } else {
                successes++;
                okay = JS_VALUE_GET_PTR(actual) == JS_VALUE_GET_PTR(prototype);
            }
            JS_FreeValue(context, actual);
        }
        JS_FreeValue(context, target);
        JS_FreeValue(context, sibling);
        JS_FreeValue(context, prototype);
        JS_FreeContext(context);
        JS_FreeRuntime(runtime);
        okay = budget_quickjs_pool_destroy(pool) && budget.current == 0 && okay;
        if (!okay) {
            fprintf(stderr, "setPrototype refusal boundary=%zu retained=%zu\n",
                    boundary, budget.current);
            return 1;
        }
    }
    return refusals != 0 && successes != 0 ? 0 : 1;
}

/* Stack text for an error is built after the error is thrown, and its
   allocation can be refused. That refusal must not replace the pending
   exception: an uncatchable interrupt whose stack capture was refused
   became a catchable "out of memory", and a page loop that caught errors
   at the heap wall kept running through every later interrupt (a census
   page spun for minutes, about 150,000 refusals a second). The allocator
   below refuses only fresh host blocks over 4 KiB once armed, so the
   error itself and the text buffer fit and the text string does not. */
typedef struct {
    bool armed;
    unsigned polls;
    unsigned refused;
} BacktraceGuard;

static void *backtrace_guard_malloc(JSMallocState *ms, size_t size)
{
    BacktraceGuard *guard = ms->opaque;
    if (guard->armed && size > 4096u) {
        guard->refused++;
        return NULL;
    }
    return malloc(size);
}

static void backtrace_guard_free(JSMallocState *ms, void *ptr)
{
    (void) ms;
    free(ptr);
}

static void *backtrace_guard_realloc(JSMallocState *ms, void *ptr,
                                     size_t size)
{
    (void) ms;
    if (size == 0) {
        free(ptr);
        return NULL;
    }
    return realloc(ptr, size);
}

static size_t backtrace_guard_usable_size(const void *ptr)
{
    (void) ptr;
    return 0;
}

static const JSMallocFunctions backtrace_guard_functions = {
    backtrace_guard_malloc, backtrace_guard_free, backtrace_guard_realloc,
    backtrace_guard_usable_size,
};

static int backtrace_guard_interrupt(JSRuntime *runtime, void *opaque)
{
    (void) runtime;
    BacktraceGuard *guard = opaque;
    if (!guard->armed) return 0;
    guard->polls++;
    return 1;
}

static JSValue backtrace_guard_arm(JSContext *context, JSValueConst self,
                                   int argc, JSValueConst *argv)
{
    (void) self; (void) argc; (void) argv;
    BacktraceGuard *guard = JS_GetRuntimeOpaque(JS_GetRuntime(context));
    guard->armed = true;
    return JS_UNDEFINED;
}

/* Source for the closure-variable table sweep, which is used where a
   function has 32 or more closure variables: a direct eval in a function
   with `count` locals (resolve_scope_var's eval scope), or a module
   exporting `count` top-level variables (find_closure_var). */
static char *closure_hash_source(unsigned count, bool module)
{
    size_t size = 128u + (size_t) count * 24u;
    char *text = malloc(size);
    if (text == NULL) return NULL;
    size_t at = (size_t) snprintf(text, size, module ? "export var "
                                  : "(function(){var ");
    for (unsigned i = 0; i < count; i++)
        at += (size_t) snprintf(text + at, size - at, "%sv%u=%u",
                                i ? "," : "", i, i);
    if (module) {
        snprintf(text + at, size - at, ";");
        return text;
    }
    at += (size_t) snprintf(text + at, size - at, ";return eval(\"");
    for (unsigned i = 0; i < count; i++)
        at += (size_t) snprintf(text + at, size - at, "%sv%u", i ? "+" : "", i);
    snprintf(text + at, size - at, "\");})()");
    return text;
}

/* Refuses allocation `nth` of one evaluation (a module: its compile), in
   a fresh runtime warmed by one evaluation so its atoms exist. Returns -1
   on a wrong result, else 1 when the refusal happened and the evaluation
   recovered, 0 otherwise; *reached is whether it got that far. */
static int closure_hash_point(const char *source, unsigned count, bool module,
                              unsigned nth, bool *reached)
{
    JSRuntime *runtime = JS_NewRuntime();
    JSContext *context = runtime ? JS_NewContext(runtime) : NULL;
    if (context == NULL) {
        if (runtime != NULL) JS_FreeRuntime(runtime);
        return -1;
    }
    JS_SetMaxStackSize(runtime, test_stack_limit());
    int flags = module ? JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY
        : JS_EVAL_TYPE_GLOBAL;
    int32_t expected = (int32_t) (count * (count - 1u) / 2u), sum = 0;
    int outcome = 0;
    for (int pass = 0; pass < 2 && outcome == 0; pass++) {
        JS_TestRefuseAllocation(pass ? nth : 0u);
        JSValue value = JS_Eval(context, source, strlen(source),
                                "<closure-hash>", flags);
        bool refused = pass && !JS_TestRefusalPending();
        JS_TestRefuseAllocation(0);
        if (pass) *reached = refused;
        if (JS_IsException(value)) {
            JS_FreeValue(context, JS_GetException(context));
            if (!refused) outcome = -1;
        } else if (!module && (JS_ToInt32(context, &sum, value) != 0
                               || sum != expected)) {
            outcome = -1;
        } else if (refused) {
            outcome = 1;
        }
        JS_FreeValue(context, value);
    }
    JS_FreeContext(context);
    JS_FreeRuntime(runtime);
    return outcome;
}

/* Refuses each allocation in turn. Every refusal must end in an exception
   or in success (for the eval, the right sum); *absorbed counts the
   refusals the evaluation recovered from. */
static int closure_hash_sweep(unsigned count, bool module, size_t *absorbed)
{
    char *source = closure_hash_source(count, module);
    if (source == NULL) return 1;
    bool reached = true;
    int failed = 0;
    *absorbed = 0;
    for (unsigned nth = 1; nth < 4096u && reached && !failed; nth++) {
        int outcome = closure_hash_point(source, count, module, nth, &reached);
        if (outcome < 0) failed = 1;
        else if (outcome > 0) (*absorbed)++;
    }
    free(source);
    if (failed || reached)
        fprintf(stderr, "closure-hash sweep count=%u module=%d failed\n",
                count, (int) module);
    return failed || reached;
}

/* The closure-variable table is an optional accelerator: a refused
   allocation of it must fall back to the linear scan, not fail the
   compile. js_malloc() used to throw there, and the out-of-memory count it
   bumps fails the compile. With 20 variables (a direct eval also sees
   `this`, `arguments` and the like) no table exists, so the extra
   recovered refusals are the table's two allocations. */
static int run_closure_hash_refusals(void)
{
    for (int module = 0; module <= 1; module++) {
        size_t without = 0, with = 0;
        if (closure_hash_sweep(20u, module != 0, &without) != 0
            || closure_hash_sweep(40u, module != 0, &with) != 0) return 1;
        printf("QuickJS closure-variable table refusals (%s): %zu "
               "recovered with the table, %zu without\n",
               module ? "module" : "eval", with, without);
        if (with < without + 2u) return 1;
    }
    puts("QuickJS closure-variable table refusals: PASS");
    return 0;
}

static int run_backtrace_refusal(void)
{
    BacktraceGuard guard = { false, 0, 0 };
    JSRuntime *runtime = JS_NewRuntime2(&backtrace_guard_functions, &guard);
    if (runtime == NULL) return 1;
    JS_SetRuntimeOpaque(runtime, &guard);
    JS_SetMaxStackSize(runtime, test_stack_limit());
    JSContext *context = JS_NewContext(runtime);
    if (context == NULL) { JS_FreeRuntime(runtime); return 1; }
    JSValue global = JS_GetGlobalObject(context);
    JS_SetPropertyStr(context, global, "arm",
                      JS_NewCFunction(context, backtrace_guard_arm, "arm", 0));
    JS_FreeValue(context, global);
    JS_SetInterruptHandler(runtime, backtrace_guard_interrupt, &guard);
    /* Eighty frames with long names: well over 4 KiB of stack text. */
    static const char deep[] =
        "var caught = 0;"
        "function descend_with_a_long_name_so_each_stack_line_is_long(n, f) {"
        "  if (n === 0) return f();"
        "  var r = descend_with_a_long_name_so_each_stack_line_is_long("
        "    n - 1, f);"
        "  return r; }";
    JSValue value = JS_Eval(context, deep, sizeof(deep) - 1u,
                            "<backtrace-refusal>", JS_EVAL_TYPE_GLOBAL);
    int failed = JS_IsException(value);
    JS_FreeValue(context, value);
    /* 1. The interrupt stays uncatchable: the loop's catch never runs. */
    static const char spin[] =
        "descend_with_a_long_name_so_each_stack_line_is_long(80, function () {"
        "  arm();"
        "  for (;;) { try { for (;;) {} }"
        "    catch (e) { if (++caught >= 32) return 'escaped'; } } })";
    value = JS_Eval(context, spin, sizeof(spin) - 1u, "<backtrace-refusal>",
                    JS_EVAL_TYPE_GLOBAL);
    guard.armed = false;
    const char *message = NULL;
    if (JS_IsException(value)) {
        JSValue exception = JS_GetException(context);
        message = JS_ToCString(context, exception);
        JS_FreeValue(context, exception);
    }
    int32_t caught = -1;
    JSValue count = JS_Eval(context, "caught", 6, "<backtrace-refusal>",
                            JS_EVAL_TYPE_GLOBAL);
    if (JS_ToInt32(context, &caught, count) < 0) caught = -1;
    JS_FreeValue(context, count);
    if (message == NULL || strcmp(message, "InternalError: interrupted") != 0
        || caught != 0 || guard.refused == 0) {
        fprintf(stderr, "backtrace refusal: %s, caught %d, polls %u, "
                "refused %u\n", message == NULL ? "(no exception)" : message,
                caught, guard.polls, guard.refused);
        failed = 1;
    }
    JS_FreeCString(context, message);
    JS_FreeValue(context, value);
    /* 2. An error built with its text refused keeps its message, has a null
       stack, and leaves no exception behind. */
    unsigned refused_before = guard.refused;
    static const char built[] =
        "(function () { var e = descend_with_a_long_name_so_each_stack_line_"
        "is_long(80, function () { arm(); return new Error('kept'); });"
        "  return e.message + ':' + (e.stack === null); })()";
    guard.armed = false;
    JS_SetInterruptHandler(runtime, NULL, NULL);
    value = JS_Eval(context, built, sizeof(built) - 1u, "<backtrace-refusal>",
                    JS_EVAL_TYPE_GLOBAL);
    guard.armed = false;
    const char *text = JS_IsException(value) ? NULL
        : JS_ToCString(context, value);
    if (text == NULL || strcmp(text, "kept:true") != 0
        || guard.refused == refused_before) {
        fprintf(stderr, "backtrace refusal: built error read %s\n",
                text == NULL ? "(exception)" : text);
        failed = 1;
    }
    JS_FreeCString(context, text);
    JS_FreeValue(context, value);
    JS_FreeContext(context);
    JS_FreeRuntime(runtime);
    if (!failed) printf("QuickJS refused stack text keeps the exception: PASS\n");
    return failed;
}

/* Model the PSP word size without requesting a large allocation. Exercise
   parser unwind with a small limit, then use the same context normally. */
static int run_engine_bounds(void)
{
    const size_t edge = (UINT32_MAX - 4096u) / 8u;
    if (!qjs_array_count_fits(edge - 1, 8, UINT32_MAX)
        || qjs_array_count_fits(edge, 8, UINT32_MAX)
        || qjs_array_count_fits(SIZE_MAX, 2, SIZE_MAX)
        || !qjs_scope_index_fits(65532) || qjs_scope_index_fits(65533))
        return 1;
    JSRuntime *rt = JS_NewRuntime();
    JSContext *ctx = rt ? JS_NewContext(rt) : NULL;
    if (!ctx) { if (rt) JS_FreeRuntime(rt); return 1; }
    const char *programs[] = {
        "let a=1; {let b=2; a+=b} a", "for(let i=0;i<2;++i){}",
        "class C { #n=1; }", "try {throw 1} catch(e) { e }"
    };
    int failed = 0;
    for (size_t i = 0; i < sizeof(programs)/sizeof(programs[0]); ++i) {
        for (int limited = 1; limited >= 0; --limited) {
            JS_TestSetScopeLimit(limited ? 2 : 0);
            JSValue v = JS_Eval(ctx, programs[i], strlen(programs[i]), "bounds",
                                JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_COMPILE_ONLY);
            if (JS_IsException(v)) {
                JSValue ex = JS_GetException(ctx);
                const char *msg = JS_ToCString(ctx, ex);
                if (!limited || !msg || !strstr(msg, "too many scopes"))
                    failed = 1;
                JS_FreeCString(ctx, msg);
                JS_FreeValue(ctx, ex);
            } else if (limited) {
                failed = 1;
            }
            JS_FreeValue(ctx, v);
        }
    }
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    return failed;
}

/* Compact arrays (small integers, single characters) give up and take in
   their first element in place, as other dense arrays do: a queue drained
   with shift() must cost its length, not its square. */
static int run_compact_array_queue(void)
{
    static const struct { const char *source, *expected; } cases[] = {
        { "(()=>{const a=[];a.push(-1,-100,5);"
          "return [a.shift(),a.shift(),a.shift(),a.shift(),a.length].join()"
          "})()", "-1,-100,5,,0" },
        { "(()=>{const a=[];a.push(1,2);a.unshift(-5);a.unshift(1000);"
          "a.unshift(1e6);a.unshift('x');return JSON.stringify(a)})()",
          "[\"x\",1000000,1000,-5,1,2]" },
        { "(()=>{const a=[...'abcdef'],s=a.join('');a.shift();a.unshift('y');"
          "a.push('z');return s+a.join('')+s})()", "abcdefybcdefzabcdef" },
        { "(()=>{const a=[];for(let i=0;i<10;i++)a.push(i);"
          "return [a.splice(2,3),a.splice(1,0,50,51),a.splice(1,2,-7),a]"
          ".join('|')})()", "2,3,4||50,51|0,-7,1,5,6,7,8,9" },
        { "(()=>{const a=[];a.push(1,2,3);Object.freeze(a);let r='';"
          "for(const f of ['shift','unshift','pop'])try{a[f](4)}"
          "catch(e){r+=e.name}return r+a})()",
          "TypeErrorTypeErrorTypeError1,2,3" },
        { "(()=>{const a=[];a.push(1,2,3);a.length=5;"
          "return [a.shift(),a.length,0 in a,3 in a,a.unshift(9),a].join('|')"
          "})()", "1|4|true|false|5|9,2,3,," },
        { "(()=>{const a=[];let sum=0;for(let i=0;i<60000;i++)a.push(i%200);"
          "while(a.length)sum+=a.shift();return String(sum)})()", "5970000" },
    };
    JSRuntime *runtime = JS_NewRuntime();
    JSContext *context = runtime != NULL ? JS_NewContext(runtime) : NULL;
    if (context == NULL) return 1;
    JS_SetMaxStackSize(runtime, test_stack_limit());
    bool okay = true;
    clock_t started = clock();
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        JSValue value = JS_Eval(context, cases[i].source,
                                strlen(cases[i].source), "<compact-queue>",
                                JS_EVAL_TYPE_GLOBAL);
        const char *text = JS_ToCString(context, value);
        if (text == NULL || strcmp(text, cases[i].expected) != 0) {
            fprintf(stderr, "compact array queue %zu: %s, not %s\n", i,
                    text != NULL ? text : "(exception)", cases[i].expected);
            okay = false;
        }
        JS_FreeCString(context, text);
        JS_FreeValue(context, value);
    }
    /* Moving every element for each shift takes tens of seconds. */
    double seconds = (double) (clock() - started) / CLOCKS_PER_SEC;
    if (seconds > 3.0) {
        fprintf(stderr, "compact array queue took %.1f s\n", seconds);
        okay = false;
    }
    JS_FreeContext(context);
    JS_FreeRuntime(runtime);
    if (okay) puts("QuickJS compact array queue: PASS");
    return okay ? 0 : 1;
}

int main(int argc, char **argv)
{
    if (argc == 1 || (argc == 2 && !strcmp(argv[1], "--regexp-names-only"))) {
        int result = run_regexp_name_refusals();
        if (result || argc == 2) return result;
    }
    if (argc == 1 || (argc == 2 && !strcmp(argv[1], "--engine-bounds-only"))) {
        int bounds = run_engine_bounds();
        if (bounds || argc == 2) return bounds;
    }
    if (argc == 2 && strcmp(argv[1], "--bigint-decrement-only") == 0)
        return run_bigint_decrement();
    if (argc == 2 && strcmp(argv[1], "--inherited-autoinit-only") == 0)
        return run_inherited_autoinit_refusals();
    if (argc == 2 && strcmp(argv[1], "--small-source-only") == 0)
        return run_small_child_source_lifetime();
    if (argc == 2 && strcmp(argv[1], "--set-prototype-only") == 0)
        return run_set_prototype_refusals();
    if (argc == 2 && strcmp(argv[1], "--global-autoinit-only") == 0)
        return run_global_autoinit_refusals();
    if (argc == 2 && strcmp(argv[1], "--string-buffer-growth-only") == 0)
        return run_string_buffer_growth_collection() || run_utf8_pressure_sizing();
    if (argc == 2 && strcmp(argv[1], "--context-refusal-only") == 0)
        return run_context_creation_refusals();
    if (argc == 2 && strcmp(argv[1], "--bind-refusal-only") == 0)
        return run_bound_function_refusals();
    if (argc == 2 && strcmp(argv[1], "--capture-refusal-only") == 0)
        return run_single_capture_refusals();
    if (argc == 2 && strcmp(argv[1], "--capture-spare-pressure-only") == 0)
        return run_capture_spare_pressure();
    if (argc == 2 && strcmp(argv[1], "--metadata-refusal-only") == 0)
        return run_function_metadata_refusals();
    if (argc == 2 && strcmp(argv[1], "--backtrace-refusal-only") == 0)
        return run_backtrace_refusal();
    if (argc == 2 && strcmp(argv[1], "--compact-queue-only") == 0)
        return run_compact_array_queue();
    if (argc == 2 && strcmp(argv[1], "--closure-hash-only") == 0)
        return run_closure_hash_refusals();
    if (argc == 2) {
        char *end = NULL;
        unsigned long requested = strtoul(argv[1], &end, 10);
        if (end == argv[1] || *end != '\0') return 2;
        return run_failure_boundary((size_t) requested);
    }
    if (argc != 1) return 2;
    if (run_compact_array_queue() != 0) return 1;
    if (run_set_prototype_refusals() != 0) return 1;
    if (run_single_capture_refusals() != 0) return 1;
    if (run_capture_spare_pressure() != 0) return 1;
    if (run_function_metadata_refusals() != 0) return 1;
    if (run_context_creation_refusals() != 0) return 1;
    if (run_global_autoinit_refusals() != 0) return 1;
    if (run_inherited_autoinit_refusals() != 0) return 1;
    if (run_bigint_decrement() != 0) return 1;
    if (run_bound_function_refusals() != 0) return 1;
    if (run_float_array_indexed_stores() != 0) return 1;
    if (run_backtrace_refusal() != 0) return 1;
    if (run_closure_hash_refusals() != 0) return 1;

    /* Refused bytecode growth inside the regexp compiler must raise, not
       patch jump offsets past the end of the buffer (a saved Mastodon page
       compiling its emoji pattern under the PSP heap ceiling overran it). */
    {
        bool completed = false;
        size_t boundary = 0;
        /* Arena packing changes how many raw allocations the string-list
           compiler needs (currently about 4,800). Sweep through success,
           rather than stopping before the last refusal boundary. */
        for (; boundary < 8192 && !completed; boundary++) {
            if (run_regexp_compile_refusal(boundary, &completed) != 0)
                return 1;
        }
        if (!completed) {
            fprintf(stderr, "regexp refusal sweep never completed\n");
            return 1;
        }
        printf("QuickJS regexp compile refusal boundaries: PASS (%zu)\n",
               boundary);
    }
    /* Likewise for the passes that compile a function, lazily on its
       first call and eagerly. */
    {
        static const size_t mins[] = { 4096u, 256u, 0u };
        for (size_t m = 0; m < sizeof(mins) / sizeof(mins[0]); m++) {
            for (size_t count = 0; count <= 1u; count++) {
                for (int lazy = 1; lazy >= 0; lazy--) {
                    size_t points = 0;
                    if (run_function_compile_refusal(false, mins[m], count,
                                                     lazy != 0, &points) != 0)
                        return 1;
                    printf("QuickJS %s function compile refusal boundaries "
                           "(requests >= %zu, %s): PASS (%zu)\n",
                           lazy ? "lazy" : "eager", mins[m],
                           count ? "one refused" : "all later refused",
                           points);
                }
            }
        }
        /* a refusal inside the `for (...)` lookahead scan */
        for (int lazy = 1; lazy >= 0; lazy--) {
            size_t points = 0;
            if (run_function_compile_refusal(true, 0u, 1u, lazy != 0,
                                             &points) != 0)
                return 1;
            printf("QuickJS %s loop-head scan refusal boundaries: PASS "
                   "(%zu)\n", lazy ? "lazy" : "eager", points);
        }
    }
    if (run_bytecode_refusal_atomicity() != 0) return 1;
    if (run_module_restore_failure_unregisters() != 0) {
        fprintf(stderr, "QuickJS module restore refusal failed\n");
        return 1;
    }
    if (run_module_restore_resolution_failure_unregisters() != 0) {
        fprintf(stderr, "QuickJS module restore resolution failed\n");
        return 1;
    }
    if (run_sparse_bytecode_atoms() != 0) return 1;
    if (run_near_limit_array_growth() != 0) return 1;
    if (run_string_buffer_growth_collection() != 0) return 1;
    if (run_utf8_pressure_sizing() != 0) return 1;
    if (run_cstring_refusal_lifetime() != 0) return 1;
    if (run_source_snapshot_sharing() != 0) return 1;
    if (run_small_child_source_lifetime() != 0) return 1;
    if (run_source_span_snapshot() != 0) return 1;
    if (run_dense_join_pressure() != 0) return 1;
    if (run_string_append_in_place() != 0) return 1;
    if (run_function_source_allocation_pressure(false) != 0
        || run_function_source_allocation_pressure(true) != 0) return 1;
    if (run_automatic_gc_near_limit() != 0) {
        fprintf(stderr, "QuickJS automatic GC headroom failed\n");
        return 1;
    }
    if (run_shared_function_source() != 0) {
        fprintf(stderr, "QuickJS shared function source failed\n");
        return 1;
    }
    if (run_retired_callable_contract() != 0) {
        fprintf(stderr, "QuickJS retired callable lifecycle failed\n");
        return 1;
    }

    if (run_reallocation_peak_census() != 0) {
        fprintf(stderr, "QuickJS realloc peak census failed\n");
        return 1;
    }
    puts("QuickJS realloc peak census: PASS");

    /* Exercise every host-allocation boundary around error-object creation,
       message attachment, backtrace construction, and stack-property growth.
       The pinned Bellard revision used to release current_exception during
       one of these failures and then dereference its cleared object shape. */
    for (size_t boundary = 0; boundary <= 64; boundary++) {
        if (run_failure_boundary(boundary) != 0) {
            fprintf(stderr,
                    "QuickJS OOM backtrace failed after %zu allocations\n",
                    boundary);
            return 1;
        }
    }
    puts("QuickJS OOM backtrace boundaries: PASS");

    /* Allocation failure inside JS_Eval's parse/bytecode phase must unwind
       as cleanly as the execution-time boundaries above. */
    for (size_t boundary = 0; boundary <= 512; boundary++) {
        if (run_parse_failure_boundary(boundary) != 0) {
            fprintf(stderr,
                    "QuickJS parse OOM failed after %zu allocations\n",
                    boundary);
            return 1;
        }
    }
    puts("QuickJS parse OOM boundaries: PASS");

    size_t parse_refusals = 0;
    for (size_t boundary = 0; boundary <= 2048; boundary++) {
        if (run_parse_failure_is_out_of_memory(boundary, &parse_refusals)
            != 0) return 1;
    }
    if (parse_refusals == 0) {
        fprintf(stderr, "no boundary refused the assignment parse\n");
        return 1;
    }
    puts("QuickJS parse OOM reported as out of memory: PASS");

    for (size_t allowance = 0; allowance <= 65536; allowance += 64) {
        if (run_scope_resolution_memory_limit(allowance) != 0) {
            fprintf(stderr, "QuickJS scope OOM failed at %zu bytes\n", allowance);
            return 1;
        }
    }
    puts("QuickJS scope-resolution OOM boundaries: PASS");

    if (run_large_repeat_eval() != 0) {
        fprintf(stderr, "QuickJS large repeat/eval bound failed\n");
        return 1;
    }
    puts("QuickJS large repeat/eval bound: PASS");

    if (run_compact_character_array() != 0) {
        fprintf(stderr, "QuickJS compact character-array bound failed\n");
        return 1;
    }
    puts("QuickJS compact character-array bound: PASS");

    if (run_optional_numeric_repack_refusal() != 0) {
        fprintf(stderr, "QuickJS optional numeric repack refusal failed\n");
        return 1;
    }
    puts("QuickJS optional numeric repack refusal: PASS");

    if (run_native_string_gc_headroom() != 0) {
        fprintf(stderr, "QuickJS native-string GC headroom failed\n");
        return 1;
    }
    puts("QuickJS native-string GC headroom: PASS");

    if (run_property_growth_gc_headroom() != 0) {
        fprintf(stderr, "QuickJS property-growth GC headroom failed\n");
        return 1;
    }
    puts("QuickJS property-growth GC headroom: PASS");
    return 0;
}

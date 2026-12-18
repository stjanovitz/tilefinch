#include "../fnv1a.h"

#if defined(__PSP__) && defined(TILEFINCH_PSP_VALIDATION_LOG)
#include "../validation_phase_internal.h"

static JSValue js_validation_render_history(JSContext *context,
    JSValueConst this_value, int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    if (!bridge || argc != 1 || !JS_IsBool(argv[0])) return JS_FALSE;
    return JS_NewBool(context, script_runtime_webgl_validation_history(
        bridge->host, JS_ToBool(context, argv[0]) != 0));
}

static ValidationPhaseClock js_validation_phase_clock(void)
{
    ValidationPhaseClock clock = {0};
    SceKernelThreadRunStatus status = {.size = sizeof(status)};
    clock.wall_begin_us = (uint64_t) sceKernelGetSystemTimeWide();
    int result = sceKernelReferThreadRunStatus(sceKernelGetThreadId(), &status);
    clock.wall_end_us = (uint64_t) sceKernelGetSystemTimeWide();
    clock.valid = result >= 0;
    if (clock.valid)
        clock.cpu_us = ((uint64_t) status.runClocks.hi << 32) | status.runClocks.low;
    return clock;
}

void js_rt_validation_cpu_enter(ScriptRuntime *runtime, unsigned phase)
{
    if (runtime != NULL && runtime->validation_cpu.enabled)
        validation_cpu_enter(&runtime->validation_cpu, phase, js_validation_phase_clock());
}

void js_rt_validation_cpu_leave(ScriptRuntime *runtime, unsigned phase)
{
    if (runtime != NULL && runtime->validation_cpu.enabled)
        validation_cpu_leave(&runtime->validation_cpu, phase, js_validation_phase_clock());
}

/* Numeric validation protocol: configure, begin-frame, enter, leave,
   end-frame. It is deliberately not a shipping browser API. Only configure
   allocates; per-frame counts arrive in one fixed typed-array copy. */
static JSValue js_validation_phase(JSContext *context,
    JSValueConst this_value, int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    ScriptRuntime *runtime = bridge == NULL ? NULL : bridge->host;
    uint32_t op, id;
    if (runtime == NULL || argc < 2 || !JS_IsNumber(argv[0])
        || !JS_IsNumber(argv[1])) return JS_FALSE;
    if (JS_ToUint32(context, &op, argv[0]) < 0
        || JS_ToUint32(context, &id, argv[1]) < 0) return JS_EXCEPTION;
    if (op == 0u) {
        if (id < 1u || id > 3u
            || (runtime->validation_phases && runtime->validation_phases->active))
            return JS_FALSE;
        if (!runtime->validation_phases)
            runtime->validation_phases = budget_calloc_category(runtime->budget,
                BUDGET_CATEGORY_JAVASCRIPT, 1u, sizeof(ValidationPhaseCapture));
        if (!runtime->validation_phases) return JS_FALSE;
        memset(runtime->validation_phases, 0, sizeof(*runtime->validation_phases));
        runtime->validation_phases->mode = id;
        return JS_TRUE;
    }
    ValidationPhaseCapture *capture = runtime->validation_phases;
    if (!capture) return JS_FALSE;
    ValidationPhaseClock clock = {0};
    if (capture->mode != 2u && (op == 1u || op == 4u
            || (capture->mode == 3u && (op == 2u || op == 3u))))
        clock = js_validation_phase_clock();
    bool okay = false;
    if (op == 1u) okay = validation_phase_begin(capture, id, clock);
    else if (op == 2u) okay = validation_phase_enter(capture, id, clock);
    else if (op == 3u) okay = validation_phase_leave(capture, id, clock);
    else if (op == 4u && argc == 4 && JS_IsNumber(argv[2])) {
        uint32_t checksum_b;
        if (JS_ToUint32(context, &checksum_b, argv[2]) < 0) return JS_EXCEPTION;
        size_t offset = 0, length = 0, element = 0;
        JSValue buffer = JS_GetTypedArrayBuffer(context, argv[3], &offset, &length, &element);
        if (JS_IsException(buffer)) return buffer;
        size_t capacity = 0;
        uint8_t *bytes = JS_GetArrayBuffer(context, &capacity, buffer);
        if (bytes && element == sizeof(uint32_t) && offset % sizeof(uint32_t) == 0u
            && offset <= capacity && length <= capacity - offset
            && length % sizeof(uint32_t) == 0u
            && length / sizeof(uint32_t) <= VALIDATION_PHASE_COUNTER_LIMIT)
            okay = validation_phase_end(capture, clock, id, checksum_b,
                (const uint32_t *) (bytes + offset), length / sizeof(uint32_t));
        else validation_phase_fail(capture);
        JS_FreeValue(context, buffer);
    } else validation_phase_fail(capture);
    return JS_NewBool(context, okay);
}

#endif

#if !defined(__PSP__) || defined(TILEFINCH_PSP_VALIDATION_LOG)
/* Whole-buffer validation hashes avoid thousands of JS/native Math.imul
   crossings in the intrusive parity proof. Views and writes remain bounded;
   no strings, temporary objects, source coercion or allocation occur here. */
static JSValue js_validation_hash_bytes(JSContext *context,
    JSValueConst this_value, int argc, JSValueConst *argv)
{
    (void) this_value;
    uint32_t count;
    if (argc != 3 || !JS_IsNumber(argv[1])) return JS_FALSE;
    if (JS_ToUint32(context, &count, argv[1]) < 0) return JS_EXCEPTION;
    if (count > 512u * 1024u) return JS_FALSE;
    size_t in_offset = 0, in_length = 0, in_element = 0;
    size_t out_offset = 0, out_length = 0, out_element = 0;
    JSValue input = JS_GetTypedArrayBuffer(context, argv[0],
        &in_offset, &in_length, &in_element);
    if (JS_IsException(input)) return input;
    JSValue output = JS_GetTypedArrayBuffer(context, argv[2],
        &out_offset, &out_length, &out_element);
    if (JS_IsException(output)) {JS_FreeValue(context, input); return output;}
    size_t in_capacity = 0, out_capacity = 0;
    uint8_t *in = JS_GetArrayBuffer(context, &in_capacity, input);
    uint8_t *out = JS_GetArrayBuffer(context, &out_capacity, output);
    bool okay = in && out && in_offset <= in_capacity
        && in_length <= in_capacity - in_offset && count <= in_length
        && out_offset <= out_capacity && out_length <= out_capacity - out_offset
        && out_element == sizeof(uint32_t) && out_length >= 2u * sizeof(uint32_t);
    if (okay) {
        uint32_t hashes[2] = {UINT32_C(2166136261), UINT32_C(0x9e3779b9)};
        for (uint32_t at = 0; at < count; at++) {
            hashes[0] = (hashes[0] ^ in[in_offset + at]) * UINT32_C(16777619);
            hashes[1] = (hashes[1] ^ in[in_offset + at]) * UINT32_C(2246822519);
        }
        memcpy(out + out_offset, hashes, sizeof(hashes));
    }
    JS_FreeValue(context, output); JS_FreeValue(context, input);
    return JS_NewBool(context, okay);
}
#endif

#if defined(__PSP__) && defined(TILEFINCH_PSP_VALIDATION_LOG)
/* Two samples around a bounded validation kernel separate CPU work from
   mixer/supervisor preemption. Never polled inside ordinary gameplay. */
static JSValue js_validation_thread_cpu_us(JSContext *context,
    JSValueConst this_value, int argc, JSValueConst *argv)
{
    (void) this_value; (void) argc; (void) argv;
    SceKernelThreadRunStatus status = {.size = sizeof(status)};
    if (sceKernelReferThreadRunStatus(sceKernelGetThreadId(), &status) < 0)
        return JS_ThrowInternalError(context, "CPU clock unavailable");
    uint64_t us = ((uint64_t) status.runClocks.hi << 32) | status.runClocks.low;
    return JS_NewFloat64(context, (double) us);
}
#endif

typedef enum {
    BOOTSTRAP_BYTECODE_UNAVAILABLE = 0,
    BOOTSTRAP_BYTECODE_EVALUATED,
    BOOTSTRAP_BYTECODE_FAILED
} BootstrapBytecodeResult;

static uint64_t bootstrap_source_hash(const char *source, size_t length)
{
    /* Not FNV1A64_SEED (a digit short); kept so stored hashes still match. */
    return fnv1a64(UINT64_C(1469598103934665603), source, length);
}

#ifdef JS_RT_TEST_INSTRUMENTS
/* __tilefinchTestBrowserPatch(target, key, value) and, for an accessor,
   (target, key, {get, set}, true). Host and validation realms only.

   The interface snapshot keeps a page's replacement of a built-in, a
   global or a platform member from the browser's own script, so a test
   page can no longer inject a fault into the browser, or count its work,
   by patching one. This is the seam for that: it makes the change as the
   browser's own (as a module load does), and makes the functions it is
   given browser code, so the browser's script reads and calls them. A test
   restores the original through it too. Shipping builds compile it out. */
static JSValue js_runtime_test_browser_patch(
    JSContext *context, JSValueConst this_value, int argc, JSValueConst *argv)
{
    (void) this_value;
    if (argc < 3 || !JS_IsObject(argv[0]))
        return JS_ThrowTypeError(context, "browser patch needs a target");
    bool accessor = argc > 3 && JS_ToBool(context, argv[3]) > 0;
    JSAtom key = JS_ValueToAtom(context, argv[1]);
    if (key == JS_ATOM_NULL) return JS_EXCEPTION;
    JSValue getter = JS_UNDEFINED, setter = JS_UNDEFINED;
    int defined;
    if (accessor) {
        getter = JS_GetPropertyStr(context, argv[2], "get");
        setter = JS_GetPropertyStr(context, argv[2], "set");
        JS_MarkBrowserFunction(context, getter);
        JS_MarkBrowserFunction(context, setter);
    } else {
        JS_MarkBrowserFunction(context, argv[2]);
    }
    void *previous = JS_EnterBrowserCode(context);
    if (accessor)
        defined = JS_DefinePropertyGetSet(
            context, argv[0], key, getter, setter,
            JS_PROP_CONFIGURABLE | JS_PROP_ENUMERABLE | JS_PROP_THROW);
    else
        defined = JS_SetProperty(context, argv[0], key,
                                 JS_DupValue(context, argv[2]));
    JS_LeaveBrowserCode(context, previous);
    JS_FreeAtom(context, key);
    return defined < 0 ? JS_EXCEPTION : JS_UNDEFINED;
}
#endif

/* TILEFINCH_JS_INTERFACE_SNAPSHOT=0 builds every realm without the
   interface snapshot. The PSP app exports it from boot.cfg's
   `interface_snapshot`, so one binary runs both ways. */
static bool runtime_interface_snapshot_switch(void)
{
    const char *value = getenv("TILEFINCH_JS_INTERFACE_SNAPSHOT");
    return value == NULL || value[0] != '0';
}

/* The namespace objects below as they are now, with the constructors
   they hold and those constructors' prototypes (JS_SnapshotObject); one
   still behind its lazy accessor is marked when its module loads. With
   `only`, just that one, if it is in the list. Each is read as the
   browser's own binding (JS_GetBrowserGlobalProperty): where a page
   replaced the binding before the module loaded, even with one the
   module could not remove, the page's object is the page's. */
static void runtime_snapshot_namespaces(JSContext *context,
                                        const char *only)
{
    static const char *const names[] = {
        "Math", "JSON", "Reflect", "Atomics", "Intl", "WebAssembly", "CSS",
        "console",
    };
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        if (only != NULL && strcmp(only, names[i]) != 0) continue;
        JSPropertyDescriptor descriptor;
        JSAtom atom = JS_NewAtom(context, names[i]);
        if (atom == JS_ATOM_NULL) continue;
        if (JS_GetBrowserGlobalProperty(context, &descriptor, atom) > 0) {
            if (!(descriptor.flags & JS_PROP_GETSET))
                JS_SnapshotObject(context, descriptor.value);
            JS_FreeValue(context, descriptor.value);
            JS_FreeValue(context, descriptor.getter);
            JS_FreeValue(context, descriptor.setter);
        }
        JS_FreeAtom(context, atom);
    }
}

/* The realm's start-up script has ended and no author code has run:
   from here on, what author code does to the interfaces (the
   constructors, their prototypes and methods, and with `namespaces` the
   namespace objects above) is invisible to the browser's own script,
   which keeps reading them as they are now. The engine copies an
   interface only when author code first changes it
   (JS_SnapshotInterfaces). `console` is one of them: the browser's own
   warnings do not pass through a page's replacement of console.warn. */
static void runtime_snapshot_interfaces(JSContext *context, bool namespaces)
{
    JS_SnapshotInterfaces(context);
    if (namespaces) runtime_snapshot_namespaces(context, NULL);
}

/* Trusted bytecode avoids QuickJS parsing, but the embedder's explicit
   source-admission contract still applies to the source it represents.
   Record the same bounded admission attempt as the source compiler without
   charging compile time or claiming that JS_Eval(COMPILE_ONLY) ran. */
static bool runtime_bootstrap_source_admitted(
    ScriptRuntime *runtime, size_t length, const char *source_url)
{
    ScriptResult *result = &runtime->result;
    const ScriptExecutionPolicy *policy =
        &runtime->bridge.execution_policy;
    size_t policy_maximum = policy->maximum_host_compile_source_bytes;
    /* Trusted bootstrap sources are pinned at build time to the bootstrap
       ceiling by _Static_assert; the smaller authored-script strict unit
       must not reject them on the source-fallback path. The realistic
       ceiling and the unbounded lab profile are unchanged, and the policy
       value stays the reported limit. */
    size_t maximum = policy_maximum;
    if (maximum == SCRIPT_PSP_STRICT_MAXIMUM_HOST_COMPILE_BYTES)
        maximum = SCRIPT_BOOTSTRAP_STRICT_MAXIMUM_HOST_COMPILE_BYTES;
    js_rt_saturating_add_size(&result->host_compile_attempts, 1);
    result->host_compile_source_limit_bytes = policy_maximum;
    result->last_compile_source_kind = SCRIPT_COMPILE_SOURCE_INTERNAL;
    result->last_compile_source_bytes = length;
    snprintf(result->last_compile_source_name,
             sizeof(result->last_compile_source_name), "%s",
             source_url == NULL ? "<bootstrap>" : source_url);
    if (maximum != 0 && length > maximum) {
        result->last_compile_admission =
            SCRIPT_COMPILE_ADMISSION_REJECTED_SOURCE_LIMIT;
        js_rt_saturating_add_size(&result->host_compile_rejections, 1);
        js_rt_saturating_add_size(
            &result->host_compile_rejected_source_bytes, length);
        snprintf(result->error, sizeof(result->error),
                 "JavaScript source rejected before compile: "
                 "%s has %zu bytes; host compile limit is %zu bytes",
                 source_url == NULL ? "<bootstrap>" : source_url,
                 length, maximum);
        return false;
    }
    uint64_t projected_limit_us =
        policy->maximum_host_compile_projected_us;
    size_t modeled_rate = policy->modeled_compile_bytes_per_ms;
    if (projected_limit_us != 0 && modeled_rate != 0) {
        uint64_t length_bytes = (uint64_t) length;
        uint64_t projected_us =
            length_bytes > UINT64_MAX / UINT64_C(1000)
                ? UINT64_MAX
                : length_bytes * UINT64_C(1000)
                    / (uint64_t) modeled_rate;
        if (projected_us > projected_limit_us) {
            result->last_compile_admission =
                SCRIPT_COMPILE_ADMISSION_REJECTED_PROJECTED_TIME;
            js_rt_saturating_add_size(
                &result->host_compile_rejections, 1);
            js_rt_saturating_add_size(
                &result->host_compile_projected_rejections, 1);
            js_rt_saturating_add_size(
                &result->host_compile_projected_rejected_bytes, length);
            snprintf(result->error, sizeof(result->error),
                     "JavaScript source rejected before compile: "
                     "%s has %zu bytes; modeled compile time %llu us "
                     "exceeds the %llu us budget at %zu bytes/ms",
                     source_url == NULL ? "<bootstrap>" : source_url,
                     length, (unsigned long long) projected_us,
                     (unsigned long long) projected_limit_us,
                     modeled_rate);
            return false;
        }
    }
    result->last_compile_admission = SCRIPT_COMPILE_ADMISSION_ACCEPTED;
    js_rt_saturating_add_size(&result->host_compile_source_bytes, length);
    return true;
}

static void *js_rt_brotli_alloc(void *opaque, size_t size)
{
    Budget *budget = opaque;
    return budget == NULL ? malloc(size)
        : budget_malloc_category(budget, BUDGET_CATEGORY_JAVASCRIPT, size);
}

static void js_rt_brotli_free(void *opaque, void *address)
{
    Budget *budget = opaque;
    if (budget == NULL) free(address);
    else budget_free(budget, address);
}

static JSValue js_rt_read_bootstrap_bytecode(
    JSContext *context, Budget *budget,
    const BrowserBootstrapBytecode *bytecode, int extra_flags)
{
    if (bytecode == NULL || bytecode->data == NULL
        || bytecode->stored_length == 0 || bytecode->bytecode_length == 0
        || bytecode->stored_length > bytecode->bytecode_length) {
        return JS_ThrowInternalError(context, "invalid bootstrap bytecode");
    }
    if (bytecode->stored_length == bytecode->bytecode_length) {
        return JS_ReadObject(
            context, bytecode->data, bytecode->bytecode_length,
            JS_READ_OBJ_BYTECODE | JS_READ_OBJ_ROM_DATA | extra_flags);
    }
    uint8_t *decoded = budget == NULL
        ? malloc(bytecode->bytecode_length)
        : budget_malloc_category(budget, BUDGET_CATEGORY_JAVASCRIPT,
                                 bytecode->bytecode_length);
    if (decoded == NULL) return JS_ThrowOutOfMemory(context);
    BrotliDecoderState *decoder = BrotliDecoderCreateInstance(
        js_rt_brotli_alloc, js_rt_brotli_free, budget);
    if (decoder == NULL) {
        if (budget == NULL) free(decoded);
        else budget_free(budget, decoded);
        return JS_ThrowOutOfMemory(context);
    }
    const uint8_t *next_in = bytecode->data;
    size_t avail_in = bytecode->stored_length;
    uint8_t *next_out = decoded;
    size_t avail_out = bytecode->bytecode_length;
    BrotliDecoderResult status = BrotliDecoderDecompressStream(
        decoder, &avail_in, &next_in, &avail_out, &next_out, NULL);
    BrotliDecoderDestroyInstance(decoder);
    if (status != BROTLI_DECODER_RESULT_SUCCESS || avail_in != 0
        || avail_out != 0) {
        if (budget == NULL) free(decoded);
        else budget_free(budget, decoded);
        return JS_ThrowInternalError(
            context, "compressed bootstrap bytecode decode failed");
    }
    /* Decoded into a temporary heap buffer: omit JS_READ_OBJ_ROM_DATA so
       QuickJS copies out before `decoded` is released. */
    JSValue function = JS_ReadObject(
        context, decoded, bytecode->bytecode_length,
        JS_READ_OBJ_BYTECODE | extra_flags);
    if (budget == NULL) free(decoded);
    else budget_free(budget, decoded);
    return function;
}

static BootstrapBytecodeResult runtime_evaluate_bootstrap_bytecode(
    ScriptRuntime *runtime, const char *source, size_t length,
    const char *source_url, const BrowserBootstrapBytecode *bytecode,
    bool prefer_source_on_tight_heap)
{
#if !defined(TILEFINCH_BOOTSTRAP_BYTECODE_ONLY)
    if (getenv("TILEFINCH_DISABLE_BOOTSTRAP_BYTECODE") != NULL) {
        return BOOTSTRAP_BYTECODE_UNAVAILABLE;
    }
#else
    (void) prefer_source_on_tight_heap;
#endif
    if (bytecode == NULL) return BOOTSTRAP_BYTECODE_UNAVAILABLE;
    if (bytecode->data == NULL || bytecode->stored_length == 0
        || bytecode->bytecode_length == 0
        || bytecode->stored_length > bytecode->bytecode_length
        || bytecode->source_length != length
        || (source != NULL
            && bytecode->source_hash
                   != bootstrap_source_hash(source, length))) {
        js_rt_saturating_add_size(
            &runtime->result.bootstrap_bytecode_restore_failures, 1);
        return BOOTSTRAP_BYTECODE_UNAVAILABLE;
    }
    /* Prefer source only when the serialized representation is still more
       than twice its authored source. This is deliberately representation-
       based: source formatting and generator changes must not leave a stale
       hard-coded size heuristic selecting the slower path. */
#if !defined(TILEFINCH_BOOTSTRAP_BYTECODE_ONLY)
    if (prefer_source_on_tight_heap
        && runtime->base_memory_limit <= 6u * 1024u * 1024u
        && bytecode->bytecode_length > length
        && bytecode->bytecode_length - length > length) {
        js_rt_saturating_add_size(
            &runtime->result.bootstrap_bytecode_source_preferences, 1);
        js_rt_saturating_add_size(
            &runtime->result.bootstrap_bytecode_preferred_source_bytes,
            length);
        return BOOTSTRAP_BYTECODE_UNAVAILABLE;
    }
#endif
    uint64_t started = js_rt_monotonic_time_ns();
    /* PLATFORM_METHODS: the bootstrap's lowerCamelCase `function`s are
       WebIDL operations and, like native ones, have no `prototype` and are
       not constructors. (The host-only source fallback compiles them as
       ordinary functions.) */
    JSValue function = js_rt_read_bootstrap_bytecode(
        runtime->context, runtime->budget, bytecode,
        JS_READ_OBJ_PLATFORM_METHODS);
    uint64_t deserialized = js_rt_monotonic_time_ns();
    uint64_t restore_us =
        deserialized >= started
            ? (deserialized - started) / UINT64_C(1000) : 0;
    if (JS_IsException(function)) {
        JSValue exception = JS_GetException(runtime->context);
        JS_FreeValue(runtime->context, exception);
        js_rt_saturating_add_size(
            &runtime->result.bootstrap_bytecode_restore_failures, 1);
        return BOOTSTRAP_BYTECODE_UNAVAILABLE;
    }
#ifndef TILEFINCH_NO_TRACE
    /* Host-only deterministic fault injection keeps the source-fallback
       accounting regression test independent of allocator timing. */
    if (getenv("TILEFINCH_TEST_BOOTSTRAP_BYTECODE_UNAVAILABLE") != NULL) {
        JS_FreeValue(runtime->context, function);
        js_rt_saturating_add_size(
            &runtime->result.bootstrap_bytecode_restore_failures, 1);
        return BOOTSTRAP_BYTECODE_UNAVAILABLE;
    }
#endif
    /* Commit source-admission telemetry only once the bytecode is usable.
       Allocation, decompression, or deserialization failure falls back to
       source compilation, whose admission path must remain the sole attempt
       recorded for that bootstrap. */
    if (!runtime_bootstrap_source_admitted(
            runtime, length, source_url)) {
        JS_FreeValue(runtime->context, function);
        return BOOTSTRAP_BYTECODE_FAILED;
    }
    if (!js_rt_runtime_script_checkpoint(runtime, 1)) {
        JS_FreeValue(runtime->context, function);
        return BOOTSTRAP_BYTECODE_FAILED;
    }
    BudgetAllocationOwner previous_owner =
        bridge_document_owner_enter(&runtime->bridge);
    JSValue evaluated = JS_EvalFunction(runtime->context, function);
    bridge_document_owner_leave(&runtime->bridge, previous_owner);
    if (JS_IsException(evaluated)) {
        JS_FreeValue(runtime->context, evaluated);
        js_rt_record_exception(runtime->context, &runtime->result);
        return BOOTSTRAP_BYTECODE_FAILED;
    }
    JS_FreeValue(runtime->context, evaluated);
    js_rt_saturating_add_size(
        &runtime->result.bootstrap_bytecode_restores, 1);
    js_rt_saturating_add_size(
        &runtime->result.bootstrap_bytecode_stored_bytes,
        bytecode->stored_length);
    js_rt_saturating_add_size(
        &runtime->result.bootstrap_bytecode_bytes,
        bytecode->bytecode_length);
    js_rt_saturating_add_u64(
        &runtime->result.bootstrap_bytecode_restore_us,
        restore_us);
    return BOOTSTRAP_BYTECODE_EVALUATED;
}

static bool runtime_evaluate_bootstrap_profiled(
    ScriptRuntime *runtime, const char *source, size_t length,
    const char *source_url, const BrowserBootstrapBytecode *bytecode,
    bool prefer_source_on_tight_heap,
    bool trace, uint64_t *bootstrap_total_us,
    uint64_t *bootstrap_compile_us)
{
#ifdef JS_RT_BOOTSTRAP_SHIPPING_TWIN
    /* A host test's realm of the shipping copy: the same module, as the
       shipping build embeds it. */
    if (runtime->shipping_bootstrap
        && js_rt_bootstrap_shipping_twin(&source, &length, &bytecode))
        runtime->shipping_bootstrap_modules++;
#endif
    uint64_t compile_before = runtime->result.host_compile_total_us;
    /* Heap census per module: which QuickJS categories the module's
       evaluation retained. Walks the whole heap, so trace mode only. The
       final "read" column is the serialized bytecode consumed from ROM by
       JS_ReadObject (QuickJS reports it as binary_object_size); it is not
       heap, and with ROM data the code itself is not either. */
#if !defined(TILEFINCH_NO_TRACE) || defined(TILEFINCH_PSP_VALIDATION_LOG)
    JSMemoryUsage census_before;
    if (trace) js_rt_heap_census(runtime, &census_before);
#else
    (void) trace;
#endif
    uint64_t started = js_rt_monotonic_time_ns();
    BootstrapBytecodeResult restored = runtime_evaluate_bootstrap_bytecode(
        runtime, source, length, source_url, bytecode,
        prefer_source_on_tight_heap);
    bool evaluated = restored == BOOTSTRAP_BYTECODE_EVALUATED;
    if (restored == BOOTSTRAP_BYTECODE_UNAVAILABLE) {
        if (source == NULL) {
            snprintf(runtime->result.error, sizeof(runtime->result.error),
                     "embedded JavaScript bytecode could not be restored: %s",
                     source_url == NULL ? "<bootstrap>" : source_url);
        } else {
            /* The source fallback is the browser's code as its bytecode
               is: it reads the interface snapshot. */
            evaluated = js_rt_evaluate_browser_source(
                    runtime->context, source, length, source_url,
                    &runtime->result)
                && js_rt_runtime_script_checkpoint(runtime, 1);
        }
    }
    uint64_t finished = js_rt_monotonic_time_ns();
    uint64_t total_us = finished >= started
        ? (finished - started) / UINT64_C(1000) : 0;
    uint64_t compile_us =
        runtime->result.host_compile_total_us >= compile_before
        ? runtime->result.host_compile_total_us - compile_before : 0;
    js_rt_saturating_add_u64(bootstrap_total_us, total_us);
    js_rt_saturating_add_u64(bootstrap_compile_us, compile_us);
#if !defined(TILEFINCH_NO_TRACE) || defined(TILEFINCH_PSP_VALIDATION_LOG)
    if (trace) {
        fprintf(stderr,
                "javascript-startup-bootstrap name=\"%s\" bytes=%zu "
                "total-us=%llu compile-us=%llu execute-us=%llu "
                "heap-bytes=%zu bytecode=%s ok=%s\n",
                source_url, length, (unsigned long long) total_us,
                (unsigned long long) compile_us,
                (unsigned long long) (total_us >= compile_us
                    ? total_us - compile_us : 0),
                budget_quickjs_pool_js_malloc_current(
                    runtime->quickjs_pool),
                restored == BOOTSTRAP_BYTECODE_EVALUATED ? "yes" : "no",
                evaluated ? "yes" : "no");
        JSMemoryUsage census_after;
        js_rt_heap_census(runtime, &census_after);
#define TILEFINCH_CENSUS_DELTA(field) \
        ((long long) (census_after.field - census_before.field))
        fprintf(stderr,
                "javascript-startup-heap-census name=\"%s\" malloc=%lld "
                "atoms=%lld/%lld strings=%lld/%lld objects=%lld/%lld "
                "props=%lld/%lld shapes=%lld/%lld funcs=%lld/%lld "
                "code=%lld pc2line=%lld/%lld cfuncs=%lld arrays=%lld "
                "fast-elements=%lld read=%lld/%lld\n",
                source_url,
                TILEFINCH_CENSUS_DELTA(malloc_size),
                TILEFINCH_CENSUS_DELTA(atom_count),
                TILEFINCH_CENSUS_DELTA(atom_size),
                TILEFINCH_CENSUS_DELTA(str_count),
                TILEFINCH_CENSUS_DELTA(str_size),
                TILEFINCH_CENSUS_DELTA(obj_count),
                TILEFINCH_CENSUS_DELTA(obj_size),
                TILEFINCH_CENSUS_DELTA(prop_count),
                TILEFINCH_CENSUS_DELTA(prop_size),
                TILEFINCH_CENSUS_DELTA(shape_count),
                TILEFINCH_CENSUS_DELTA(shape_size),
                TILEFINCH_CENSUS_DELTA(js_func_count),
                TILEFINCH_CENSUS_DELTA(js_func_size),
                TILEFINCH_CENSUS_DELTA(js_func_code_size),
                TILEFINCH_CENSUS_DELTA(js_func_pc2line_count),
                TILEFINCH_CENSUS_DELTA(js_func_pc2line_size),
                TILEFINCH_CENSUS_DELTA(c_func_count),
                TILEFINCH_CENSUS_DELTA(array_count),
                TILEFINCH_CENSUS_DELTA(fast_array_elements),
                TILEFINCH_CENSUS_DELTA(binary_object_count),
                TILEFINCH_CENSUS_DELTA(binary_object_size));
#undef TILEFINCH_CENSUS_DELTA
    }
#endif
    return evaluated;
}

/* hardening.js names the features that publish hooks by these values
   (canvas 0, IndexedDB 1, motion 2, WebGL 5, WebAssembly 7, traversal 11,
   WebGL interfaces 19, DOM attribute namespaces 23, EventSource 25,
   FileReader 26, multiplayer 27, WebGPU 28, Navigation 29). */
typedef enum {
    LAZY_BOOTSTRAP_CANVAS = 0,
    LAZY_BOOTSTRAP_INDEXED_DB,
    LAZY_BOOTSTRAP_MOTION,
    LAZY_BOOTSTRAP_STREAMS,
    LAZY_BOOTSTRAP_GAME_AUDIO,
    LAZY_BOOTSTRAP_WEBGL,
    LAZY_BOOTSTRAP_WORKER,
    LAZY_BOOTSTRAP_WASM,
    LAZY_BOOTSTRAP_CAPABILITIES,
    LAZY_BOOTSTRAP_INTL,
    LAZY_BOOTSTRAP_OPFS,
    LAZY_BOOTSTRAP_TRAVERSAL,
    LAZY_BOOTSTRAP_SHADOW,
    LAZY_BOOTSTRAP_DOCUMENTS,
    LAZY_BOOTSTRAP_FORMS,
    LAZY_BOOTSTRAP_CSSOM_RULES,
    LAZY_BOOTSTRAP_MEDIA_CAPTURE,
    LAZY_BOOTSTRAP_SERIALIZE,
    LAZY_BOOTSTRAP_FRAME_CLONE,
    LAZY_BOOTSTRAP_WEBGL_INTERFACES,
    LAZY_BOOTSTRAP_GEOMETRY,
    LAZY_BOOTSTRAP_VALIDATION,
    LAZY_BOOTSTRAP_DETACHED_DOCUMENTS,
    LAZY_BOOTSTRAP_DOM_ATTRIBUTES,
    LAZY_BOOTSTRAP_SUBTLE_CRYPTO,
    LAZY_BOOTSTRAP_EVENT_SOURCE,
    LAZY_BOOTSTRAP_FILE_READER,
    LAZY_BOOTSTRAP_MULTIPLAYER,
    LAZY_BOOTSTRAP_GPU,
    LAZY_BOOTSTRAP_NAVIGATION,
    LAZY_BOOTSTRAP_WEBSOCKET,
    LAZY_BOOTSTRAP_RANGE,
    LAZY_BOOTSTRAP_COUNT
} LazyBootstrapFeature;

_Static_assert(LAZY_BOOTSTRAP_INDEXED_DB == 1 && LAZY_BOOTSTRAP_MOTION == 2
               && LAZY_BOOTSTRAP_WEBGL == 5 && LAZY_BOOTSTRAP_WASM == 7
               && LAZY_BOOTSTRAP_INTL == 9
               && LAZY_BOOTSTRAP_TRAVERSAL == 11
               && LAZY_BOOTSTRAP_MEDIA_CAPTURE == 16
               && LAZY_BOOTSTRAP_WEBGL_INTERFACES == 19
               && LAZY_BOOTSTRAP_DOM_ATTRIBUTES == 23
               && LAZY_BOOTSTRAP_EVENT_SOURCE == 25
               && LAZY_BOOTSTRAP_FILE_READER == 26
               && LAZY_BOOTSTRAP_MULTIPLAYER == 27
               && LAZY_BOOTSTRAP_GPU == 28
               && LAZY_BOOTSTRAP_NAVIGATION == 29
               && LAZY_BOOTSTRAP_WEBSOCKET == 30,
               "hardening.js names hook features by these values");
_Static_assert(LAZY_BOOTSTRAP_COUNT == SCRIPT_LAZY_BOOTSTRAP_FEATURE_COUNT,
               "lazy bootstrap state must cover every feature");

typedef enum {
    LAZY_BOOTSTRAP_GLOBAL = 0,
    LAZY_BOOTSTRAP_CANVAS_PROTOTYPE,
    LAZY_BOOTSTRAP_STORAGE_MANAGER_PROTOTYPE,
    LAZY_BOOTSTRAP_DOCUMENT_PROTOTYPE,
    LAZY_BOOTSTRAP_NAVIGATOR_PROTOTYPE,
    LAZY_BOOTSTRAP_ELEMENT_PROTOTYPE,
    LAZY_BOOTSTRAP_HTML_ELEMENT_PROTOTYPE,
    LAZY_BOOTSTRAP_SHADOW_ROOT_PROTOTYPE
} LazyBootstrapTarget;

typedef struct {
    const char *name;
    uint8_t feature;
    uint8_t target;
} LazyBootstrapProperty;

static const LazyBootstrapProperty lazy_bootstrap_properties[] = {
    {"CanvasGradient", LAZY_BOOTSTRAP_CANVAS, LAZY_BOOTSTRAP_GLOBAL},
    {"CanvasPattern", LAZY_BOOTSTRAP_CANVAS, LAZY_BOOTSTRAP_GLOBAL},
    {"CanvasRenderingContext2D", LAZY_BOOTSTRAP_CANVAS,
     LAZY_BOOTSTRAP_GLOBAL},
    {"DOMMatrix", LAZY_BOOTSTRAP_CANVAS, LAZY_BOOTSTRAP_GLOBAL},
    {"DOMMatrixReadOnly", LAZY_BOOTSTRAP_CANVAS, LAZY_BOOTSTRAP_GLOBAL},
    {"ImageData", LAZY_BOOTSTRAP_CANVAS, LAZY_BOOTSTRAP_GLOBAL},
    {"ImageBitmap", LAZY_BOOTSTRAP_CANVAS, LAZY_BOOTSTRAP_GLOBAL},
    {"createImageBitmap", LAZY_BOOTSTRAP_CANVAS, LAZY_BOOTSTRAP_GLOBAL},
    {"OffscreenCanvas", LAZY_BOOTSTRAP_CANVAS, LAZY_BOOTSTRAP_GLOBAL},
    {"Path2D", LAZY_BOOTSTRAP_CANVAS, LAZY_BOOTSTRAP_GLOBAL},
    {"getContext", LAZY_BOOTSTRAP_CANVAS,
     LAZY_BOOTSTRAP_CANVAS_PROTOTYPE},
    {"toDataURL", LAZY_BOOTSTRAP_CANVAS,
     LAZY_BOOTSTRAP_CANVAS_PROTOTYPE},
    {"toBlob", LAZY_BOOTSTRAP_CANVAS,
     LAZY_BOOTSTRAP_CANVAS_PROTOTYPE},
    {"indexedDB", LAZY_BOOTSTRAP_INDEXED_DB, LAZY_BOOTSTRAP_GLOBAL},
    {"DOMStringList", LAZY_BOOTSTRAP_INDEXED_DB, LAZY_BOOTSTRAP_GLOBAL},
    {"IDBRequest", LAZY_BOOTSTRAP_INDEXED_DB, LAZY_BOOTSTRAP_GLOBAL},
    {"IDBOpenDBRequest", LAZY_BOOTSTRAP_INDEXED_DB,
     LAZY_BOOTSTRAP_GLOBAL},
    {"IDBKeyRange", LAZY_BOOTSTRAP_INDEXED_DB, LAZY_BOOTSTRAP_GLOBAL},
    {"IDBTransaction", LAZY_BOOTSTRAP_INDEXED_DB, LAZY_BOOTSTRAP_GLOBAL},
    {"IDBObjectStore", LAZY_BOOTSTRAP_INDEXED_DB, LAZY_BOOTSTRAP_GLOBAL},
    {"IDBIndex", LAZY_BOOTSTRAP_INDEXED_DB, LAZY_BOOTSTRAP_GLOBAL},
    {"IDBCursor", LAZY_BOOTSTRAP_INDEXED_DB, LAZY_BOOTSTRAP_GLOBAL},
    {"IDBCursorWithValue", LAZY_BOOTSTRAP_INDEXED_DB,
     LAZY_BOOTSTRAP_GLOBAL},
    {"IDBDatabase", LAZY_BOOTSTRAP_INDEXED_DB, LAZY_BOOTSTRAP_GLOBAL},
    {"IDBFactory", LAZY_BOOTSTRAP_INDEXED_DB, LAZY_BOOTSTRAP_GLOBAL},
    {"AnimationEvent", LAZY_BOOTSTRAP_MOTION, LAZY_BOOTSTRAP_GLOBAL},
    {"ReadableStream", LAZY_BOOTSTRAP_STREAMS, LAZY_BOOTSTRAP_GLOBAL},
    {"ReadableStreamDefaultReader", LAZY_BOOTSTRAP_STREAMS,
     LAZY_BOOTSTRAP_GLOBAL},
    {"WritableStream", LAZY_BOOTSTRAP_STREAMS, LAZY_BOOTSTRAP_GLOBAL},
    {"WritableStreamDefaultController", LAZY_BOOTSTRAP_STREAMS,
     LAZY_BOOTSTRAP_GLOBAL},
    {"WritableStreamDefaultWriter", LAZY_BOOTSTRAP_STREAMS,
     LAZY_BOOTSTRAP_GLOBAL},
    {"TransformStream", LAZY_BOOTSTRAP_STREAMS, LAZY_BOOTSTRAP_GLOBAL},
    {"TextEncoderStream", LAZY_BOOTSTRAP_STREAMS, LAZY_BOOTSTRAP_GLOBAL},
    {"TextDecoderStream", LAZY_BOOTSTRAP_STREAMS, LAZY_BOOTSTRAP_GLOBAL},
    {"CompressionStream", LAZY_BOOTSTRAP_STREAMS, LAZY_BOOTSTRAP_GLOBAL},
    {"DecompressionStream", LAZY_BOOTSTRAP_STREAMS,
     LAZY_BOOTSTRAP_GLOBAL},
    {"AudioContext", LAZY_BOOTSTRAP_GAME_AUDIO, LAZY_BOOTSTRAP_GLOBAL},
    {"webkitAudioContext", LAZY_BOOTSTRAP_GAME_AUDIO,
     LAZY_BOOTSTRAP_GLOBAL},
    {"BaseAudioContext", LAZY_BOOTSTRAP_GAME_AUDIO,
     LAZY_BOOTSTRAP_GLOBAL},
    {"AudioBuffer", LAZY_BOOTSTRAP_GAME_AUDIO, LAZY_BOOTSTRAP_GLOBAL},
    {"AudioBufferSourceNode", LAZY_BOOTSTRAP_GAME_AUDIO,
     LAZY_BOOTSTRAP_GLOBAL},
    {"GainNode", LAZY_BOOTSTRAP_GAME_AUDIO, LAZY_BOOTSTRAP_GLOBAL},
    {"Worker", LAZY_BOOTSTRAP_WORKER, LAZY_BOOTSTRAP_GLOBAL},
#ifndef TILEFINCH_DISABLE_WASM
    {"WebAssembly", LAZY_BOOTSTRAP_WASM, LAZY_BOOTSTRAP_GLOBAL},
#endif
    {"speechSynthesis", LAZY_BOOTSTRAP_CAPABILITIES,
     LAZY_BOOTSTRAP_GLOBAL},
    {"SpeechSynthesis", LAZY_BOOTSTRAP_CAPABILITIES,
     LAZY_BOOTSTRAP_GLOBAL},
    {"SpeechSynthesisVoice", LAZY_BOOTSTRAP_CAPABILITIES,
     LAZY_BOOTSTRAP_GLOBAL},
    {"SpeechSynthesisEvent", LAZY_BOOTSTRAP_CAPABILITIES,
     LAZY_BOOTSTRAP_GLOBAL},
    {"SpeechSynthesisErrorEvent", LAZY_BOOTSTRAP_CAPABILITIES,
     LAZY_BOOTSTRAP_GLOBAL},
    {"SpeechSynthesisUtterance", LAZY_BOOTSTRAP_CAPABILITIES,
     LAZY_BOOTSTRAP_GLOBAL},
    {"MediaSource", LAZY_BOOTSTRAP_CAPABILITIES, LAZY_BOOTSTRAP_GLOBAL},
    {"SourceBuffer", LAZY_BOOTSTRAP_CAPABILITIES, LAZY_BOOTSTRAP_GLOBAL},
    {"SourceBufferList", LAZY_BOOTSTRAP_CAPABILITIES,
     LAZY_BOOTSTRAP_GLOBAL},
    {"FontFace", LAZY_BOOTSTRAP_CAPABILITIES, LAZY_BOOTSTRAP_GLOBAL},
    {"FontFaceSet", LAZY_BOOTSTRAP_CAPABILITIES, LAZY_BOOTSTRAP_GLOBAL},
    {"fonts", LAZY_BOOTSTRAP_CAPABILITIES,
     LAZY_BOOTSTRAP_DOCUMENT_PROTOTYPE},
    {"PerformanceEventTiming", LAZY_BOOTSTRAP_CAPABILITIES,
     LAZY_BOOTSTRAP_GLOBAL},
    {"Intl", LAZY_BOOTSTRAP_INTL, LAZY_BOOTSTRAP_GLOBAL},
    {"FileSystemHandle", LAZY_BOOTSTRAP_OPFS, LAZY_BOOTSTRAP_GLOBAL},
    {"FileSystemFileHandle", LAZY_BOOTSTRAP_OPFS,
     LAZY_BOOTSTRAP_GLOBAL},
    {"FileSystemDirectoryHandle", LAZY_BOOTSTRAP_OPFS,
     LAZY_BOOTSTRAP_GLOBAL},
    {"FileSystemWritableFileStream", LAZY_BOOTSTRAP_OPFS,
     LAZY_BOOTSTRAP_GLOBAL},
    {"FileSystemSyncAccessHandle", LAZY_BOOTSTRAP_OPFS,
     LAZY_BOOTSTRAP_GLOBAL},
    {"getDirectory", LAZY_BOOTSTRAP_OPFS,
     LAZY_BOOTSTRAP_STORAGE_MANAGER_PROTOTYPE},
    {"NodeFilter", LAZY_BOOTSTRAP_TRAVERSAL, LAZY_BOOTSTRAP_GLOBAL},
    {"TreeWalker", LAZY_BOOTSTRAP_TRAVERSAL, LAZY_BOOTSTRAP_GLOBAL},
    {"NodeIterator", LAZY_BOOTSTRAP_TRAVERSAL, LAZY_BOOTSTRAP_GLOBAL},
    {"createTreeWalker", LAZY_BOOTSTRAP_TRAVERSAL,
     LAZY_BOOTSTRAP_DOCUMENT_PROTOTYPE},
    {"createNodeIterator", LAZY_BOOTSTRAP_TRAVERSAL,
     LAZY_BOOTSTRAP_DOCUMENT_PROTOTYPE},
    /* Secure contexts only (the module is not installed elsewhere). */
#ifndef TILEFINCH_DISABLE_MEDIA_CAPTURE
    {"MediaStream", LAZY_BOOTSTRAP_MEDIA_CAPTURE, LAZY_BOOTSTRAP_GLOBAL},
    {"MediaStreamTrack", LAZY_BOOTSTRAP_MEDIA_CAPTURE,
     LAZY_BOOTSTRAP_GLOBAL},
    {"MediaStreamTrackEvent", LAZY_BOOTSTRAP_MEDIA_CAPTURE,
     LAZY_BOOTSTRAP_GLOBAL},
    {"OverconstrainedError", LAZY_BOOTSTRAP_MEDIA_CAPTURE,
     LAZY_BOOTSTRAP_GLOBAL},
    {"MediaDeviceInfo", LAZY_BOOTSTRAP_MEDIA_CAPTURE,
     LAZY_BOOTSTRAP_GLOBAL},
    {"InputDeviceInfo", LAZY_BOOTSTRAP_MEDIA_CAPTURE,
     LAZY_BOOTSTRAP_GLOBAL},
    {"MediaDevices", LAZY_BOOTSTRAP_MEDIA_CAPTURE, LAZY_BOOTSTRAP_GLOBAL},
    {"mediaDevices", LAZY_BOOTSTRAP_MEDIA_CAPTURE,
     LAZY_BOOTSTRAP_NAVIGATOR_PROTOTYPE},
#endif
#ifndef TILEFINCH_DISABLE_WEBGL
    /* WebGL's interface objects, without webgl.js. */
    {"WebGLObject", LAZY_BOOTSTRAP_WEBGL_INTERFACES, LAZY_BOOTSTRAP_GLOBAL},
    {"WebGLBuffer", LAZY_BOOTSTRAP_WEBGL_INTERFACES, LAZY_BOOTSTRAP_GLOBAL},
    {"WebGLFramebuffer", LAZY_BOOTSTRAP_WEBGL_INTERFACES,
     LAZY_BOOTSTRAP_GLOBAL},
    {"WebGLProgram", LAZY_BOOTSTRAP_WEBGL_INTERFACES, LAZY_BOOTSTRAP_GLOBAL},
    {"WebGLRenderbuffer", LAZY_BOOTSTRAP_WEBGL_INTERFACES,
     LAZY_BOOTSTRAP_GLOBAL},
    {"WebGLShader", LAZY_BOOTSTRAP_WEBGL_INTERFACES, LAZY_BOOTSTRAP_GLOBAL},
    {"WebGLTexture", LAZY_BOOTSTRAP_WEBGL_INTERFACES, LAZY_BOOTSTRAP_GLOBAL},
    {"WebGLUniformLocation", LAZY_BOOTSTRAP_WEBGL_INTERFACES,
     LAZY_BOOTSTRAP_GLOBAL},
    {"WebGLActiveInfo", LAZY_BOOTSTRAP_WEBGL_INTERFACES,
     LAZY_BOOTSTRAP_GLOBAL},
    {"WebGLShaderPrecisionFormat", LAZY_BOOTSTRAP_WEBGL_INTERFACES,
     LAZY_BOOTSTRAP_GLOBAL},
    {"WebGLRenderingContext", LAZY_BOOTSTRAP_WEBGL_INTERFACES,
     LAZY_BOOTSTRAP_GLOBAL},
    {"WebGLContextEvent", LAZY_BOOTSTRAP_WEBGL_INTERFACES,
     LAZY_BOOTSTRAP_GLOBAL},
#endif
    {"XMLSerializer", LAZY_BOOTSTRAP_SERIALIZE, LAZY_BOOTSTRAP_GLOBAL},
    {"getHTML", LAZY_BOOTSTRAP_SERIALIZE, LAZY_BOOTSTRAP_ELEMENT_PROTOTYPE},
    {"getHTML", LAZY_BOOTSTRAP_SERIALIZE,
     LAZY_BOOTSTRAP_SHADOW_ROOT_PROTOTYPE},
    {"outerText", LAZY_BOOTSTRAP_SERIALIZE,
     LAZY_BOOTSTRAP_HTML_ELEMENT_PROTOTYPE},
    {"EventSource", LAZY_BOOTSTRAP_EVENT_SOURCE, LAZY_BOOTSTRAP_GLOBAL},
    {"FileReader", LAZY_BOOTSTRAP_FILE_READER, LAZY_BOOTSTRAP_GLOBAL},
    {"WebSocket", LAZY_BOOTSTRAP_WEBSOCKET, LAZY_BOOTSTRAP_GLOBAL},
    {"Range", LAZY_BOOTSTRAP_RANGE, LAZY_BOOTSTRAP_GLOBAL},
    /* navigator.gpu's getter (platform.js) loads it through a private
       native, in secure contexts only. */
    {"GPU", LAZY_BOOTSTRAP_GPU, LAZY_BOOTSTRAP_GLOBAL},
    {"WGSLLanguageFeatures", LAZY_BOOTSTRAP_GPU, LAZY_BOOTSTRAP_GLOBAL}
};
_Static_assert(sizeof(lazy_bootstrap_properties)
                   / sizeof(lazy_bootstrap_properties[0])
               <= 8u * sizeof(((ScriptRuntime *) 0)->lazy_assigning),
               "a lazy_assigning bit per placeholder");

static const char *runtime_lazy_bootstrap_name(LazyBootstrapFeature feature)
{
    switch (feature) {
    case LAZY_BOOTSTRAP_CANVAS: return "Canvas";
    case LAZY_BOOTSTRAP_INDEXED_DB: return "IndexedDB";
    case LAZY_BOOTSTRAP_MOTION: return "Motion";
    case LAZY_BOOTSTRAP_STREAMS: return "Streams";
    case LAZY_BOOTSTRAP_GAME_AUDIO: return "Game audio";
    case LAZY_BOOTSTRAP_WEBGL: return "WebGL";
    case LAZY_BOOTSTRAP_WORKER: return "Worker";
    case LAZY_BOOTSTRAP_WASM: return "WebAssembly";
    case LAZY_BOOTSTRAP_CAPABILITIES: return "Browser capabilities";
    case LAZY_BOOTSTRAP_INTL: return "Intl";
    case LAZY_BOOTSTRAP_OPFS: return "Origin-private file system";
    case LAZY_BOOTSTRAP_TRAVERSAL: return "DOM traversal";
    case LAZY_BOOTSTRAP_SHADOW: return "Shadow DOM ownership";
    case LAZY_BOOTSTRAP_DOCUMENTS: return "Secondary documents";
    case LAZY_BOOTSTRAP_FORMS: return "Form collections";
    case LAZY_BOOTSTRAP_NAVIGATION: return "Navigation";
    case LAZY_BOOTSTRAP_CSSOM_RULES: return "CSSOM rules";
    case LAZY_BOOTSTRAP_MEDIA_CAPTURE: return "Media capture";
    case LAZY_BOOTSTRAP_SERIALIZE: return "Markup serialization";
    case LAZY_BOOTSTRAP_FRAME_CLONE: return "Window messaging";
    case LAZY_BOOTSTRAP_WEBGL_INTERFACES: return "WebGL interfaces";
    case LAZY_BOOTSTRAP_GEOMETRY: return "Layout-less geometry";
    case LAZY_BOOTSTRAP_VALIDATION: return "Constraint validation";
    case LAZY_BOOTSTRAP_DETACHED_DOCUMENTS: return "Detached documents";
    case LAZY_BOOTSTRAP_DOM_ATTRIBUTES: return "DOM attribute namespaces";
    case LAZY_BOOTSTRAP_SUBTLE_CRYPTO: return "SubtleCrypto operations";
    case LAZY_BOOTSTRAP_EVENT_SOURCE: return "EventSource";
    case LAZY_BOOTSTRAP_FILE_READER: return "FileReader";
    case LAZY_BOOTSTRAP_MULTIPLAYER: return "Multiplayer";
    case LAZY_BOOTSTRAP_GPU: return "WebGPU";
    case LAZY_BOOTSTRAP_WEBSOCKET: return "WebSocket";
    case LAZY_BOOTSTRAP_RANGE: return "Range";
    default: return "Platform feature";
    }
}

static JSValue js_runtime_run_worker(
    JSContext *context, JSValueConst this_value, int argc,
    JSValueConst *argv);
static JSValue js_runtime_trace_worker_message(
    JSContext *context, JSValueConst this_value, int argc,
    JSValueConst *argv);
static JSValue js_runtime_create_worker_realm(
    JSContext *context, JSValueConst this_value, int argc,
    JSValueConst *argv);
static JSValue js_runtime_destroy_worker_realm(
    JSContext *context, JSValueConst this_value, int argc,
    JSValueConst *argv);

#ifndef TILEFINCH_NO_TRACE
#if !defined(TILEFINCH_BOOTSTRAP_BYTECODE_ONLY)
static JSValue js_runtime_trace_eval_source(
    JSContext *context, JSValueConst this_value, int argc,
    JSValueConst *argv)
{
    (void) this_value;
    static unsigned sequence;
    const char *directory = getenv("TILEFINCH_TRACE_EVAL_SOURCE_DIR");
    if (directory == NULL || directory[0] == '\0' || argc < 1
        || sequence >= 16u) {
        return JS_UNDEFINED;
    }
    size_t length = 0;
    const char *source = JS_ToCStringLen(context, &length, argv[0]);
    if (source == NULL) return JS_EXCEPTION;
    const size_t limit = 512u * 1024u;
    size_t written_length = length < limit ? length : limit;
    char path[512];
    int path_length = snprintf(
        path, sizeof(path), "%s/eval-%04u.js", directory, sequence++);
    FILE *file = path_length > 0 && (size_t) path_length < sizeof(path)
        ? fopen(path, "wb") : NULL;
    bool okay = false;
    if (file != NULL) {
        okay = fwrite(source, 1u, written_length, file) == written_length;
        okay = fclose(file) == 0 && okay;
    }
    fprintf(stderr,
            "tilefinch-eval-source: path=\"%s\" bytes=%zu shown=%zu "
            "written=%s\n",
            path_length > 0 && (size_t) path_length < sizeof(path)
                ? path : "<invalid>",
            length, written_length, okay ? "yes" : "no");
    JS_FreeCString(context, source);
    return JS_UNDEFINED;
}
#endif

/* TILEFINCH_LAB_INIT_SCRIPT: read a bounded lab file and evaluate it as a
   diagnostic in the page realm. Failures are printed, never fatal. */
static void runtime_evaluate_lab_init_script(ScriptRuntime *host)
{
    const char *path = tilefinch_lab_init_script_path();
    FILE *file = path == NULL ? NULL : fopen(path, "rb");
    if (file == NULL) {
        printf("census-init-script status=unreadable\n");
        return;
    }
    const long limit = 1024L * 1024L;
    long size = fseek(file, 0L, SEEK_END) == 0 ? ftell(file) : -1L;
    char *source = size >= 0L && size <= limit
                   && fseek(file, 0L, SEEK_SET) == 0
        ? budget_malloc(host->budget, (size_t) size + 1u) : NULL;
    size_t length = source == NULL ? 0
        : fread(source, 1u, (size_t) size, file);
    bool complete = source != NULL && length == (size_t) size
                    && !ferror(file);
    fclose(file);
    if (!complete) {
        budget_free(host->budget, source);
        printf("census-init-script status=too-large\n");
        return;
    }
    source[length] = '\0';
    ScriptResult *scratch = budget_calloc(host->budget, 1, sizeof(*scratch));
    bool ok = scratch != NULL && js_rt_evaluate_source_type_at(
        host->context, source, length, "<lab-init-script>", NULL, NULL,
        TILEFINCH_CREDENTIALS_SAME_ORIGIN, JS_EVAL_TYPE_GLOBAL,
        SCRIPT_COMPILE_SOURCE_DIAGNOSTIC, scratch);
    budget_free(host->budget, source);
    printf("census-init-script status=%s bytes=%zu error=\"%.200s\"\n",
           ok ? "ok" : "failed", length,
           ok || scratch == NULL ? "" : scratch->error);
    budget_free(host->budget, scratch);
}
#endif

static JSValue runtime_lazy_bootstrap_target(
    JSContext *context, uint8_t target)
{
    JSValue global = JS_GetGlobalObject(context);
    if (target == LAZY_BOOTSTRAP_GLOBAL || JS_IsException(global)) {
        return global;
    }
    const char *constructor_name = target == LAZY_BOOTSTRAP_CANVAS_PROTOTYPE
        ? "HTMLCanvasElement"
        : target == LAZY_BOOTSTRAP_DOCUMENT_PROTOTYPE ? "Document"
        : target == LAZY_BOOTSTRAP_NAVIGATOR_PROTOTYPE ? "Navigator"
        : target == LAZY_BOOTSTRAP_ELEMENT_PROTOTYPE ? "Element"
        : target == LAZY_BOOTSTRAP_HTML_ELEMENT_PROTOTYPE ? "HTMLElement"
        : target == LAZY_BOOTSTRAP_SHADOW_ROOT_PROTOTYPE ? "ShadowRoot"
        : "StorageManager";
    /* Triggers run after page script may have replaced these globals: take
       the interface hardening.js captured before it ran (a frozen,
       prototype-free table in a non-writable, non-configurable global, so
       no page code runs here). The bootstrap installs the triggers before
       that table exists, while the globals are still the originals. */
    JSValue captured = JS_GetPropertyStr(
        context, global, "__tilefinchEventInterfaces");
    JSValue constructor = JS_IsObject(captured)
        ? JS_GetPropertyStr(context, captured, constructor_name)
        : JS_UNDEFINED;
    JS_FreeValue(context, captured);
    if (JS_IsUndefined(constructor))
        constructor = JS_GetPropertyStr(context, global, constructor_name);
    JS_FreeValue(context, global);
    if (JS_IsException(constructor)) return constructor;
    JSValue prototype = JS_GetPropertyStr(context, constructor, "prototype");
    JS_FreeValue(context, constructor);
    return prototype;
}

static void runtime_remove_lazy_bootstrap_properties(
    JSContext *context, LazyBootstrapFeature feature)
{
    for (size_t i = 0;
         i < sizeof(lazy_bootstrap_properties)
                 / sizeof(lazy_bootstrap_properties[0]); i++) {
        const LazyBootstrapProperty *property =
            &lazy_bootstrap_properties[i];
        if (property->feature != feature) continue;
        JSValue target = runtime_lazy_bootstrap_target(
            context, property->target);
        if (JS_IsException(target)) {
            JS_FreeValue(context, target);
            continue;
        }
        JSAtom atom = JS_NewAtom(context, property->name);
        if (atom != JS_ATOM_NULL) {
            (void) JS_DeleteProperty(context, target, atom, 0);
            JS_FreeAtom(context, atom);
        }
        JS_FreeValue(context, target);
    }
}

static bool runtime_install_lazy_bootstrap_feature(
    ScriptRuntime *runtime, LazyBootstrapFeature feature);

/* Only the initial trusted bootstrap receives this temporary channel entry.
   Keep descriptor hardening out of JS reflection: a keys array and its
   enumeration table overlap at exactly the smallest realm's memory peak. */
static JSValue runtime_harden_global_hooks(JSContext *context,
    JSValueConst this_value, int argc, JSValueConst *argv)
{
    (void) this_value;
    (void) argc;
    (void) argv;
    /* These names are bootstrap metadata, not page heap state. Keep their
       single source here so even the smallest realm retains DOM headroom.
       Only bootstrap-defined hooks are listed: natives are installed frozen
       unless their JsRtNative row says otherwise, so they need no entry. */
    static const char *const protected_names[] = {
        "__tilefinchBoundedAncestorPath",
        "__tilefinchBlobBytes",
        "__tilefinchBlobForURL",
        "__tilefinchCloneWorkerValue",
        "__tilefinchAbortIndexedDBForWorker",
        "__tilefinchAbortSignalBrand",
        "__tilefinchBlobText",
        "__tilefinchAbortXHRForWorker",
        "__tilefinchCloseWebSocketForWorker",
        "__tilefinchPrepareMessagePortTransfer",
        "__tilefinchCreatePrivateWeakMap",
        "__tilefinchCreateMessageEvent",
        "__tilefinchCreateWorkerCrypto",
        "__tilefinchSetCryptoBufferNormalizer",
        "__tilefinchCreateWorkerPerformance",
        "__tilefinchWorkerCloneIntrinsics",
        "__tilefinchDispatchActivationHandle",
        "__tilefinchDispatchAt",
        "__tilefinchDispatchDOMContentLoaded",
        "__tilefinchDispatchHandle",
        "__tilefinchDispatchInputHandle",
        "__tilefinchDispatchSubmitHandle",
        "__tilefinchDispatchWindowEventCheckpointed",
        "__tilefinchDispatchEventTargetCheckpointed",
        "__tilefinchEventObserverDelta",
        "__tilefinchFetchForWorker",
        "__tilefinchFetchWorkerScript",
        "__tilefinchFetchWorkerScriptSync",
        "__tilefinchFocusEventsObserved",
        "__tilefinchInvokeEventTargetCheckpointed",
        "__tilefinchMarkNativeFunction",
        "__tilefinchNormalizeTimerDelay",
        "__tilefinchScheduleTimeout",
        "__tilefinchScheduleInterval",
        "__tilefinchScheduleTask",
        "__tilefinchScheduleOwnedTimer",
        "__tilefinchScheduleFrame",
        "__tilefinchSchedulerTime",
        "__tilefinchPointerHoverEventsObserved",
        "__tilefinchPointerMarkupChanged",
        "__tilefinchPointerMoveEventsObserved",
        "__tilefinchRegisterNativeNodeStateCleanup",
        "__tilefinchReportUncaught",
        "__tilefinchRetireNativeNodeState",
        "__tilefinchHoldEventState",
        "__tilefinchReleaseEventHolders",
        "__tilefinchRunTask",
        "__tilefinchSetFocusHandle",
        "__tilefinchWrap",
        /* Invoked by native code or later bootstrap modules by name.
           ReceiveMessage deliberately remains replaceable for failure tests. */
        "__tilefinchCommitSameDocument",
        "__tilefinchDeliverWebSocket",
        "__tilefinchDeliverNetwork",
        "__tilefinchDocumentURLRevision",
        "__tilefinchIntersectionRecheck",
        "__tilefinchMediaRecheck",
        "__tilefinchMaybeStartMotion",
        "__tilefinchMotionRecheck",
        "__tilefinchBeginMotionObservation",
        "__tilefinchParserMutationCheckpoint",
        "__tilefinchPumpTimers",
        "__tilefinchSchedulerSnapshot",
        "__tilefinchRecordNavigationTiming",
        "__tilefinchRecordResourceTiming",
        "__tilefinchRefreshNamedProperties",
        "__tilefinchResizeRecheck",
        "__tilefinchRestoreSameDocument",
        "__tilefinchSetFrameWindowState",
        "__tilefinchTrustedString",
        "__tilefinchUpdateGamepad",
    };
    JSAtom protected_atoms[128];
    const uint32_t count = sizeof(protected_names) / sizeof(protected_names[0]);
    _Static_assert(sizeof(protected_names) / sizeof(protected_names[0]) <= 128,
                   "bootstrap hook atom bound");
    uint32_t retained = 0, key_count = 0;
    JSPropertyEnum *keys = NULL;
    JSValue global = JS_UNDEFINED;
    JSValue result = JS_EXCEPTION;
    for (; retained < count; retained++) {
        JSAtom atom = JS_NewAtom(context, protected_names[retained]);
        if (atom == JS_ATOM_NULL) {
            if (!JS_HasException(context))
                JS_ThrowTypeError(context, "Invalid bootstrap hook name");
            goto done;
        }
        protected_atoms[retained] = atom;
    }
    global = JS_GetGlobalObject(context);
    if (JS_GetOwnPropertyNames(context, &keys, &key_count, global,
                              JS_GPN_STRING_MASK) < 0) goto done;
    if (key_count > 8192u) {
        JS_ThrowRangeError(context, "Bootstrap global table exceeds bound");
        goto done;
    }
    for (uint32_t at = 0; at < key_count; at++) {
        JSAtom atom = keys[at].atom;
        bool protect = false;
        for (uint32_t i = 0; i < count; i++)
            if (protected_atoms[i] == atom) { protect = true; break; }
        const char *name = JS_AtomToCString(context, atom);
        if (name == NULL) goto done;
        bool hook = strncmp(name, "__tilefinch", sizeof("__tilefinch") - 1u) == 0;
        JS_FreeCString(context, name);
        if (!hook) continue;
        JSPropertyDescriptor descriptor;
        int found = JS_GetOwnProperty(context, &descriptor, global, atom);
        if (found < 0) goto done;
        if (!found) continue;
        protect = protect && JS_IsFunction(context, descriptor.value);
        bool enumerable = (descriptor.flags & JS_PROP_ENUMERABLE) != 0;
        JS_FreeValue(context, descriptor.value);
        JS_FreeValue(context, descriptor.getter);
        JS_FreeValue(context, descriptor.setter);
        if (!enumerable && !protect) continue;
        int flags = JS_PROP_HAS_ENUMERABLE;
        if (protect) flags |= JS_PROP_HAS_CONFIGURABLE | JS_PROP_HAS_WRITABLE;
        if (JS_DefineProperty(context, global, atom, JS_UNDEFINED,
                              JS_UNDEFINED, JS_UNDEFINED, flags) < 0) goto done;
    }
    result = JS_UNDEFINED;
done:
    JS_FreePropertyEnum(context, keys, key_count);
    JS_FreeValue(context, global);
    for (uint32_t i = 0; i < retained; i++) JS_FreeAtom(context, protected_atoms[i]);
    return result;
}

/* Trusted bootstrap attaches its native-readable state (see
   ScriptRuntime.host_state) to this null-prototype object, which exists only
   while that bootstrap evaluates. With `with_state`, `state` is a
   Float64Array over host_state itself. */
static bool runtime_define_host_channel(ScriptRuntime *runtime,
                                        bool with_state)
{
    JSContext *context = runtime->context;
    JSValue channel = JS_NewObjectProto(context, JS_NULL);
    if (JS_IsException(channel)) return false;
    if (with_state) {
        static const JsRtNative harden_global_hooks = {
            "hardenGlobalHooks", runtime_harden_global_hooks, 0, 0 };
        if (!js_rt_install_native(context, channel, &harden_global_hooks)) {
            JS_FreeValue(context, channel);
            return false;
        }
        JSValue buffer = JS_NewArrayBuffer(
            context, (uint8_t *) runtime->host_state,
            sizeof(runtime->host_state), NULL, NULL, false);
        JSValueConst arguments[3] = { buffer, JS_UNDEFINED, JS_UNDEFINED };
        JSValue state = JS_IsException(buffer) ? JS_EXCEPTION
            : JS_NewTypedArray(context, 3, arguments,
                               JS_TYPED_ARRAY_FLOAT64);
        JS_FreeValue(context, buffer);
        if (JS_IsException(state)
            || JS_DefinePropertyValueStr(context, channel, "state", state,
                                         0) < 0) {
            JS_FreeValue(context, channel);
            return false;
        }
    }
    /* Only TRUE counts: a page-owned non-configurable name answers FALSE,
       and its accessor would then receive what the bootstrap attaches and
       hand the native a page object in its place (see
       runtime_lazy_test_probes). */
    JSValue global = JS_GetGlobalObject(context);
    bool defined = JS_DefinePropertyValueStr(
        context, global, "__tilefinchHostChannel", channel,
        JS_PROP_CONFIGURABLE) > 0;
    JS_FreeValue(context, global);
    return defined;
}

/* Keep the record the bootstrap attached as `property` (when it did) and
   remove the channel before author code can reach it. */
static bool runtime_take_host_channel(ScriptRuntime *runtime,
                                      const char *property, JSValue *slot)
{
    JSContext *context = runtime->context;
    JSValue global = JS_GetGlobalObject(context);
    JSAtom atom = JS_NewAtom(context, "__tilefinchHostChannel");
    JSValue channel = atom == JS_ATOM_NULL ? JS_UNDEFINED
        : JS_GetProperty(context, global, atom);
    JSValue value = JS_IsObject(channel)
        ? JS_GetPropertyStr(context, channel, property) : JS_UNDEFINED;
    if (JS_IsObject(value)) {
        JS_FreeValue(context, *slot);
        *slot = value;
    } else {
        JS_FreeValue(context, value);
    }
    JS_FreeValue(context, channel);
    bool removed = atom != JS_ATOM_NULL
        && JS_DeleteProperty(context, global, atom, 0) >= 0;
    if (atom != JS_ATOM_NULL) JS_FreeAtom(context, atom);
    JS_FreeValue(context, global);
    return removed;
}

/* Lazy modules run after hardening.js deleted the eager test-probe flag.
   Define it for the module's synchronous initialization only, over any
   page-defined value, and remove it before author code resumes. A realm
   built without probes gets `false`, so a page cannot switch them on. The
   shipping build's bootstrap carries no probes to switch (the generator
   strips them), so it defines nothing.

   Only TRUE counts as success. Without JS_PROP_THROW, QuickJS answers FALSE
   (not -1) when a page owns a non-configurable flag (a top-level `var`, or
   Object.defineProperty), and the page's value would then reach the module.
   The caller fails the load instead: no module, so no probes. */
static bool runtime_lazy_test_probes(ScriptRuntime *runtime, bool open)
{
#ifndef JS_RT_TEST_INSTRUMENTS
    (void) runtime;
    (void) open;
    return true;
#else
    JSContext *context = runtime->context;
    JSValue global = JS_GetGlobalObject(context);
    JSAtom atom = JS_NewAtom(context, "__tilefinchTestProbes");
    bool probes = runtime->test_probes;
    bool ok = !JS_IsException(global) && atom != JS_ATOM_NULL
        && (open
            ? JS_DefinePropertyValue(context, global, atom,
                                     JS_NewBool(context, probes),
                                     JS_PROP_CONFIGURABLE) > 0
            : JS_DeleteProperty(context, global, atom, 0) > 0);
    if (atom != JS_ATOM_NULL) JS_FreeAtom(context, atom);
    JS_FreeValue(context, global);
    return ok;
#endif
}

/* The dom.js share, and with `trusted` the trusted-event marker, for one
   lazy module's evaluation (event-source.js, file-reader.js): defined over
   any page-defined value before it and removed before author code
   resumes. Only TRUE counts, as for the test-probe flag above: a page's
   non-configurable name fails the load instead of reaching the module. */
static bool runtime_lazy_privileges(ScriptRuntime *runtime, bool trusted,
                                    bool open)
{
    static const char *const names[2] = {
        "__tilefinchDomShared", "__tilefinchTrustedEvent" };
    JSContext *context = runtime->context;
    JSValue global = JS_GetGlobalObject(context);
    bool ok = !JS_IsException(global);
    for (size_t i = 0; !JS_IsException(global) && i < (trusted ? 2u : 1u);
         i++) {
        JSValueConst value = i == 0 ? runtime->dom_share
                                    : runtime->host_trusted_event;
        JSAtom atom = JS_NewAtom(context, names[i]);
        bool step = atom != JS_ATOM_NULL
            && (open ? JS_IsObject(value)
                           && JS_DefinePropertyValue(
                                  context, global, atom,
                                  JS_DupValue(context, value),
                                  JS_PROP_CONFIGURABLE) > 0
                     : JS_DeleteProperty(context, global, atom, 0) > 0);
        ok = ok && step;
        if (atom != JS_ATOM_NULL) JS_FreeAtom(context, atom);
    }
    JS_FreeValue(context, global);
    return ok;
}

/* Bridges a lazy bootstrap group needs only while it initializes. */
static const JsRtNative runtime_checkpoint_continuation = {
    "__tilefinchQueueCheckpointContinuation",
    js_queue_checkpoint_continuation, 1, JS_RT_NATIVE_TRANSIENT };
static const JsRtNative runtime_motion_source_bridge = {
    "__tilefinchMotionSourceBridge", js_stylesheet_motion_source, 0,
    JS_RT_NATIVE_TRANSIENT };
static const JsRtNative runtime_opfs_command = {
    "__tilefinchOpfsCommand", js_opfs_command, 4, JS_RT_NATIVE_TRANSIENT };
#ifndef TILEFINCH_DISABLE_MEDIA_CAPTURE
static const JsRtNative runtime_media_capture_command = {
    "__tilefinchMediaCaptureCommand", js_media_capture_command, 3,
    JS_RT_NATIVE_TRANSIENT };
#endif
/* canvas.js captures these; page code never sees them. */
static const JsRtNative runtime_canvas_private_natives[] = {
    { "__tilefinchCanvasConfiguredLimit", js_canvas_configured_limit, 1,
      JS_RT_NATIVE_UNPROFILED | JS_RT_NATIVE_TRANSIENT },
    { "__tilefinchCanvasNativeSurface", js_canvas_native_surface, 4,
      JS_RT_NATIVE_TRANSIENT },
    { "__tilefinchCanvasBitmapSurface", js_canvas_bitmap_surface, 2,
      JS_RT_NATIVE_TRANSIENT },
    { "__tilefinchCanvasBitmapImage", js_canvas_bitmap_image, 2,
      JS_RT_NATIVE_TRANSIENT },
    { "__tilefinchCanvasRasterBitmap", js_canvas_raster_bitmap, 20,
      JS_RT_NATIVE_TRANSIENT },
    { "__tilefinchCanvasOriginClean", js_canvas_origin_clean, 1,
      JS_RT_NATIVE_TRANSIENT },
    { "__tilefinchCanvasRasterPattern", js_canvas_raster_pattern, 11,
      JS_RT_NATIVE_TRANSIENT },
    { "__tilefinchCanvasPngChecksum", js_canvas_png_checksum, 3,
      JS_RT_NATIVE_TRANSIENT },
};
#define RUNTIME_CANVAS_PRIVATE_NATIVE_COUNT \
    (sizeof(runtime_canvas_private_natives) \
     / sizeof(runtime_canvas_private_natives[0]))
#ifdef TILEFINCH_GAME_AUDIO_REFERENCE
static const JsRtNative runtime_game_audio_reference_natives[] = {
    { "__tilefinchGameAudioDecode", js_game_audio_decode, 1, JS_RT_NATIVE_TRANSIENT },
    { "__tilefinchGameAudioCommand", js_game_audio_command, 11, JS_RT_NATIVE_TRANSIENT },
};
#endif

static void runtime_mark_lazy_platform_members(ScriptRuntime *runtime,
                                               LazyBootstrapFeature feature);
static bool runtime_platform_window_open(ScriptRuntime *runtime);
static void runtime_platform_window_close(ScriptRuntime *runtime,
                                          bool opened, bool mark);

static bool runtime_load_lazy_bootstrap_module(
    ScriptRuntime *runtime, LazyBootstrapFeature feature);

/* Loading a module on first use is the browser's work even when a page's
   read of a lazy global started it: the placeholders it removes and the
   members it defines are the browser's changes (JS_EnterBrowserCode). */
static bool runtime_load_lazy_bootstrap(
    ScriptRuntime *runtime, LazyBootstrapFeature feature)
{
    if (runtime == NULL) return false;
    void *previous = JS_EnterBrowserCode(runtime->context);
    bool loaded = runtime_load_lazy_bootstrap_module(runtime, feature);
    JS_LeaveBrowserCode(runtime->context, previous);
    return loaded;
}

static bool runtime_load_lazy_bootstrap_module(
    ScriptRuntime *runtime, LazyBootstrapFeature feature)
{
    if (runtime == NULL || feature >= LAZY_BOOTSTRAP_COUNT) return false;
    uint8_t *state = &runtime->lazy_bootstrap_state[feature];
    if (*state == 2) return true;
    if (*state == 1 || *state == 3) return false;
    /* opfs.js extends streams.js's WritableStream: load Streams first, as
       its own step, so that WritableStream is the captured one. webgl.js
       makes instances of webgl-interfaces.js's interface objects. */
    bool prerequisites =
        (feature != LAZY_BOOTSTRAP_OPFS
         || runtime_load_lazy_bootstrap(runtime, LAZY_BOOTSTRAP_STREAMS))
        && (feature != LAZY_BOOTSTRAP_WEBGL
            || runtime_load_lazy_bootstrap(
                   runtime, LAZY_BOOTSTRAP_WEBGL_INTERFACES));
    *state = 1;
    /* Only what the module defines is marked
       (runtime_platform_window_open). */
    bool window = runtime_platform_window_open(runtime);
    uint8_t outer_loading = runtime->lazy_loading_feature;
    bool outer_claimed = runtime->lazy_hook_claimed;
    runtime->lazy_loading_feature = (uint8_t) (feature + 1);
    runtime->lazy_hook_claimed = false;
    runtime_remove_lazy_bootstrap_properties(runtime->context, feature);
    bool trace = tilefinch_trace_js_startup();
    uint64_t total_us = 0;
    uint64_t compile_us = 0;
    bool evaluated = false;
    if (!runtime_lazy_test_probes(runtime, true)) {
        /* A page-defined, non-configurable flag: fail the load. */
    } else if (feature == LAZY_BOOTSTRAP_CANVAS) {
        JSValue global = JS_GetGlobalObject(runtime->context);
        bool bridge_ready = !JS_IsException(global)
            && js_rt_install_natives(
                   runtime->context, global, runtime_canvas_private_natives,
                   RUNTIME_CANVAS_PRIVATE_NATIVE_COUNT);
        if (bridge_ready) {
            evaluated = runtime_evaluate_bootstrap_profiled(
                runtime, TILEFINCH_BOOTSTRAP_SOURCE_ARGS(
                             browser_bootstrap_canvas,
                             browser_bootstrap_canvas_bytecode),
                "<browser-canvas-lazy>", &browser_bootstrap_canvas_bytecode,
                false, trace, &total_us, &compile_us);
        }
        /* canvas.js deletes them itself; keep them from author code even
           when its evaluation failed first. */
        for (size_t i = 0; !JS_IsException(global)
             && i < RUNTIME_CANVAS_PRIVATE_NATIVE_COUNT; i++) {
            JSAtom atom = JS_NewAtom(
                runtime->context, runtime_canvas_private_natives[i].name);
            if (atom == JS_ATOM_NULL) continue;
            (void) JS_DeleteProperty(runtime->context, global, atom, 0);
            JS_FreeAtom(runtime->context, atom);
        }
        JS_FreeValue(runtime->context, global);
    } else if (feature == LAZY_BOOTSTRAP_INDEXED_DB) {
        JSValue global = JS_GetGlobalObject(runtime->context);
        JSAtom bridge_atom = JS_NewAtom(
            runtime->context,
            "__tilefinchQueueCheckpointContinuation");
        bool bridge_ready = !JS_IsException(global)
            && bridge_atom != JS_ATOM_NULL
            && js_rt_install_native(
                runtime->context, global, &runtime_checkpoint_continuation)
            && runtime_define_host_channel(runtime, false);
        if (bridge_ready) {
            evaluated = runtime_evaluate_bootstrap_profiled(
                runtime, TILEFINCH_BOOTSTRAP_SOURCE_ARGS(
                             browser_bootstrap_indexeddb,
                             browser_bootstrap_indexeddb_bytecode),
                "<browser-indexeddb-lazy>",
                &browser_bootstrap_indexeddb_bytecode, false, trace,
                &total_us, &compile_us);
            /* The lazy module captures this capability synchronously. Keep it
               unavailable to author code even when module evaluation fails
               before its own cleanup runs. */
        }
        if (bridge_atom != JS_ATOM_NULL) {
            (void) JS_DeleteProperty(
                runtime->context, global, bridge_atom, 0);
            JS_FreeAtom(runtime->context, bridge_atom);
        }
        if (bridge_ready
            && !runtime_take_host_channel(
                   runtime, "indexedDBStats",
                   &runtime->host_indexed_db_stats))
            evaluated = false;
        JS_FreeValue(runtime->context, global);
    } else if (feature == LAZY_BOOTSTRAP_MOTION) {
        JSValue global = JS_GetGlobalObject(runtime->context);
        JSAtom bridge_atom = JS_NewAtom(
            runtime->context, "__tilefinchMotionSourceBridge");
        JSAtom share_atom = JS_NewAtom(
            runtime->context, "__tilefinchDomShared");
        /* Only TRUE counts for the share: a page-owned non-configurable
           name fails the load instead of reaching the module. */
        bool bridge_ready = !JS_IsException(global)
            && bridge_atom != JS_ATOM_NULL && share_atom != JS_ATOM_NULL
            && js_rt_install_native(
                runtime->context, global, &runtime_motion_source_bridge)
            && JS_DefinePropertyValue(
                runtime->context, global, share_atom,
                JS_DupValue(runtime->context, runtime->dom_share),
                JS_PROP_CONFIGURABLE) > 0
            && runtime_define_host_channel(runtime, false);
        if (bridge_ready) {
            evaluated = runtime_evaluate_bootstrap_profiled(
                runtime, TILEFINCH_BOOTSTRAP_SOURCE_ARGS(
                             browser_bootstrap_motion,
                             browser_bootstrap_motion_bytecode),
                "<browser-motion-lazy>",
                &browser_bootstrap_motion_bytecode, false, trace,
                &total_us, &compile_us);
        }
        /* Capture only inside trusted initialization: exposing raw external
           stylesheet text to authors would bypass CSSOM origin checks. Also
           remove the capability when initialization fails before its cleanup. */
        if (bridge_atom != JS_ATOM_NULL) {
            (void) JS_DeleteProperty(runtime->context, global, bridge_atom, 0);
            JS_FreeAtom(runtime->context, bridge_atom);
        }
        if (share_atom != JS_ATOM_NULL) {
            if (JS_DeleteProperty(runtime->context, global, share_atom, 0) <= 0)
                evaluated = false;
            JS_FreeAtom(runtime->context, share_atom);
        }
        if (bridge_ready
            && !runtime_take_host_channel(runtime, "styleFlushed",
                                           &runtime->motion_style_flushed))
            evaluated = false;
        JS_FreeValue(runtime->context, global);
    } else if (feature == LAZY_BOOTSTRAP_STREAMS) {
        evaluated = runtime_evaluate_bootstrap_profiled(
            runtime, TILEFINCH_BOOTSTRAP_SOURCE_ARGS(
                         browser_bootstrap_streams,
                         browser_bootstrap_streams_bytecode),
            "<browser-streams-lazy>",
            &browser_bootstrap_streams_bytecode, false, trace,
            &total_us, &compile_us);
        /* The module has just defined WritableStream as a data property and
           no page script has run since. Anything else leaves the capture
           empty, and the OPFS module then refuses to load. */
        JSValue global = JS_GetGlobalObject(runtime->context);
        JSAtom atom = JS_NewAtom(runtime->context, "WritableStream");
        JSPropertyDescriptor slot;
        if (evaluated && !JS_IsException(global) && atom != JS_ATOM_NULL
            && JS_GetOwnProperty(runtime->context, &slot, global, atom) > 0) {
            if ((slot.flags & JS_PROP_GETSET) == 0
                && JS_IsFunction(runtime->context, slot.value)) {
                JS_FreeValue(runtime->context,
                             runtime->streams_writable_stream);
                runtime->streams_writable_stream = slot.value;
            } else {
                JS_FreeValue(runtime->context, slot.value);
            }
            JS_FreeValue(runtime->context, slot.getter);
            JS_FreeValue(runtime->context, slot.setter);
        }
        if (atom != JS_ATOM_NULL) JS_FreeAtom(runtime->context, atom);
        JS_FreeValue(runtime->context, global);
    } else if (feature == LAZY_BOOTSTRAP_GAME_AUDIO) {
        if (runtime->game_audio_internal_slots) {
            evaluated = audio_slots_initialize(runtime);
        }
#ifdef TILEFINCH_GAME_AUDIO_REFERENCE
        else {
            JSValue global = JS_GetGlobalObject(runtime->context);
            bool ready = !JS_IsException(global)
                && JS_RT_INSTALL_NATIVES(runtime->context, global,
                                         runtime_game_audio_reference_natives);
            if (ready) evaluated = runtime_evaluate_bootstrap_profiled(
                runtime, TILEFINCH_BOOTSTRAP_SOURCE_ARGS(
                             browser_bootstrap_game_audio,
                             browser_bootstrap_game_audio_bytecode),
                "<browser-game-audio-lazy>",
                &browser_bootstrap_game_audio_bytecode, false, trace,
                &total_us, &compile_us);
            if (!runtime->test_probes) {
                for (size_t i = 0;
                     !JS_IsException(global)
                     && i < sizeof(runtime_game_audio_reference_natives)
                                / sizeof(runtime_game_audio_reference_natives[0]);
                     i++) {
                    JSAtom atom = JS_NewAtom(
                        runtime->context,
                        runtime_game_audio_reference_natives[i].name);
                    if (atom == JS_ATOM_NULL) continue;
                    (void) JS_DeleteProperty(runtime->context, global, atom, 0);
                    JS_FreeAtom(runtime->context, atom);
                }
            }
            JS_FreeValue(runtime->context, global);
        }
#endif
#ifndef TILEFINCH_DISABLE_WEBGL
    } else if (feature == LAZY_BOOTSTRAP_WEBGL_INTERFACES) {
        evaluated = runtime_evaluate_bootstrap_profiled(
            runtime, TILEFINCH_BOOTSTRAP_SOURCE_ARGS(
                         browser_bootstrap_webgl_interfaces,
                         browser_bootstrap_webgl_interfaces_bytecode),
            "<browser-webgl-interfaces-lazy>",
            &browser_bootstrap_webgl_interfaces_bytecode,
            false, trace, &total_us, &compile_us);
    } else if (feature == LAZY_BOOTSTRAP_WEBGL) {
        evaluated = runtime_evaluate_bootstrap_profiled(
            runtime, TILEFINCH_BOOTSTRAP_SOURCE_ARGS(
                         browser_bootstrap_webgl,
                         browser_bootstrap_webgl_bytecode),
            "<browser-webgl-lazy>", &browser_bootstrap_webgl_bytecode,
            false, trace, &total_us, &compile_us);
#endif
    } else if (feature == LAZY_BOOTSTRAP_WORKER) {
        /* worker.js stores its installer in this slot, and the installer
           receives natives no author code may hold (create_worker_realm
           evaluates a string, so it would bypass a CSP without
           'unsafe-eval'). The slot must be the loader's own data property:
           only TRUE counts as defined (a page-owned non-configurable name
           answers FALSE and fails the load), the installer is read from
           the own data descriptor without running any accessor, and the
           slot is deleted before author code resumes. */
        JSValue global = JS_GetGlobalObject(runtime->context);
        JSAtom slot_atom = JS_NewAtom(
            runtime->context, "__tilefinchInstallWorker");
        bool slot_ready = !JS_IsException(global)
            && slot_atom != JS_ATOM_NULL
            && JS_DefinePropertyValue(
                   runtime->context, global, slot_atom, JS_UNDEFINED,
                   JS_PROP_CONFIGURABLE | JS_PROP_WRITABLE) > 0;
        if (slot_ready) {
            evaluated = runtime_evaluate_bootstrap_profiled(
                runtime, TILEFINCH_BOOTSTRAP_SOURCE_ARGS(
                             browser_bootstrap_worker,
                             browser_bootstrap_worker_bytecode),
                "<browser-worker-lazy>",
                &browser_bootstrap_worker_bytecode, false, trace,
                &total_us, &compile_us);
        }
        JSValue installer = JS_UNDEFINED;
        JSPropertyDescriptor slot;
        if (evaluated
            && JS_GetOwnProperty(
                   runtime->context, &slot, global, slot_atom) > 0) {
            if ((slot.flags & JS_PROP_GETSET) == 0) {
                installer = slot.value;
            } else {
                JS_FreeValue(runtime->context, slot.value);
            }
            JS_FreeValue(runtime->context, slot.getter);
            JS_FreeValue(runtime->context, slot.setter);
        }
        bool hidden = slot_ready
            && JS_DeleteProperty(
                   runtime->context, global, slot_atom, 0) > 0;
        if (slot_atom != JS_ATOM_NULL)
            JS_FreeAtom(runtime->context, slot_atom);
        JSValue run_worker = JS_NewCFunction(
            runtime->context, js_runtime_run_worker,
            "__tilefinchRunWorker", 3);
        JSValue trace_worker_message = JS_NewCFunction(
            runtime->context, js_runtime_trace_worker_message,
            "__tilefinchTraceWorkerMessage", 2);
        JSValue create_realm = JS_NewCFunction(
            runtime->context, js_runtime_create_worker_realm,
            "__tilefinchCreateWorkerRealm", 2);
        JSValue destroy_realm = JS_NewCFunction(
            runtime->context, js_runtime_destroy_worker_realm,
            "__tilefinchDestroyWorkerRealm", 1);
        JSValue font_shorthand = JS_NewCFunction(
            runtime->context, js_font_shorthand_valid, "parseFont", 1);
        char creator_origin[TILEFINCH_ORIGIN_SERIALIZED_LIMIT] = "null";
        if (runtime->bridge.opaque_origin
            || runtime->bridge.document_url == NULL
            || !tilefinch_url_origin(
                runtime->bridge.document_url, creator_origin,
                sizeof(creator_origin))) {
            snprintf(creator_origin, sizeof(creator_origin), "null");
        }
        JSValue creator_origin_value = JS_NewString(
            runtime->context, creator_origin);
        JSValue creator_secure_context = JS_NewBool(
            runtime->context,
            runtime->bridge.document_url != NULL
                && tilefinch_url_potentially_trustworthy(
                    runtime->bridge.document_url));
        /* new URL() rejects an empty base even for an absolute input, so
           a realm with no document URL resolves workers against
           about:blank (absolute blob: and https: workers still load). */
        JSValue creator_url_value = JS_NewString(
            runtime->context, runtime->bridge.document_url == NULL
                    || runtime->bridge.document_url[0] == '\0'
                ? "about:blank" : runtime->bridge.document_url);
        bool installed = hidden
            && JS_IsFunction(runtime->context, installer)
            && JS_IsFunction(runtime->context, runtime->host_trusted_event)
            && JS_IsObject(runtime->dom_share)
            && !JS_IsException(run_worker)
            && !JS_IsException(trace_worker_message)
            && !JS_IsException(create_realm)
            && !JS_IsException(destroy_realm)
            && !JS_IsException(font_shorthand)
            && !JS_IsException(creator_origin_value)
            && !JS_IsException(creator_secure_context)
            && !JS_IsException(creator_url_value);
        if (installed) {
            JSValue arguments[10] = {
                run_worker, trace_worker_message, create_realm,
                destroy_realm, creator_origin_value,
                creator_secure_context, creator_url_value,
                runtime->host_trusted_event, runtime->dom_share, font_shorthand};
            JSValue result = JS_Call(
                runtime->context, installer, JS_UNDEFINED,
                10, arguments);
            installed = !JS_IsException(result);
            JS_FreeValue(runtime->context, result);
        }
        JS_FreeValue(runtime->context, creator_url_value);
        JS_FreeValue(runtime->context, creator_secure_context);
        JS_FreeValue(runtime->context, creator_origin_value);
        JS_FreeValue(runtime->context, destroy_realm);
        JS_FreeValue(runtime->context, font_shorthand);
        JS_FreeValue(runtime->context, create_realm);
        JS_FreeValue(runtime->context, trace_worker_message);
        JS_FreeValue(runtime->context, run_worker);
        JS_FreeValue(runtime->context, installer);
        JS_FreeValue(runtime->context, global);
        evaluated = evaluated && installed;
#ifndef TILEFINCH_DISABLE_WASM
    } else if (feature == LAZY_BOOTSTRAP_WASM) {
        evaluated = runtime_evaluate_bootstrap_profiled(
            runtime, TILEFINCH_BOOTSTRAP_SOURCE_ARGS(
                         browser_bootstrap_wasm,
                         browser_bootstrap_wasm_bytecode),
            "<browser-wasm-lazy>", &browser_bootstrap_wasm_bytecode,
            false, trace, &total_us, &compile_us);
#endif
    } else if (feature == LAZY_BOOTSTRAP_CAPABILITIES) {
        JSValue global = JS_GetGlobalObject(runtime->context);
        const JsRtNative font = {"__tilefinchCanvasAuthorFont",
            js_canvas_author_font, 1, JS_RT_NATIVE_TRANSIENT};
        bool font_ready = !JS_IsException(global)
            && js_rt_install_natives(runtime->context, global, &font, 1);
        if (font_ready) evaluated = runtime_evaluate_bootstrap_profiled(
            runtime, TILEFINCH_BOOTSTRAP_SOURCE_ARGS(
                         browser_bootstrap_capabilities,
                         browser_bootstrap_capabilities_bytecode),
            "<browser-capabilities-lazy>",
            &browser_bootstrap_capabilities_bytecode,
            false, trace, &total_us, &compile_us);
        if (!JS_IsException(global)) {
            JSAtom atom = JS_NewAtom(runtime->context, font.name);
            if (atom != JS_ATOM_NULL)
                (void) JS_DeleteProperty(runtime->context, global, atom, 0);
            JS_FreeAtom(runtime->context, atom);
        }
        JS_FreeValue(runtime->context, global);
    } else if (feature == LAZY_BOOTSTRAP_INTL) {
        /* Hand intl.js the time zone Date's local time uses through a
           temporary global, deleted as soon as the module has captured it.
           Only TRUE counts: a page's non-configurable binding of the name
           refuses the definition, and the module would read the page's
           value (or call its getter) in its place. */
        char time_zone[64];
        js_rt_default_time_zone(&runtime->bridge, time_zone,
                                sizeof(time_zone));
        JSValue global = JS_GetGlobalObject(runtime->context);
        JSAtom zone_atom = JS_NewAtom(
            runtime->context, "__tilefinchDefaultTimeZone");
        bool zone_ready = !JS_IsException(global)
            && zone_atom != JS_ATOM_NULL
            && JS_DefinePropertyValue(
                   runtime->context, global, zone_atom,
                   JS_NewString(runtime->context, time_zone),
                   JS_PROP_CONFIGURABLE) > 0;
        if (zone_ready) {
            evaluated = runtime_evaluate_bootstrap_profiled(
                runtime, TILEFINCH_BOOTSTRAP_SOURCE_ARGS(
                             browser_bootstrap_intl,
                             browser_bootstrap_intl_bytecode),
                "<browser-intl-lazy>", &browser_bootstrap_intl_bytecode,
                false, trace, &total_us, &compile_us);
            (void) JS_DeleteProperty(
                runtime->context, global, zone_atom, 0);
        }
        if (zone_atom != JS_ATOM_NULL)
            JS_FreeAtom(runtime->context, zone_atom);
        JS_FreeValue(runtime->context, global);
    } else if (feature == LAZY_BOOTSTRAP_TRAVERSAL) {
        evaluated = runtime_evaluate_bootstrap_profiled(
            runtime, TILEFINCH_BOOTSTRAP_SOURCE_ARGS(
                         browser_bootstrap_traversal,
                         browser_bootstrap_traversal_bytecode),
            "<browser-traversal-lazy>",
            &browser_bootstrap_traversal_bytecode, false, trace,
            &total_us, &compile_us);
    } else if (feature == LAZY_BOOTSTRAP_SHADOW) {
        evaluated = runtime_evaluate_bootstrap_profiled(
            runtime, TILEFINCH_BOOTSTRAP_SOURCE_ARGS(
                         browser_bootstrap_shadow,
                         browser_bootstrap_shadow_bytecode),
            "<browser-shadow-lazy>", &browser_bootstrap_shadow_bytecode,
            false, trace, &total_us, &compile_us);
    } else if (feature == LAZY_BOOTSTRAP_DOCUMENTS) {
        evaluated = runtime_evaluate_bootstrap_profiled(
            runtime, TILEFINCH_BOOTSTRAP_SOURCE_ARGS(
                         browser_bootstrap_documents,
                         browser_bootstrap_documents_bytecode),
            "<browser-documents-lazy>",
            &browser_bootstrap_documents_bytecode, false, trace,
            &total_us, &compile_us);
    } else if (feature == LAZY_BOOTSTRAP_NAVIGATION) {
        evaluated = runtime_evaluate_bootstrap_profiled(
            runtime, TILEFINCH_BOOTSTRAP_SOURCE_ARGS(
                         browser_bootstrap_navigation,
                         browser_bootstrap_navigation_bytecode),
            "<browser-navigation-lazy>", &browser_bootstrap_navigation_bytecode,
            false, trace, &total_us, &compile_us);
    } else if (feature == LAZY_BOOTSTRAP_FORMS) {
        evaluated = runtime_evaluate_bootstrap_profiled(
            runtime, TILEFINCH_BOOTSTRAP_SOURCE_ARGS(
                         browser_bootstrap_forms,
                         browser_bootstrap_forms_bytecode),
            "<browser-forms-lazy>", &browser_bootstrap_forms_bytecode,
            false, trace, &total_us, &compile_us);
    } else if (feature == LAZY_BOOTSTRAP_SERIALIZE) {
        evaluated = runtime_evaluate_bootstrap_profiled(
            runtime, TILEFINCH_BOOTSTRAP_SOURCE_ARGS(
                         browser_bootstrap_serialize,
                         browser_bootstrap_serialize_bytecode),
            "<browser-serialize-lazy>",
            &browser_bootstrap_serialize_bytecode, false, trace,
            &total_us, &compile_us);
    } else if (feature == LAZY_BOOTSTRAP_FRAME_CLONE) {
        evaluated = runtime_evaluate_bootstrap_profiled(
            runtime, TILEFINCH_BOOTSTRAP_SOURCE_ARGS(
                         browser_bootstrap_frame_clone,
                         browser_bootstrap_frame_clone_bytecode),
            "<browser-frame-clone-lazy>",
            &browser_bootstrap_frame_clone_bytecode, false, trace,
            &total_us, &compile_us);
    } else if (feature == LAZY_BOOTSTRAP_GEOMETRY) {
        evaluated = runtime_evaluate_bootstrap_profiled(
            runtime, TILEFINCH_BOOTSTRAP_SOURCE_ARGS(
                         browser_bootstrap_geometry,
                         browser_bootstrap_geometry_bytecode),
            "<browser-geometry-lazy>",
            &browser_bootstrap_geometry_bytecode, false, trace,
            &total_us, &compile_us);
    } else if (feature == LAZY_BOOTSTRAP_VALIDATION) {
        evaluated = runtime_evaluate_bootstrap_profiled(
            runtime, TILEFINCH_BOOTSTRAP_SOURCE_ARGS(
                         browser_bootstrap_validation,
                         browser_bootstrap_validation_bytecode),
            "<browser-validation-lazy>",
            &browser_bootstrap_validation_bytecode, false, trace,
            &total_us, &compile_us);
    } else if (feature == LAZY_BOOTSTRAP_DETACHED_DOCUMENTS) {
        evaluated = runtime_evaluate_bootstrap_profiled(
            runtime, TILEFINCH_BOOTSTRAP_SOURCE_ARGS(
                         browser_bootstrap_detached_documents,
                         browser_bootstrap_detached_documents_bytecode),
            "<browser-detached-documents-lazy>",
            &browser_bootstrap_detached_documents_bytecode, false, trace,
            &total_us, &compile_us);
    } else if (feature == LAZY_BOOTSTRAP_DOM_ATTRIBUTES) {
        evaluated = runtime_evaluate_bootstrap_profiled(
            runtime, TILEFINCH_BOOTSTRAP_SOURCE_ARGS(
                         browser_bootstrap_dom_attributes,
                         browser_bootstrap_dom_attributes_bytecode),
            "<browser-dom-attributes-lazy>",
            &browser_bootstrap_dom_attributes_bytecode, false, trace,
            &total_us, &compile_us);
    } else if (feature == LAZY_BOOTSTRAP_SUBTLE_CRYPTO) {
        evaluated = runtime_evaluate_bootstrap_profiled(
            runtime, TILEFINCH_BOOTSTRAP_SOURCE_ARGS(
                         browser_bootstrap_subtle_crypto,
                         browser_bootstrap_subtle_crypto_bytecode),
            "<browser-subtle-crypto-lazy>",
            &browser_bootstrap_subtle_crypto_bytecode, false, trace,
            &total_us, &compile_us);
    } else if (feature == LAZY_BOOTSTRAP_EVENT_SOURCE
               || feature == LAZY_BOOTSTRAP_FILE_READER) {
        bool reader = feature == LAZY_BOOTSTRAP_FILE_READER;
        if (runtime_lazy_privileges(runtime, true, true)) {
            evaluated = reader
                ? runtime_evaluate_bootstrap_profiled(
                      runtime, TILEFINCH_BOOTSTRAP_SOURCE_ARGS(
                                   browser_bootstrap_file_reader,
                                   browser_bootstrap_file_reader_bytecode),
                      "<browser-file-reader-lazy>",
                      &browser_bootstrap_file_reader_bytecode, false, trace,
                      &total_us, &compile_us)
                : runtime_evaluate_bootstrap_profiled(
                      runtime, TILEFINCH_BOOTSTRAP_SOURCE_ARGS(
                                   browser_bootstrap_event_source,
                                   browser_bootstrap_event_source_bytecode),
                      "<browser-event-source-lazy>",
                      &browser_bootstrap_event_source_bytecode, false, trace,
                      &total_us, &compile_us);
        }
        if (!runtime_lazy_privileges(runtime, true, false))
            evaluated = false;
#ifndef TILEFINCH_LIBRARY
    } else if (feature == LAZY_BOOTSTRAP_MULTIPLAYER) {
        evaluated = runtime_evaluate_bootstrap_profiled(
            runtime, TILEFINCH_BOOTSTRAP_SOURCE_ARGS(
                         browser_bootstrap_multiplayer,
                         browser_bootstrap_multiplayer_bytecode),
            "<browser-multiplayer-lazy>",
            &browser_bootstrap_multiplayer_bytecode, false, trace,
            &total_us, &compile_us);
#endif
    } else if (feature == LAZY_BOOTSTRAP_GPU) {
        evaluated = runtime_evaluate_bootstrap_profiled(
            runtime, TILEFINCH_BOOTSTRAP_SOURCE_ARGS(
                         browser_bootstrap_gpu,
                         browser_bootstrap_gpu_bytecode),
            "<browser-gpu-lazy>", &browser_bootstrap_gpu_bytecode,
            false, trace, &total_us, &compile_us);
    } else if (feature == LAZY_BOOTSTRAP_WEBSOCKET) {
        evaluated = runtime_evaluate_bootstrap_profiled(
            runtime, TILEFINCH_BOOTSTRAP_SOURCE_ARGS(
                         browser_bootstrap_websocket,
                         browser_bootstrap_websocket_bytecode),
            "<browser-websocket-lazy>",
            &browser_bootstrap_websocket_bytecode, false, trace,
            &total_us, &compile_us);
    } else if (feature == LAZY_BOOTSTRAP_RANGE) {
        if (runtime_lazy_privileges(runtime, false, true)) {
            evaluated = runtime_evaluate_bootstrap_profiled(
                runtime, TILEFINCH_BOOTSTRAP_SOURCE_ARGS(
                             browser_bootstrap_range,
                             browser_bootstrap_range_bytecode),
                "<browser-range-lazy>",
                &browser_bootstrap_range_bytecode, false, trace,
                &total_us, &compile_us);
        }
        if (!runtime_lazy_privileges(runtime, false, false))
            evaluated = false;
    } else if (feature == LAZY_BOOTSTRAP_CSSOM_RULES) {
        evaluated = runtime_evaluate_bootstrap_profiled(
            runtime, TILEFINCH_BOOTSTRAP_SOURCE_ARGS(
                         browser_bootstrap_cssom_rules,
                         browser_bootstrap_cssom_rules_bytecode),
            "<browser-cssom-rules-lazy>",
            &browser_bootstrap_cssom_rules_bytecode, false, trace,
            &total_us, &compile_us);
#ifndef TILEFINCH_DISABLE_MEDIA_CAPTURE
    } else if (feature == LAZY_BOOTSTRAP_MEDIA_CAPTURE) {
        /* The module captures its command bridge; native code captures its
           host event and stream-track resolver. No global survives the
           load. */
        JSValue global = JS_GetGlobalObject(runtime->context);
        JSAtom command_atom = JS_NewAtom(
            runtime->context, "__tilefinchMediaCaptureCommand");
        JSAtom event_atom = JS_NewAtom(
            runtime->context, "__tilefinchMediaCaptureHostEvent");
        JSAtom track_atom = JS_NewAtom(
            runtime->context, "__tilefinchMediaCaptureStreamTrack");
        bool bridge_ready = !JS_IsException(global)
            && command_atom != JS_ATOM_NULL && event_atom != JS_ATOM_NULL
            && track_atom != JS_ATOM_NULL
            && js_rt_install_native(
                runtime->context, global, &runtime_media_capture_command);
        if (bridge_ready) {
            evaluated = runtime_evaluate_bootstrap_profiled(
                runtime, TILEFINCH_BOOTSTRAP_SOURCE_ARGS(
                             browser_bootstrap_media_capture,
                             browser_bootstrap_media_capture_bytecode),
                "<browser-media-capture-lazy>",
                &browser_bootstrap_media_capture_bytecode, false, trace,
                &total_us, &compile_us);
        }
        if (evaluated) {
            JSValue event = JS_GetProperty(runtime->context, global,
                                           event_atom);
            JSValue track = JS_GetProperty(runtime->context, global,
                                           track_atom);
            if (JS_IsFunction(runtime->context, event)
                && JS_IsFunction(runtime->context, track)
                && JS_DeleteProperty(runtime->context, global, event_atom, 0)
                       > 0
                && JS_DeleteProperty(runtime->context, global, track_atom, 0)
                       > 0) {
                JS_FreeValue(runtime->context,
                             runtime->media_capture_host_event);
                JS_FreeValue(runtime->context,
                             runtime->media_capture_stream_track);
                runtime->media_capture_host_event = event;
                runtime->media_capture_stream_track = track;
            } else {
                JS_FreeValue(runtime->context, event);
                JS_FreeValue(runtime->context, track);
                evaluated = false;
            }
        }
        if (command_atom != JS_ATOM_NULL) {
            (void) JS_DeleteProperty(
                runtime->context, global, command_atom, 0);
            JS_FreeAtom(runtime->context, command_atom);
        }
        if (event_atom != JS_ATOM_NULL)
            JS_FreeAtom(runtime->context, event_atom);
        if (track_atom != JS_ATOM_NULL)
            JS_FreeAtom(runtime->context, track_atom);
        JS_FreeValue(runtime->context, global);
#endif
    } else if (feature == LAZY_BOOTSTRAP_OPFS) {
        JSValue global = JS_GetGlobalObject(runtime->context);
        JSAtom bridge_atom = JS_NewAtom(
            runtime->context, "__tilefinchOpfsCommand");
        JSAtom storage_atom = JS_NewAtom(
            runtime->context, "__tilefinchOpfsStorageManager");
        JSAtom writable_atom = JS_NewAtom(
            runtime->context, "__tilefinchOpfsWritableStream");
        bool bridge_ready = prerequisites && !JS_IsException(global)
            && JS_IsFunction(runtime->context,
                             runtime->streams_writable_stream)
            && bridge_atom != JS_ATOM_NULL
            && storage_atom != JS_ATOM_NULL
            && writable_atom != JS_ATOM_NULL
            && js_rt_install_native(
                runtime->context, global, &runtime_opfs_command)
            && JS_DefinePropertyValue(
                   runtime->context, global, storage_atom,
                   JS_DupValue(runtime->context,
                               runtime->opfs_storage_manager),
                   JS_PROP_CONFIGURABLE) > 0
            && JS_DefinePropertyValue(
                   runtime->context, global, writable_atom,
                   JS_DupValue(runtime->context,
                               runtime->streams_writable_stream),
                   JS_PROP_CONFIGURABLE) > 0;
        if (bridge_ready) {
            evaluated = runtime_evaluate_bootstrap_profiled(
                runtime, TILEFINCH_BOOTSTRAP_SOURCE_ARGS(
                             browser_bootstrap_opfs,
                             browser_bootstrap_opfs_bytecode),
                "<browser-opfs-lazy>", &browser_bootstrap_opfs_bytecode,
                false, trace, &total_us, &compile_us);
        }
        if (bridge_atom != JS_ATOM_NULL) {
            (void) JS_DeleteProperty(
                runtime->context, global, bridge_atom, 0);
            JS_FreeAtom(runtime->context, bridge_atom);
        }
        if (storage_atom != JS_ATOM_NULL) {
            (void) JS_DeleteProperty(
                runtime->context, global, storage_atom, 0);
            JS_FreeAtom(runtime->context, storage_atom);
        }
        if (writable_atom != JS_ATOM_NULL) {
            (void) JS_DeleteProperty(
                runtime->context, global, writable_atom, 0);
            JS_FreeAtom(runtime->context, writable_atom);
        }
        JS_FreeValue(runtime->context, global);
    }
    if (!runtime_lazy_test_probes(runtime, false)) evaluated = false;
#ifdef TILEFINCH_GAME_AUDIO_REFERENCE
    if (evaluated && feature == LAZY_BOOTSTRAP_GAME_AUDIO
        && !runtime->game_audio_internal_slots) {
        JSValue global = JS_GetGlobalObject(runtime->context);
        runtime->game_audio_host_suspend = JS_GetPropertyStr(
            runtime->context, global,
            "__tilefinchSuspendGameAudioFromHost");
        runtime->game_audio_host_complete = JS_GetPropertyStr(
            runtime->context, global,
            "__tilefinchCompleteGameAudioVoice");
        JSAtom suspend_atom = JS_NewAtom(
            runtime->context, "__tilefinchSuspendGameAudioFromHost");
        JSAtom complete_atom = JS_NewAtom(
            runtime->context, "__tilefinchCompleteGameAudioVoice");
        bool functions_ok = JS_IsFunction(
                runtime->context, runtime->game_audio_host_suspend)
            && JS_IsFunction(
                runtime->context, runtime->game_audio_host_complete);
        bool suspend_deleted = suspend_atom != JS_ATOM_NULL
            && JS_DeleteProperty(
                   runtime->context, global, suspend_atom, 0) > 0;
        bool complete_deleted = complete_atom != JS_ATOM_NULL
            && JS_DeleteProperty(
                   runtime->context, global, complete_atom, 0) > 0;
        bool captured = functions_ok && suspend_deleted && complete_deleted;
        if (suspend_atom != JS_ATOM_NULL)
            JS_FreeAtom(runtime->context, suspend_atom);
        if (complete_atom != JS_ATOM_NULL)
            JS_FreeAtom(runtime->context, complete_atom);
        JS_FreeValue(runtime->context, global);
        if (!captured) {
            JS_FreeValue(runtime->context,
                         runtime->game_audio_host_suspend);
            runtime->game_audio_host_suspend = JS_UNDEFINED;
            JS_FreeValue(runtime->context,
                         runtime->game_audio_host_complete);
            runtime->game_audio_host_complete = JS_UNDEFINED;
            evaluated = false;
        }
    }
#endif
    runtime->lazy_loading_feature = outer_loading;
    runtime->lazy_hook_claimed = outer_claimed;
    *state = evaluated ? 2 : 3;
    if (evaluated) {
        js_rt_saturating_add_size(
            &runtime->result.bootstrap_lazy_module_loads, 1);
        runtime_mark_lazy_platform_members(runtime, feature);
        runtime->platform_window_loaded = true;
        /* A namespace this module published (Intl, WebAssembly) was an
           accessor when the interfaces were snapshotted: mark it now,
           before author code can reach it. The browser's binding of
           the name is the module's namespace, also where the page's own
           binding refused the module's (a page's non-configurable Intl
           is the page's); another name in the list may hold a page's
           object (console = logger), which is the page's to change. */
        if (runtime->interface_snapshot) {
            for (size_t i = 0;
                 i < sizeof(lazy_bootstrap_properties)
                         / sizeof(lazy_bootstrap_properties[0]); i++) {
                const LazyBootstrapProperty *property =
                    &lazy_bootstrap_properties[i];
                if (property->feature == feature
                    && property->target == LAZY_BOOTSTRAP_GLOBAL)
                    runtime_snapshot_namespaces(runtime->context,
                                                property->name);
            }
        }
    } else {
        js_rt_saturating_add_size(
            &runtime->result.bootstrap_lazy_module_failures, 1);
        /* Keep standards-visible names present after a bounded load failure.
           Subsequent access fails deterministically instead of observing an
           engine-dependent half-installed surface. */
        (void) runtime_install_lazy_bootstrap_feature(runtime, feature);
    }
    runtime_platform_window_close(runtime, window, evaluated);
    return evaluated;
}

bool script_runtime_game_audio_status(
    const ScriptRuntime *runtime, ScriptGameAudioStatus *status)
{
    if (status == NULL) return false;
    *status = (ScriptGameAudioStatus) {0};
    if (runtime == NULL) return false;
    uint8_t state = runtime->lazy_bootstrap_state[LAZY_BOOTSTRAP_GAME_AUDIO];
    status->selected_native = runtime->game_audio_internal_slots;
    status->lazy_installed = state == 2;
    status->native_present = runtime->game_audio_slots != NULL;
    status->failed = state == 3;
    return true;
}

/* A placeholder's setter, once its module has loaded: the assignment
   made through it, as the member the module defined answers it. Where
   the browser's view of the target holds an accessor, its setter is
   called with the original receiver. Otherwise the value is defined on
   the receiver, as an assignment over a writable data member defines it,
   in the view of the code that assigned: a page's assignment is the
   page's own change whatever receiver it names
   (`setter.call(Object.prototype, value)`), never the browser's, so the
   interface snapshot keeps it from the browser's script; that holds for a
   global too, whose binding the page then replaces for itself alone.
   The member is read in the browser's view: a prototype's twin, or for a
   global the browser's own binding (JS_GetBrowserGlobalProperty), never a
   page's wrapper of the placeholder. And it ends here when such a wrapper
   calls the placeholder back, with or without the interface snapshot:
   while an assignment through placeholder `index` calls a setter, one
   that comes back to it takes the member as a writable data property. */
static int runtime_lazy_bootstrap_assign(
    ScriptRuntime *runtime, size_t index, JSContext *context,
    JSValueConst target, JSAtom atom, JSValueConst value,
    JSValueConst receiver)
{
    JSPropertyDescriptor member;
    uint8_t *assigning = &runtime->lazy_assigning[index / 8u];
    const uint8_t bit = (uint8_t) (1u << (index % 8u));
    int found = 0;
    if (*assigning & bit) {
        /* a setter this assignment called came back */
    } else if (lazy_bootstrap_properties[index].target
               == LAZY_BOOTSTRAP_GLOBAL) {
        found = JS_GetBrowserGlobalProperty(context, &member, atom);
    } else {
        void *previous = JS_EnterBrowserCode(context);
        found = JS_GetOwnProperty(context, &member, target, atom);
        JS_LeaveBrowserCode(context, previous);
    }
    if (found < 0) return -1;
    if (found > 0 && (member.flags & JS_PROP_GETSET)) {
        JS_FreeValue(context, member.getter);
        if (!JS_IsFunction(context, member.setter)) {
            JS_FreeValue(context, member.setter);
            JS_ThrowTypeError(context, "no setter for property");
            return -1;
        }
        *assigning |= bit;
        JSValue result = JS_Call(context, member.setter, receiver, 1, &value);
        *assigning &= (uint8_t) ~bit;
        JS_FreeValue(context, member.setter);
        if (JS_IsException(result)) return -1;
        JS_FreeValue(context, result);
        return 0;
    }
    if (found > 0) {
        JS_FreeValue(context, member.value);
        if (!(member.flags & JS_PROP_WRITABLE)) {
            JS_ThrowTypeError(context, "property is read-only");
            return -1;
        }
    }
    if (!JS_IsObject(receiver)) {
        JS_ThrowTypeError(context, "cannot define a property on a primitive");
        return -1;
    }
    JSPropertyDescriptor own;
    int flags = JS_PROP_THROW | JS_PROP_HAS_VALUE;
    int has = JS_GetOwnProperty(context, &own, receiver, atom);
    if (has < 0) return -1;
    if (has > 0) {
        bool accessor = (own.flags & JS_PROP_GETSET) != 0;
        bool writable = (own.flags & JS_PROP_WRITABLE) != 0;
        JS_FreeValue(context, own.value);
        JS_FreeValue(context, own.getter);
        JS_FreeValue(context, own.setter);
        if (accessor
            && JS_VALUE_GET_PTR(receiver) != JS_VALUE_GET_PTR(target)) {
            JS_ThrowTypeError(context, "setter is forbidden");
            return -1;
        }
        if (!accessor && !writable) {
            JS_ThrowTypeError(context, "property is read-only");
            return -1;
        }
        /* the target's own accessor here is the placeholder, or a page's
           wrapper of it: the member becomes the value */
        if (accessor)
            flags |= JS_PROP_C_W_E | JS_PROP_HAS_CONFIGURABLE
                | JS_PROP_HAS_WRITABLE | JS_PROP_HAS_ENUMERABLE;
    } else {
        flags |= JS_PROP_C_W_E | JS_PROP_HAS_CONFIGURABLE
            | JS_PROP_HAS_WRITABLE | JS_PROP_HAS_ENUMERABLE;
    }
    return JS_DefineProperty(context, receiver, atom, value, JS_UNDEFINED,
                             JS_UNDEFINED, flags) < 0 ? -1 : 0;
}

static JSValue js_runtime_lazy_bootstrap_property(
    JSContext *context, JSValueConst this_value, int argc,
    JSValueConst *argv, int magic)
{
    (void) this_value;
    if (magic < 0
        || (size_t) magic
               >= sizeof(lazy_bootstrap_properties)
                      / sizeof(lazy_bootstrap_properties[0])) {
        return JS_ThrowInternalError(context,
                                     "invalid lazy bootstrap property");
    }
    const LazyBootstrapProperty *property =
        &lazy_bootstrap_properties[magic];
    DomBridge *bridge = JS_GetContextOpaque(context);
    ScriptRuntime *runtime = bridge == NULL ? NULL : bridge->host;
#ifndef TILEFINCH_NO_TRACE
    if (tilefinch_trace_js_startup()
        && runtime != NULL
        && runtime->lazy_bootstrap_state[property->feature] == 0) {
        fprintf(stderr, "javascript-lazy-bootstrap trigger=\"%s\"\n",
                property->name);
    }
#endif
    if (!runtime_load_lazy_bootstrap(
            runtime, (LazyBootstrapFeature) property->feature)) {
        return JS_ThrowInternalError(
            context, "%s support could not be initialized",
            runtime_lazy_bootstrap_name(
                (LazyBootstrapFeature) property->feature));
    }
    JSValue target = runtime_lazy_bootstrap_target(context, property->target);
    if (JS_IsException(target)) return target;
    if (argc != 0) {
        /* A prototype accessor (outerText) writes with the original
           receiver too. */
        JSAtom atom = JS_NewAtom(context, property->name);
        int result = atom == JS_ATOM_NULL ? -1
            : runtime_lazy_bootstrap_assign(
                  runtime, (size_t) magic, context, target, atom, argv[0],
                  property->target == LAZY_BOOTSTRAP_GLOBAL
                      ? target : this_value);
        if (atom != JS_ATOM_NULL) JS_FreeAtom(context, atom);
        JS_FreeValue(context, target);
        return result < 0 ? JS_EXCEPTION : JS_UNDEFINED;
    }
    /* The placeholder passes a read on to the member the module defined,
       which is in the browser's view of the target: a page that wrapped
       this placeholder still holds its wrapper on its own view (the
       interface snapshot), and reading that would come back here. A
       prototype accessor (document.fonts) reads with the original
       receiver; the receiver does not matter for prototype methods. */
    void *previous = JS_EnterBrowserCode(context);
    JSAtom atom = JS_NewAtom(context, property->name);
    JSValue result = atom == JS_ATOM_NULL ? JS_EXCEPTION
        : JS_GetPropertyInternal(
              context, target, atom,
              property->target == LAZY_BOOTSTRAP_GLOBAL ? target : this_value,
              0);
    JS_LeaveBrowserCode(context, previous);
    if (atom != JS_ATOM_NULL) JS_FreeAtom(context, atom);
    JS_FreeValue(context, target);
    return result;
}

static bool runtime_install_lazy_bootstrap_feature(
    ScriptRuntime *runtime, LazyBootstrapFeature feature)
{
    if (runtime == NULL || runtime->context == NULL) return false;
    for (size_t i = 0;
         i < sizeof(lazy_bootstrap_properties)
                 / sizeof(lazy_bootstrap_properties[0]); i++) {
        const LazyBootstrapProperty *property =
            &lazy_bootstrap_properties[i];
        if (property->feature != feature) continue;
        JSValue target = runtime_lazy_bootstrap_target(
            runtime->context, property->target);
        if (JS_IsException(target)) {
            JS_FreeValue(runtime->context, target);
            return false;
        }
        JSAtom atom = JS_NewAtom(runtime->context, property->name);
        JSValue getter = JS_NewCFunctionMagic(
            runtime->context, js_runtime_lazy_bootstrap_property,
            property->name, 0, JS_CFUNC_generic_magic, (int) i);
        JSValue setter = JS_NewCFunctionMagic(
            runtime->context, js_runtime_lazy_bootstrap_property,
            property->name, 1, JS_CFUNC_generic_magic, (int) i);
        bool ok = atom != JS_ATOM_NULL
            && !JS_IsException(getter) && !JS_IsException(setter);
        if (ok) {
            ok = JS_DefinePropertyGetSet(
                runtime->context, target, atom, getter, setter,
                JS_PROP_CONFIGURABLE | JS_PROP_ENUMERABLE) >= 0;
            /* DefinePropertyGetSet consumes both functions. */
            getter = JS_UNDEFINED;
            setter = JS_UNDEFINED;
        }
        JS_FreeValue(runtime->context, getter);
        JS_FreeValue(runtime->context, setter);
        JS_FreeAtom(runtime->context, atom);
        JS_FreeValue(runtime->context, target);
        if (!ok) return false;
    }
    return true;
}

/* hardening.js captures this and deletes it. With no argument it is the
   claim of the lazy module loading now: that module's LazyBootstrapFeature
   the first time in its load, -1 after (and when none loads), so only the
   module's own first statement gets its hook publisher. With a feature, it
   is whether that feature is still loading. */
static JSValue js_runtime_lazy_loading(
    JSContext *context, JSValueConst this_value, int argc,
    JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    ScriptRuntime *host = bridge == NULL ? NULL : bridge->host;
    if (argc == 0 || JS_IsUndefined(argv[0])) {
        if (host == NULL || host->lazy_loading_feature == 0
            || host->lazy_hook_claimed) return JS_NewInt32(context, -1);
        host->lazy_hook_claimed = true;
        return JS_NewInt32(context, host->lazy_loading_feature - 1);
    }
    int32_t feature = -1;
    if (JS_ToInt32(context, &feature, argv[0]) != 0) return JS_EXCEPTION;
    return JS_NewBool(context, host != NULL && feature >= 0
        && feature < LAZY_BOOTSTRAP_COUNT
        && host->lazy_bootstrap_state[feature] == 1);
}

/* The ensure natives: each loads its feature's module and answers true,
   or throws. A function argument (the caller's step that builds the
   module's objects, such as its factory call) runs after the module, in
   the same marking window (runtime_platform_window_open), so interfaces
   it creates are marked as the module's own; its result is returned. */
static JSValue runtime_ensure_lazy_bootstrap(
    JSContext *context, LazyBootstrapFeature feature, int argc,
    JSValueConst *argv, const char *failure)
{
    DomBridge *bridge = JS_GetContextOpaque(context);
    ScriptRuntime *runtime = bridge == NULL ? NULL : bridge->host;
    if (runtime == NULL) return JS_ThrowInternalError(context, "%s", failure);
    bool has_callback = argc > 0 && JS_IsFunction(context, argv[0]);
    /* A warm query does not define any interfaces. Reopening the marking
       window would snapshot and rescan them on every such call (including
       Canvas dimension accesses). Keep the window for first use and for
       callbacks that can install additional browser objects. */
    if (!has_callback && runtime->lazy_bootstrap_state[feature] == 2)
        return JS_TRUE;
    bool window = runtime_platform_window_open(runtime);
    bool loaded = runtime_load_lazy_bootstrap(runtime, feature);
    JSValue result = JS_TRUE;
    if (loaded && has_callback)
        result = JS_Call(context, argv[0], JS_UNDEFINED, 0, NULL);
    runtime_platform_window_close(runtime, window, loaded);
    if (!loaded) return JS_ThrowInternalError(context, "%s", failure);
    return result;
}

#define RUNTIME_ENSURE_NATIVE(name, feature, failure)                      \
    static JSValue js_runtime_ensure_##name##_bootstrap(                   \
        JSContext *context, JSValueConst this_value, int argc,             \
        JSValueConst *argv)                                                \
    {                                                                      \
        (void) this_value;                                                 \
        return runtime_ensure_lazy_bootstrap(context, feature, argc, argv, \
                                             failure);                     \
    }
RUNTIME_ENSURE_NATIVE(shadow, LAZY_BOOTSTRAP_SHADOW,
                      "Shadow DOM ownership could not be initialized")
RUNTIME_ENSURE_NATIVE(documents, LAZY_BOOTSTRAP_DOCUMENTS,
                      "Secondary documents could not be initialized")
RUNTIME_ENSURE_NATIVE(forms, LAZY_BOOTSTRAP_FORMS,
                      "Form collections could not be initialized")
RUNTIME_ENSURE_NATIVE(navigation, LAZY_BOOTSTRAP_NAVIGATION,
                      "Navigation could not be initialized")
RUNTIME_ENSURE_NATIVE(traversal, LAZY_BOOTSTRAP_TRAVERSAL,
                      "DOM traversal could not be initialized")
RUNTIME_ENSURE_NATIVE(rule, LAZY_BOOTSTRAP_CSSOM_RULES,
                      "CSSOM rules could not be initialized")
RUNTIME_ENSURE_NATIVE(frame_clone, LAZY_BOOTSTRAP_FRAME_CLONE,
                      "Window messaging could not be initialized")
RUNTIME_ENSURE_NATIVE(geometry, LAZY_BOOTSTRAP_GEOMETRY,
                      "Layout-less geometry could not be initialized")
RUNTIME_ENSURE_NATIVE(validation, LAZY_BOOTSTRAP_VALIDATION,
                      "Constraint validation could not be initialized")
RUNTIME_ENSURE_NATIVE(detached_documents, LAZY_BOOTSTRAP_DETACHED_DOCUMENTS,
                      "Detached documents could not be initialized")
RUNTIME_ENSURE_NATIVE(dom_attributes, LAZY_BOOTSTRAP_DOM_ATTRIBUTES,
                      "DOM attribute namespaces could not be initialized")
RUNTIME_ENSURE_NATIVE(subtle_crypto, LAZY_BOOTSTRAP_SUBTLE_CRYPTO,
                      "SubtleCrypto could not be initialized")
#ifndef TILEFINCH_LIBRARY
RUNTIME_ENSURE_NATIVE(multiplayer, LAZY_BOOTSTRAP_MULTIPLAYER,
                      "Multiplayer could not be initialized")
#endif
RUNTIME_ENSURE_NATIVE(gpu, LAZY_BOOTSTRAP_GPU,
                      "WebGPU could not be initialized")
RUNTIME_ENSURE_NATIVE(event_source, LAZY_BOOTSTRAP_EVENT_SOURCE,
                      "EventSource could not be initialized")
RUNTIME_ENSURE_NATIVE(file_reader, LAZY_BOOTSTRAP_FILE_READER,
                      "FileReader could not be initialized")
RUNTIME_ENSURE_NATIVE(websocket, LAZY_BOOTSTRAP_WEBSOCKET,
                      "WebSocket could not be initialized")
RUNTIME_ENSURE_NATIVE(range, LAZY_BOOTSTRAP_RANGE,
                      "Range could not be initialized")
RUNTIME_ENSURE_NATIVE(canvas, LAZY_BOOTSTRAP_CANVAS,
                      "Canvas support could not be initialized")
RUNTIME_ENSURE_NATIVE(motion, LAZY_BOOTSTRAP_MOTION,
                      "Motion support could not be initialized")
#ifndef TILEFINCH_DISABLE_WEBGL
RUNTIME_ENSURE_NATIVE(webgl, LAZY_BOOTSTRAP_WEBGL,
                      "WebGL support could not be initialized")
#endif
#undef RUNTIME_ENSURE_NATIVE

static JSContext *js_runtime_worker_realm_context(
    ScriptRuntime *host, JSValueConst global)
{
    if (host == NULL || !JS_IsObject(global)) return NULL;
    for (size_t slot = 0; slot < SCRIPT_WORKER_REALM_LIMIT; slot++) {
        if (host->worker_realms[slot].context != NULL
            && JS_VALUE_GET_PTR(host->worker_realms[slot].global)
                   == JS_VALUE_GET_PTR(global))
            return host->worker_realms[slot].context;
    }
    return NULL;
}

/* Copy every own property of the page-side scope object onto the realm's
   global object: data properties by value, accessors by getter/setter, all
   with their original attributes. The page-realm functions keep working when
   called from the worker realm because QuickJS invokes C and script
   functions in the realm that created them. */
static bool js_runtime_copy_scope_properties(
    JSContext *context, JSContext *realm, JSValueConst global,
    JSValueConst scope)
{
    JSPropertyEnum *properties = NULL;
    uint32_t count = 0;
    if (JS_GetOwnPropertyNames(
            context, &properties, &count, scope,
            JS_GPN_STRING_MASK | JS_GPN_SYMBOL_MASK) < 0)
        return false;
    bool ok = true;
    for (uint32_t i = 0; ok && i < count; i++) {
        JSPropertyDescriptor descriptor;
        int has = JS_GetOwnProperty(
            context, &descriptor, scope, properties[i].atom);
        if (has < 0) { ok = false; break; }
        if (has == 0) continue;
        int flags = descriptor.flags
            & (JS_PROP_CONFIGURABLE | JS_PROP_WRITABLE | JS_PROP_ENUMERABLE);
        if (descriptor.flags & JS_PROP_GETSET) {
            ok = JS_DefineProperty(
                     realm, global, properties[i].atom, JS_UNDEFINED,
                     descriptor.getter, descriptor.setter,
                     flags | JS_PROP_HAS_GET | JS_PROP_HAS_SET
                         | JS_PROP_HAS_CONFIGURABLE | JS_PROP_HAS_ENUMERABLE)
                 >= 0;
        } else {
            ok = JS_DefineProperty(
                     realm, global, properties[i].atom, descriptor.value,
                     JS_UNDEFINED, JS_UNDEFINED,
                     flags | JS_PROP_HAS_VALUE | JS_PROP_HAS_WRITABLE
                         | JS_PROP_HAS_CONFIGURABLE | JS_PROP_HAS_ENUMERABLE)
                 >= 0;
        }
        JS_FreeValue(context, descriptor.value);
        JS_FreeValue(context, descriptor.getter);
        JS_FreeValue(context, descriptor.setter);
    }
    JS_FreePropertyEnum(context, properties, count);
    return ok;
}

/* The worker platform initializer's nested Worker copies the owner's
   Worker members onto a prototype of its own: a platform layer (QuickJS
   JS_MarkPlatformLayer), so that a nested Worker passes their receiver
   checks. Runs before the worker's script. */
static void runtime_mark_nested_worker(JSContext *realm, JSValueConst global)
{
    JSPropertyDescriptor worker, prototype;
    JSAtom worker_atom = JS_NewAtom(realm, "Worker");
    JSAtom prototype_atom = JS_NewAtom(realm, "prototype");
    if (worker_atom != JS_ATOM_NULL && prototype_atom != JS_ATOM_NULL
        && JS_GetOwnProperty(realm, &worker, global, worker_atom) > 0) {
        if ((worker.flags & JS_PROP_GETSET) == 0
            && JS_IsFunction(realm, worker.value)
            && JS_GetOwnProperty(realm, &prototype, worker.value,
                                 prototype_atom) > 0) {
            JS_MarkPlatformLayer(realm, prototype.value);
            JS_FreeValue(realm, prototype.value);
            JS_FreeValue(realm, prototype.getter);
            JS_FreeValue(realm, prototype.setter);
        }
        JS_FreeValue(realm, worker.value);
        JS_FreeValue(realm, worker.getter);
        JS_FreeValue(realm, worker.setter);
    }
    if (worker_atom != JS_ATOM_NULL) JS_FreeAtom(realm, worker_atom);
    if (prototype_atom != JS_ATOM_NULL) JS_FreeAtom(realm, prototype_atom);
    if (JS_HasException(realm)) JS_FreeValue(realm, JS_GetException(realm));
}

/* createWorkerRealm(scope, prototype, internal_init): a fresh context whose global object
   inherits from `prototype` (DedicatedWorkerGlobalScope.prototype) and owns a
   copy of every scope property plus `self`. The optional bounded initializer
   is authored browser bootstrap, evaluated before the realm is published; it
   is not a second author-script evaluator and therefore does not bypass the
   worker-src check in js_runtime_run_worker. Returns that global. */
static JSValue js_runtime_create_worker_realm(
    JSContext *context, JSValueConst this_value, int argc,
    JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    if (bridge == NULL || bridge->host == NULL || argc < 2
        || !JS_IsObject(argv[0]) || !JS_IsObject(argv[1]))
        return JS_ThrowTypeError(context, "invalid worker realm request");
    size_t initializer_length = 0;
    const char *initializer = NULL;
    if (argc > 2 && !JS_IsUndefined(argv[2])) {
        initializer = JS_ToCStringLen(
            context, &initializer_length, argv[2]);
        if (initializer == NULL) return JS_EXCEPTION;
        if (initializer_length >
            SCRIPT_WORKER_REALM_INITIALIZER_MAX_BYTES) {
            JS_FreeCString(context, initializer);
            return JS_ThrowRangeError(
                context, "worker realm initializer exceeds bound");
        }
    }
    ScriptRuntime *host = bridge->host;
#ifdef TILEFINCH_TEST_FAULTS
    if (tilefinch_test_faults()->refuse_next_worker_realm) {
        tilefinch_test_faults()->refuse_next_worker_realm = false;
        if (initializer != NULL) JS_FreeCString(context, initializer);
        return JS_ThrowOutOfMemory(context);
    }
#endif
    size_t slot = SCRIPT_WORKER_REALM_LIMIT;
    for (size_t i = 0; i < SCRIPT_WORKER_REALM_LIMIT; i++) {
        if (host->worker_realms[i].context == NULL) { slot = i; break; }
    }
    if (slot == SCRIPT_WORKER_REALM_LIMIT) {
        if (initializer != NULL) JS_FreeCString(context, initializer);
        return JS_ThrowRangeError(context, "worker realm quota exceeded");
    }
    JSContext *realm = JS_NewContext(host->runtime);
    if (realm == NULL) {
        if (initializer != NULL) JS_FreeCString(context, initializer);
        return JS_ThrowOutOfMemory(context);
    }
    JS_SetContextOpaque(realm, bridge);
    if (host->interface_snapshot) JS_PlanInterfaceSnapshot(realm);
#if defined(TILEFINCH_QUICKJS_DYNAMIC_CODE_POLICY)
    JS_SetDynamicCodeEnabled(realm, bridge->dynamic_code_allowed);
    JS_SetHostGetCodeForEval(
        realm, js_runtime_host_get_code_for_eval, NULL);
#endif
    JSValue global = JS_GetGlobalObject(realm);
    bool ok = !JS_IsException(global)
        && js_wasm_guard_buffer_transfer(realm)
        && JS_SetPrototype(realm, global, argv[1]) >= 0
        && js_runtime_copy_scope_properties(context, realm, global, argv[0])
        && JS_DefinePropertyValueStr(
               realm, global, "self", JS_DupValue(realm, global),
               JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE) >= 0;
    JSValue initializer_result = JS_UNDEFINED;
    if (ok && initializer != NULL) {
        /* The worker platform initializer is the browser's code. */
        initializer_result = JS_Eval(
            realm, initializer, initializer_length, "<worker-platform>",
            JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_TRUSTED);
        ok = !JS_IsException(initializer_result);
    }
    if (ok && initializer != NULL) runtime_mark_nested_worker(realm, global);
    if (ok && host->interface_snapshot)
        runtime_snapshot_interfaces(realm, true);
    if (initializer != NULL) JS_FreeCString(context, initializer);
    if (!ok) {
        JSValue exception = JS_IsException(initializer_result)
            ? JS_GetException(realm) : JS_UNDEFINED;
        JS_FreeValue(realm, initializer_result);
        JS_FreeValue(realm, global);
        JS_FreeContext(realm);
        return JS_IsUndefined(exception)
            ? JS_EXCEPTION : JS_Throw(context, exception);
    }
    JS_FreeValue(realm, initializer_result);
    host->worker_realms[slot].context = realm;
    host->worker_realms[slot].global = JS_DupValue(realm, global);
    return global;
}

static JSValue js_runtime_destroy_worker_realm(
    JSContext *context, JSValueConst this_value, int argc,
    JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    if (bridge == NULL || bridge->host == NULL || argc < 1)
        return JS_UNDEFINED;
    ScriptRuntime *host = bridge->host;
    for (size_t slot = 0; slot < SCRIPT_WORKER_REALM_LIMIT; slot++) {
        if (host->worker_realms[slot].context == NULL
            || JS_VALUE_GET_PTR(host->worker_realms[slot].global)
                   != JS_VALUE_GET_PTR(argv[0]))
            continue;
        JSContext *realm = host->worker_realms[slot].context;
        JS_RetireContext(realm);
        JS_FreeValue(realm, host->worker_realms[slot].global);
        host->worker_realms[slot].global = JS_UNDEFINED;
        host->worker_realms[slot].context = NULL;
        /* Objects created in the realm stay valid: functions hold their own
           realm references, so the context is released when the last one
           goes away. */
        JS_FreeContext(realm);
        return JS_UNDEFINED;
    }
    return JS_UNDEFINED;
}

static JSValue js_runtime_run_worker(
    JSContext *context, JSValueConst this_value, int argc,
    JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    if (bridge == NULL || bridge->document == NULL || argc < 3)
        return JS_ThrowTypeError(context, "invalid worker invocation");
    size_t source_length = 0;
    const char *source = JS_ToCStringLen(context, &source_length, argv[1]);
    const char *url = JS_ToCString(context, argv[2]);
    int32_t operation = 0;
    if (argc > 3 && JS_ToInt32(context, &operation, argv[3]) < 0) {
        if (source != NULL) JS_FreeCString(context, source);
        if (url != NULL) JS_FreeCString(context, url);
        return JS_EXCEPTION;
    }
    TilefinchCredentialsMode module_credentials =
        TILEFINCH_CREDENTIALS_SAME_ORIGIN;
    if (operation == 1 && argc > 4 && !JS_IsUndefined(argv[4])) {
        const char *credentials = JS_ToCString(context, argv[4]);
        if (credentials == NULL) {
            if (source != NULL) JS_FreeCString(context, source);
            if (url != NULL) JS_FreeCString(context, url);
            return JS_EXCEPTION;
        }
        if (strcmp(credentials, "omit") == 0) {
            module_credentials = TILEFINCH_CREDENTIALS_OMIT;
        } else if (strcmp(credentials, "include") == 0) {
            module_credentials = TILEFINCH_CREDENTIALS_INCLUDE;
        } else if (strcmp(credentials, "same-origin") != 0) {
            JS_FreeCString(context, credentials);
            if (source != NULL) JS_FreeCString(context, source);
            if (url != NULL) JS_FreeCString(context, url);
            return JS_ThrowTypeError(
                context, "invalid module Worker credentials mode");
        }
        JS_FreeCString(context, credentials);
    }
    if (source == NULL || url == NULL) {
        if (source != NULL) JS_FreeCString(context, source);
        if (url != NULL) JS_FreeCString(context, url);
        return JS_EXCEPTION;
    }
    const TilefinchContentSecurityPolicy *csp =
        &bridge->document->content_security_policy;
    bool allowed = operation == 3
        || (operation == 4 && bridge->dynamic_code_allowed)
        || (operation == 2
            ? tilefinch_csp_allows_request(
                  csp, TILEFINCH_DESTINATION_SCRIPT, url)
            : tilefinch_csp_allows_worker(csp, url));
    if (!allowed || source_length > bridge->maximum_script_file_bytes) {
        JS_FreeCString(context, source);
        JS_FreeCString(context, url);
        return allowed
            ? JS_ThrowRangeError(context, "worker source quota exceeded")
            : JS_ThrowTypeError(
                  context, operation == 2
                      ? "worker import blocked by Content Security Policy"
                      : operation == 4
                          ? "worker string timer blocked by Content Security Policy"
                          : "worker blocked by Content Security Policy");
    }
#ifndef TILEFINCH_NO_TRACE
    if (tilefinch_trace_worker_source()) {
        const size_t trace_limit = 16u * 1024u;
        size_t trace_length = source_length < trace_limit
            ? source_length : trace_limit;
        fprintf(stderr, "tilefinch-worker-source: url=%s bytes=%zu shown=%zu\n",
                url, source_length, trace_length);
        if (trace_length != 0)
            (void) fwrite(source, 1u, trace_length, stderr);
        fprintf(stderr, "\ntilefinch-worker-source-end: truncated=%d\n",
                source_length > trace_length ? 1 : 0);
    }
#endif
    /* Classic scripts use the worker global directly. Module workers compile
       as actual modules: tokens in strings/comments are never rewritten, the
       top-level this value is undefined, and import.meta comes from QuickJS. */
    JSContext *realm = js_runtime_worker_realm_context(bridge->host, argv[0]);
    if (realm == NULL) {
        JS_FreeCString(context, source);
        JS_FreeCString(context, url);
        return JS_ThrowTypeError(context, "worker realm is not active");
    }
#if defined(CONFIG_PROPERTY_FAULT_TRACE)
    runtime_configure_property_fault_trace(JS_GetRuntime(realm));
#endif
    JSValue result;
    if (operation == 1) {
        bool registered = js_rt_runtime_module_root_register(
            bridge->host, url, url, NULL,
            module_credentials);
        result = registered
            ? JS_Eval(realm, source, source_length, url,
                      JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY)
            : JS_ThrowRangeError(realm, "worker module metadata limit exceeded");
        if (!JS_IsException(result)
            && !js_rt_module_set_import_meta(realm, result, url, true)) {
            JS_FreeValue(realm, result);
            result = JS_EXCEPTION;
        }
        if (!JS_IsException(result)) result = JS_EvalFunction(realm, result);
        /* An evaluation that threw before its first await has rejected the
           module's promise: report it as a classic worker's throw. */
        if (!JS_IsException(result)
            && JS_PromiseState(realm, result) == JS_PROMISE_REJECTED) {
            JSValue reason = JS_PromiseResult(realm, result);
            JS_FreeValue(realm, result);
            result = JS_Throw(realm, reason);
        }
    } else {
        result = JS_Eval(
            realm, source, source_length, url, JS_EVAL_TYPE_GLOBAL);
    }
    JS_FreeCString(context, source);
    JS_FreeCString(context, url);
    if (JS_IsException(result)) {
        JSValue exception = JS_GetException(realm);
        return JS_Throw(context, exception);
    }
    return result;
}

static JSValue js_runtime_trace_worker_message(
    JSContext *context, JSValueConst this_value, int argc,
    JSValueConst *argv)
{
    (void) this_value;
#ifndef TILEFINCH_NO_TRACE
    const char *trace_filter = getenv("TILEFINCH_TRACE_WORKER_MESSAGES");
    if (trace_filter != NULL && argc == 1) {
        const char *direction = JS_ToCString(context, argv[0]);
        if (direction == NULL) {
            JSValue exception = JS_GetException(context);
            JS_FreeValue(context, exception);
            return JS_FALSE;
        }
        bool selected = trace_filter[0] == '\0'
            || strcmp(trace_filter, "1") == 0
            || strcmp(trace_filter, direction) == 0;
        JS_FreeCString(context, direction);
        return JS_NewBool(context, selected);
    }
    if (trace_filter != NULL && argc >= 2) {
        const char *direction = JS_ToCString(context, argv[0]);
        if (direction != NULL) {
            /* A busy worker can exchange hundreds of structured messages.
               Validation often needs only one boundary (for example the
               first owner-handler failure), and serializing every payload
               perturbs both heap pressure and timer cadence.  Preserve the
               historical "1"/empty all-directions mode while accepting an
               exact direction name as a low-overhead filter. */
            bool selected = trace_filter[0] == '\0'
                || strcmp(trace_filter, "1") == 0
                || strcmp(trace_filter, direction) == 0;
            if (!selected) {
                JS_FreeCString(context, direction);
                return JS_UNDEFINED;
            }
            if (JS_IsString(argv[1])) {
                size_t length = 0;
                const char *message = JS_ToCStringLen(
                    context, &length, argv[1]);
                if (message != NULL) {
                    const size_t trace_limit = 16u * 1024u;
                    size_t shown = length < trace_limit
                        ? length : trace_limit;
                    fprintf(stderr,
                            "tilefinch-worker-message: direction=%s "
                            "type=string bytes=%zu shown=%zu\n",
                            direction, length, shown);
                    if (shown != 0)
                        (void) fwrite(message, 1u, shown, stderr);
                    fprintf(stderr,
                            "\ntilefinch-worker-message-end: truncated=%d\n",
                            length > shown ? 1 : 0);
                    JS_FreeCString(context, message);
                } else {
                    JSValue exception = JS_GetException(context);
                    JS_FreeValue(context, exception);
                }
            } else {
                /* Validation-only tracing must expose the structured-clone
                   payload, not merely its type: challenge workers commonly
                   return small records whose field values identify the first
                   standards mismatch.  Keep this bounded and fail-soft; a
                   hostile toJSON/getter must never perturb ordinary builds. */
                JSValue json = JS_JSONStringify(
                    context, argv[1], JS_UNDEFINED, JS_UNDEFINED);
                if (!JS_IsException(json) && JS_IsString(json)) {
                    size_t length = 0;
                    const char *message = JS_ToCStringLen(
                        context, &length, json);
                    if (message != NULL) {
                        const size_t trace_limit = 16u * 1024u;
                        size_t shown = length < trace_limit
                            ? length : trace_limit;
                        fprintf(stderr,
                                "tilefinch-worker-message: direction=%s "
                                "type=json bytes=%zu shown=%zu\n",
                                direction, length, shown);
                        if (shown != 0)
                            (void) fwrite(message, 1u, shown, stderr);
                        fprintf(stderr,
                                "\ntilefinch-worker-message-end: "
                                "truncated=%d\n",
                                length > shown ? 1 : 0);
                        JS_FreeCString(context, message);
                    } else {
                        JSValue exception = JS_GetException(context);
                        JS_FreeValue(context, exception);
                    }
                } else {
                    if (JS_IsException(json)) {
                        JSValue exception = JS_GetException(context);
                        JS_FreeValue(context, exception);
                    }
                    fprintf(stderr,
                            "tilefinch-worker-message: direction=%s "
                            "type=non-string\n",
                            direction);
                }
                JS_FreeValue(context, json);
            }
            JS_FreeCString(context, direction);
        } else {
            JSValue exception = JS_GetException(context);
            JS_FreeValue(context, exception);
        }
    }
#else
    (void) context;
    (void) argc;
    (void) argv;
#endif
    return JS_UNDEFINED;
}

#if defined(CONFIG_PROPERTY_FAULT_TRACE)
static void runtime_configure_property_fault_trace(JSRuntime *runtime)
{
    const char *trace_value = tilefinch_trace_js_property_faults_value();
    uint32_t limit = 0u;
    if (trace_value != NULL && trace_value[0] != '\0'
        && strcmp(trace_value, "0") != 0) {
        char *end = NULL;
        unsigned long requested = strtoul(trace_value, &end, 10);
        limit = 32u;
        if (end != trace_value && *end == '\0') {
            if (requested < 1u)
                requested = 1u;
            if (requested > 128u)
                requested = 128u;
            limit = (uint32_t) requested;
        }
    }
    JS_SetPropertyFaultTraceLimit(runtime, limit);
}
#endif

/* The realm's native entry points, in install order. Install order is the
   global's own-property order, so rows are appended where the native
   belongs in that order, not grouped by owner. Flags carry each native's
   descriptor policy (js_runtime_internal.h); a native without flags is
   frozen (neither writable nor configurable), which is also why the
   bootstrap's protected-hook list leaves natives out. The ensure natives
   of the features whose eager consumer loads them are TRANSIENT, and
   hardening.js deletes them before page script; Canvas, Motion and WebGL
   stay, as eager code calls them by name. */
static const JsRtNative runtime_entry_natives[] = {
    { "__tilefinchEnsureShadowBootstrap",
      js_runtime_ensure_shadow_bootstrap, 0,
      JS_RT_NATIVE_TRANSIENT },
    { "__tilefinchEnsureCanvasBootstrap",
      js_runtime_ensure_canvas_bootstrap, 0, JS_RT_NATIVE_UNPROFILED },
    { "__tilefinchEnsureMotionBootstrap",
      js_runtime_ensure_motion_bootstrap, 0, JS_RT_NATIVE_UNPROFILED },
#ifndef TILEFINCH_DISABLE_WEBGL
    { "__tilefinchEnsureWebGLBootstrap",
      js_runtime_ensure_webgl_bootstrap, 0, JS_RT_NATIVE_UNPROFILED },
#endif
    { "__tilefinchEnsureDocumentsBootstrap",
      js_runtime_ensure_documents_bootstrap, 0,
      JS_RT_NATIVE_TRANSIENT },
    { "__tilefinchEnsureFormsBootstrap",
      js_runtime_ensure_forms_bootstrap, 0,
      JS_RT_NATIVE_TRANSIENT },
    { "__tilefinchEnsureNavigationBootstrap",
      js_runtime_ensure_navigation_bootstrap, 0, JS_RT_NATIVE_TRANSIENT },
    { "__tilefinchEnsureTraversalBootstrap",
      js_runtime_ensure_traversal_bootstrap, 0,
      JS_RT_NATIVE_TRANSIENT },
    { "__tilefinchEnsureRuleBootstrap",
      js_runtime_ensure_rule_bootstrap, 0,
      JS_RT_NATIVE_UNPROFILED | JS_RT_NATIVE_TRANSIENT },
    { "__tilefinchEnsureFrameCloneBootstrap",
      js_runtime_ensure_frame_clone_bootstrap, 0,
      JS_RT_NATIVE_TRANSIENT },
    { "__tilefinchEnsureGeometryBootstrap",
      js_runtime_ensure_geometry_bootstrap, 0,
      JS_RT_NATIVE_TRANSIENT },
    { "__tilefinchEnsureValidationBootstrap",
      js_runtime_ensure_validation_bootstrap, 0,
      JS_RT_NATIVE_TRANSIENT },
    { "__tilefinchEnsureDetachedDocumentsBootstrap",
      js_runtime_ensure_detached_documents_bootstrap, 0,
      JS_RT_NATIVE_TRANSIENT },
    { "__tilefinchEnsureDOMAttributesBootstrap",
      js_runtime_ensure_dom_attributes_bootstrap, 0,
      JS_RT_NATIVE_TRANSIENT },
    { "__tilefinchEnsureSubtleCryptoBootstrap",
      js_runtime_ensure_subtle_crypto_bootstrap, 0,
      JS_RT_NATIVE_TRANSIENT },
#ifndef TILEFINCH_LIBRARY
    { "__tilefinchEnsureMultiplayerBootstrap",
      js_runtime_ensure_multiplayer_bootstrap, 0,
      JS_RT_NATIVE_TRANSIENT },
#endif
    { "__tilefinchEnsureGPUBootstrap",
      js_runtime_ensure_gpu_bootstrap, 0,
      JS_RT_NATIVE_TRANSIENT },
    { "__tilefinchEnsureEventSourceBootstrap",
      js_runtime_ensure_event_source_bootstrap, 0,
      JS_RT_NATIVE_TRANSIENT },
    { "__tilefinchEnsureFileReaderBootstrap",
      js_runtime_ensure_file_reader_bootstrap, 0,
      JS_RT_NATIVE_TRANSIENT },
    { "__tilefinchEnsureWebSocketBootstrap",
      js_runtime_ensure_websocket_bootstrap, 0,
      JS_RT_NATIVE_TRANSIENT },
    { "__tilefinchEnsureRangeBootstrap",
      js_runtime_ensure_range_bootstrap, 0,
      JS_RT_NATIVE_TRANSIENT },
    { "__tilefinchLazyLoading", js_runtime_lazy_loading, 0,
      JS_RT_NATIVE_TRANSIENT | JS_RT_NATIVE_UNPROFILED },
};

/* dom.js marks native layers with this and removes it before page script.
   A private lazy interface instead supplies its new prototype followed by
   the operations whose Web IDL argument counts need marking. */
static JSValue js_runtime_mark_platform_layer(
    JSContext *context, JSValueConst this_value, int argc,
    JSValueConst *argv)
{
    (void) this_value;
    if (argc == 1) JS_MarkPlatformLayer(context, argv[0]);
    if (argc > 1) {
        JS_MarkPlatformInterface(context, argv[0], 0);
        for (int i = 1; i < argc; i++)
            (void) JS_SetRequiredArguments(context, argv[i]);
    }
    return JS_UNDEFINED;
}

static const JsRtNative runtime_natives_first[] = {
    { "__tilefinchMarkPlatformLayer", js_runtime_mark_platform_layer, 1,
      JS_RT_NATIVE_TRANSIENT | JS_RT_NATIVE_UNPROFILED },
    { "__tilefinchCssSupports", js_css_supports, 2, 0 },
    { "__tilefinchSelectorSyntaxValid", js_selector_syntax_valid, 1, 0 },
    { "__tilefinchFontShorthandValid", js_font_shorthand_valid, 1, 0 },
    { "__tilefinchCompileInlineEventHandler",
      js_compile_inline_event_handler, 4, 0 },
    { "__tilefinchStylesheetHasMotionKeyframes",
      js_stylesheet_has_motion_keyframes, 0, 0 },
#ifndef TILEFINCH_DISABLE_WASM
    { "__tilefinchWasmAvailable", js_wasm_available, 0, 0 },
    { "__tilefinchWasmInstantiate", js_wasm_instantiate, 2, 0 },
    { "__tilefinchWasmCompile", js_wasm_compile, 1, 0 },
    { "__tilefinchWasmValidate", js_wasm_validate, 1, 0 },
    { "__tilefinchWasmModuleInfo", js_wasm_module_info, 3, 0 },
    { "__tilefinchWasmMemoryGrow", js_wasm_memory_grow, 2, 0 },
    { "__tilefinchWasmGlobalGet", js_wasm_global_get, 2, 0 },
    { "__tilefinchWasmGlobalSet", js_wasm_global_set, 3, 0 },
    { "__tilefinchWasmDetachBuffer", js_wasm_detach_buffer, 1, 0 },
    { "__tilefinchWasmSnapshotSource", js_wasm_snapshot_source, 1, 0 },
#endif
    { "__tilefinchCompressionRun",
      js_compression_run, 3, JS_RT_NATIVE_COMPRESSION_STREAMS },
    { "__tilefinchBody", js_dom_body, 0, 0 },
    { "__tilefinchDocumentElement", js_dom_document_element, 0, 0 },
    { "__tilefinchQuery", js_dom_query, 1, 0 },
    { "__tilefinchQueryAll", js_dom_query_all, 2, 0 },
    /* dom.js captures and deletes both. */
    { "__tilefinchRegisterShadowRoot", js_dom_register_shadow_root, 1,
      JS_RT_NATIVE_TRANSIENT },
    { "__tilefinchAssignSlot", js_dom_assign_slot, 1,
      JS_RT_NATIVE_TRANSIENT },
    { "__tilefinchConstructedSheetText",
      js_dom_constructed_sheet_text, 2, JS_RT_NATIVE_TRANSIENT },
    { "__tilefinchSheetRevision",
      js_dom_sheet_revision, 1, JS_RT_NATIVE_TRANSIENT },
    { "__tilefinchCssStatementEnds",
      js_css_statement_ends, 1, JS_RT_NATIVE_TRANSIENT },
    { "__tilefinchSetAdoptedSheets",
      js_dom_set_adopted_sheets, 2, JS_RT_NATIVE_TRANSIENT },
    { "__tilefinchMatches", js_dom_matches, 2, 0 },
    { "__tilefinchClosest", js_dom_closest, 2, 0 },
    { "__tilefinchMakeFastGetter", js_dom_make_fast_getter, 3, 0 },
    { "__tilefinchMakeFastMethod", js_dom_make_fast_method, 4, 0 },
    { "__tilefinchRelation", js_dom_relation, 2, 0 },
    { "__tilefinchComparePosition", js_dom_compare_position, 2, 0 },
    { "__tilefinchIsAncestor", js_dom_is_ancestor, 2, 0 },
    { "__tilefinchSelectorsTestAttribute",
      js_dom_selectors_test_attribute, 1, 0 },
    { "__tilefinchNextAncestorEntry", js_dom_next_ancestor_entry, 3, 0 },
    { "__tilefinchIsConnected", js_dom_is_connected, 1, 0 },
    { "__tilefinchRootNode", js_dom_root_node, 2, 0 },
    { "__tilefinchShadowRelevant", js_dom_shadow_relevant, 1, 0 },
    { "__tilefinchPreInsertClear", js_dom_pre_insert_clear, 5, 0 },
    { "__tilefinchNodeOwner", js_dom_node_owner, 2, 0 },
    { "__tilefinchChildren", js_dom_children, 1, 0 },
    { "__tilefinchChildNodes", js_dom_child_nodes, 1, 0 },
    { "__tilefinchLiveNodeList", js_dom_live_node_list, 4, 0 },
    { "__tilefinchDocumentChildNodes", js_dom_document_child_nodes, 0, 0 },
    { "__tilefinchTagName", js_dom_tag_name, 1, 0 },
    { "__tilefinchNodeIdentity", js_dom_node_identity, 3, 0 },
    { "__tilefinchParseColor", js_dom_parse_color, 1, 0 },
    { "__tilefinchCommitCanvasSurface", js_canvas_commit_surface, 8, 0 },
    { "__tilefinchCanvasImageSource", js_canvas_image_source, 1, 0 },
#ifndef TILEFINCH_DISABLE_WEBGL
    { "__tilefinchWebGLRender", js_webgl_render, 8, 0 },
    { "__tilefinchWebGLIndexMaximum", js_webgl_index_maximum, 4, 0 },
    { "__tilefinchWebGLPremultiplyUpload", js_webgl_premultiply_upload, 3, 0 },
    { "__tilefinchWebGLFiniteFloat32", js_webgl_finite_float32, 2, 0 },
    { "__tilefinchWebGLCombineMatrix4", js_webgl_combine_matrix4, 3, 0 },
    { "__tilefinchWebGLReadPixels", js_webgl_read_pixels, 7, 0 },
    { "__tilefinchWebGLSnapshot", js_webgl_snapshot, 1, 0 },
    { "__tilefinchWebGLReleaseSurface", js_webgl_release_surface, 1, 0 },
    { "__tilefinchWebGLPublishFrame", js_webgl_publish_frame, 1, 0 },
#endif
    { "__tilefinchSetFullscreen", js_dom_set_fullscreen, 2, 0 },
    { "__tilefinchPageControlsNotice", js_dom_page_controls_notice, 1, 0 },
    { "__tilefinchCanvasRasterRect", js_canvas_raster_rect, 13, 0 },
    { "__tilefinchCanvasRasterRectBatch", js_canvas_raster_rect_batch, 4, 0 },
    { "__tilefinchCanvasMeasureText", js_canvas_measure_text, 5, 0 },
    { "__tilefinchCanvasRasterPath", js_canvas_raster_path, 21, 0 },
    { "__tilefinchCanvasRasterPaintBatch",
      js_canvas_raster_paint_batch, 4, 0 },
    { "__tilefinchCanvasRasterImage", js_canvas_raster_image, 20, 0 },
    { "__tilefinchCanvasRasterImageBatch",
      js_canvas_raster_image_batch, 5, 0 },
    { "__tilefinchNodeType", js_dom_node_type, 1, 0 },
    { "__tilefinchDescendants", js_dom_descendants, 2, 0 },
    { "__tilefinchCustomElementCandidates",
      js_dom_custom_element_candidates, 2, 0 },
    { "__tilefinchTraverse", js_dom_traverse, 4, 0 },
    { "__tilefinchObserveParserInsertions",
      js_dom_observe_parser_insertions, 1, 0 },
    { "__tilefinchNamedElementIds", js_dom_named_element_ids, 0, 0 },
    { "__tilefinchFrameHandles", js_dom_frame_handles, 1, 0 },
    { "__tilefinchContent", js_dom_content, 1, 0 },
    { "__tilefinchClone", js_dom_clone, 2, 0 },
    { "__tilefinchAttributes", js_dom_attributes, 1, 0 },
    { "__tilefinchCreate", js_dom_create, 2, 0 },
    { "__tilefinchCreateFragment", js_dom_create_fragment, 0, 0 },
    { "__tilefinchCreateText", js_dom_create_text, 1, 0 },
    { "__tilefinchCreateComment", js_dom_create_comment, 1, 0 },
    { "__tilefinchSetCustomState", js_dom_set_custom_state, 2, 0 },
    { "__tilefinchGetCustomState", js_dom_get_custom_state, 2, 0 },
    { "__tilefinchRetainNodeWrapper", js_dom_retain_node_wrapper, 1, 0 },
    { "__tilefinchKeepNodeHandle", js_dom_keep_node_handle, 1, 0 },
    { "__tilefinchHoldHandleRelease", js_dom_hold_handle_release, 1, 0 },
    { "__tilefinchMakeWrapper", js_dom_make_wrapper, 6, 0 },
    { "__tilefinchNodeWrapper", js_dom_node_wrapper, 1, 0 },
    { "__tilefinchNoteEventState", js_dom_note_event_state, 3, 0 },
    { "__tilefinchGrowEventTargets", js_dom_grow_event_targets, 1, 0 },
    { "__tilefinchGetText", js_dom_get_text, 1, 0 },
    { "__tilefinchGetTextPrefix", js_dom_get_text_prefix, 3, 0 },
    { "__tilefinchGetStyleAttributePrefix",
      js_dom_get_style_attribute_prefix, 2, 0 },
    { "__tilefinchInlineMotionHint", js_dom_inline_motion_hint, 2, 0 },
    { "__tilefinchSetText", js_dom_set_text, 2, 0 },
    { "__tilefinchGetInnerHTML", js_dom_get_inner_html, 1, 0 },
    { "__tilefinchSetInnerHTML", js_dom_set_inner_html, 2, 0 },
    { "__tilefinchGetAttribute", js_dom_get_attribute, 2, 0 },
    { "__tilefinchImageProperty", js_dom_image_property, 2, 0 },
};

/* js_fetch_cors_install() runs between the last two tables. */
static const JsRtNative runtime_natives_second[] = {
    { "__tilefinchSetAttribute", js_dom_set_attribute, 3, 0 },
    /* compat.js captures and deletes it (permissions.query()). */
    { "__tilefinchMediaCapturePermission", js_media_capture_permission, 0,
      JS_RT_NATIVE_TRANSIENT },
    { "__tilefinchSetControlValue", js_dom_set_control_value, 2, 0 },
    { "__tilefinchControlChecked", js_dom_control_checked, 1,
      JS_RT_NATIVE_TRANSIENT },
    { "__tilefinchFormDirection", js_dom_form_direction, 1,
      JS_RT_NATIVE_TRANSIENT },
    { "__tilefinchSelectChoice", js_dom_select_choice, 2, 0 },
    { "__tilefinchParserFormOwner", js_dom_parser_form_owner, 1, 0 },
    { "__tilefinchHasParserFormOwners", js_dom_has_parser_form_owners, 0, 0 },
    { "__tilefinchDomVersion", js_dom_version, 0, 0 },
    { "__tilefinchRemoveAttribute", js_dom_remove_attribute, 2, 0 },
    { "__tilefinchStyleGet", js_style_get, 2, 0 },
    { "__tilefinchComputedStyleGet", js_computed_style_get, 2, 0 },
    { "__tilefinchComputedStyleRead", js_computed_style_read, 3, 0 },
    { "__tilefinchComputedStyleValues", js_computed_style_values, 2, 0 },
    { "__tilefinchRenderedText", js_dom_rendered_text, 1, 0 },
    { "__tilefinchComputedStyleSupport", js_computed_style_support, 1, 0 },
    { "__tilefinchTransitionSnapshot", js_transition_snapshot, 2, 0 },
    { "__tilefinchTransitionDiscover", js_transition_discover, 2, 0 },
    { "__tilefinchTimingFunction", js_timing_function, 1, 0 },
    { "__tilefinchAttributeChangeMayAffectHas",
      js_attribute_change_may_affect_has, 3, 0 },
    { "__tilefinchStyleReach", js_style_reach, 2, 0 },
    { "__tilefinchStyleSet", js_style_set, 3, 0 },
    { "__tilefinchAppend", js_dom_append, 2, 0 },
    { "__tilefinchPrepareDynamicSubtree",
      js_dom_prepare_dynamic_subtree, 3, 0 },
    { "__tilefinchInsertBefore", js_dom_insert_before, 3, 0 },
    { "__tilefinchRemove", js_dom_remove, 1, 0 },
    { "__tilefinchRecordEvent", js_dom_record_event, 0, 0 },
    { "__tilefinchRecordEventHandler", js_dom_record_event_handler, 0, 0 },
    { "__tilefinchStorageGet", js_storage_get, 2, 0 },
    { "__tilefinchStorageAvailable", js_storage_available, 0, 0 },
    { "__tilefinchStorageEstimate", js_storage_estimate, 0, 0 },
    { "__tilefinchHeapMemorySnapshot", js_heap_memory_snapshot, 0, 0 },
    { "__tilefinchStorageSet", js_storage_set, 3, 0 },
    { "__tilefinchStorageLength", js_storage_length, 1, 0 },
    { "__tilefinchStorageKey", js_storage_key, 2, 0 },
    { "__tilefinchStorageRemove", js_storage_remove, 2, 0 },
    { "__tilefinchStorageClear", js_storage_clear, 1, 0 },
    { "__tilefinchCookieGet", js_cookie_get, 0, 0 },
    { "__tilefinchCookieSet", js_cookie_set, 1, 0 },
    { "__tilefinchConsoleLog", js_console_log, 1, 0 },
    { "__tilefinchResolveURL", js_resolve_url, 3, 0 },
    { "__tilefinchDocumentBaseURI", js_document_base_uri, 0, 0 },
    { "__tilefinchCurrentDocumentURL", js_current_document_url, 0, 0 },
    { "__tilefinchSecureContext", js_secure_context, 0, 0 },
    { "__tilefinchDocumentDomainValid", js_document_domain_valid, 2, 0 },
    { "__tilefinchDocumentURLRevision", js_document_url_revision, 0, 0 },
    { "__tilefinchSetDocumentURL", js_set_document_url, 1, 0 },
    { "__tilefinchHistoryTarget", js_history_target, 0, 0 },
};

static const JsRtNative runtime_natives_third[] = {
    { "__tilefinchScriptForceAsync", js_script_force_async, 1, 0 },
    { "__tilefinchScriptAsyncAssigned", js_script_async_assigned, 1, 0 },
    { "__tilefinchElementNonce", js_element_nonce, 2, 0 },
    { "__tilefinchCryptoRandomFill", js_crypto_random_fill, 1, 0 },
    { "__tilefinchMediaMatches", js_media_matches, 6, 0 },
    { "__tilefinchDecodeUtf8Valid",
      js_utf8_decode_valid, 2, JS_RT_NATIVE_TRANSIENT },
    { "__tilefinchEncodingName", js_encoding_name, 1, JS_RT_NATIVE_TRANSIENT },
    { "__tilefinchDecodeBytes", js_decode_bytes, 3, JS_RT_NATIVE_TRANSIENT },
    { "__tilefinchEncodeUtf8", js_utf8_encode, 1, JS_RT_NATIVE_TRANSIENT },
    { "__tilefinchBlobFits", js_blob_fits, 1, JS_RT_NATIVE_TRANSIENT },
    { "__tilefinchBlobUtf8Chunk", js_blob_utf8_chunk, 1, JS_RT_NATIVE_TRANSIENT },
    { "__tilefinchDetachArrayBuffer", js_detach_array_buffer, 1, 0 },
    { "__tilefinchIsProxy", js_is_proxy, 1, 0 },
    { "__tilefinchCryptoDigest", js_crypto_digest, 3, 0 },
    { "__tilefinchCryptoKey", js_crypto_key, 1, JS_RT_NATIVE_TRANSIENT },
    { "__tilefinchCryptoRun", js_crypto_run, 6, JS_RT_NATIVE_TRANSIENT },
    { "__tilefinchVerifyResourceIntegrity",
      js_resource_integrity_verify, 2, 0 },
    { "__tilefinchBase64EncodeBytes", js_base64_encode_bytes, 1, 0 },
    { "__tilefinchBase64EncodeLatin1", js_base64_encode_latin1, 1, 0 },
    { "__tilefinchBase64DecodeString", js_base64_decode_string, 1, 0 },
    { "__tilefinchPerformanceNow", js_performance_now, 1, 0 },
    { "__tilefinchPerformanceSample", js_performance_sample, 1, 0 },
    { "__tilefinchSchedulerNow", js_scheduler_now, 0, 0 },
    { "__tilefinchCallbackCheckpoint", js_callback_checkpoint, 0, 0 },
    { "__tilefinchQueueCheckpointContinuation",
      js_queue_checkpoint_continuation, 1, JS_RT_NATIVE_TRANSIENT },
    { "__tilefinchEnqueueMicrotask",
      js_enqueue_microtask, 1, JS_RT_NATIVE_TRANSIENT },
    { "__tilefinchDateNow", js_date_now, 1, 0 },
    { "__tilefinchPostMessage", js_post_message, 3, JS_RT_NATIVE_TRANSIENT },
    { "__tilefinchPostKeyMessage", js_post_key_message, 6,
      JS_RT_NATIVE_TRANSIENT },
    { "__tilefinchRequestNavigation", js_request_navigation, 2, 0 },
    { "__tilefinchNoteNewWindow", js_note_new_window, 1, JS_RT_NATIVE_TRANSIENT },
    { "__tilefinchUserActivationState",
      js_user_activation_state, 0, JS_RT_NATIVE_TRANSIENT },
    { "__tilefinchRequestMedia", js_request_media, 4, 0 },
#ifdef TILEFINCH_LOCAL_PAYLOADS
    { "__tilefinchLocalFile", js_local_file, 1, 0 },
#endif
    { "__tilefinchRequestScroll", js_request_scroll, 1, 0 },
    { "__tilefinchGeometry", js_element_geometry, 1, 0 },
    { "__tilefinchSetElementScroll", js_set_element_scroll, 3, 0 },
    { "__tilefinchBindFrameRealm", js_bind_frame_realm, 3, 0 },
    { "__tilefinchFrameScope", js_frame_scope, 1, 0 },
    { "__tilefinchParserWrite",
      js_dom_parser_write, 1, JS_RT_NATIVE_TRANSIENT },
};

typedef struct {
    const char *property;
    const char *function_name;
    JSCFunction *function;
    uint8_t arguments;
} RuntimeNamedMethod;

/* Element and document query methods the bootstrap moves onto their
   prototypes; they keep their Web name, unlike the bridge natives. */
static const RuntimeNamedMethod runtime_named_methods[] = {
    { "__tilefinchDocumentQuerySelector",
      "querySelector", js_dom_query_selector_method, 1 },
    { "__tilefinchDocumentQuerySelectorAll",
      "querySelectorAll", js_dom_query_selector_all_method, 1 },
    { "__tilefinchDocumentGetElementById",
      "getElementById", js_dom_get_element_by_id_method, 1 },
    { "__tilefinchElementQuerySelector",
      "querySelector", js_dom_query_selector_method, 1 },
    { "__tilefinchElementQuerySelectorAll",
      "querySelectorAll", js_dom_query_selector_all_method, 1 },
    { "__tilefinchDocumentFragmentQuerySelector",
      "querySelector", js_dom_query_selector_method, 1 },
    { "__tilefinchDocumentFragmentQuerySelectorAll",
      "querySelectorAll", js_dom_query_selector_all_method, 1 },
};

static bool runtime_install_named_methods(JSContext *context, JSValue global)
{
    for (size_t i = 0; i < sizeof(runtime_named_methods)
                                / sizeof(runtime_named_methods[0]); i++) {
        const RuntimeNamedMethod *method = &runtime_named_methods[i];
        if (!install_named_function(context, global, method->property,
                                    method->function_name, method->function,
                                    method->arguments))
            return false;
    }
    return true;
}

#if !defined(__PSP__) || defined(TILEFINCH_PSP_VALIDATION_LOG)
static JSValue js_unresolved_promise_operations(JSContext *context,
                                                JSValueConst this_value,
                                                int argc, JSValueConst *argv);
static const JsRtNative runtime_validation_natives[] = {
#if defined(__PSP__) && defined(TILEFINCH_PSP_VALIDATION_LOG)
    { "__tilefinchValidationThreadCpuUs", js_validation_thread_cpu_us, 0, 0 },
    { "__tilefinchValidationPhase", js_validation_phase, 4, 0 },
    { "__tilefinchValidationRenderHistory",
      js_validation_render_history, 1, 0 },
#endif
    { "__tilefinchValidationHashBytes", js_validation_hash_bytes, 3, 0 },
    { "__tilefinchReleaseNodeWrapper", js_dom_release_node_wrapper, 2, 0 },
    { "__tilefinchRefuseFrameSetups", js_refuse_frame_setups, 1, 0 },
    { "__tilefinchUnresolvedPromiseOperations",
      js_unresolved_promise_operations, 0, 0 },
};
#endif

/* What the deterministic replay derivation fixed for one realm before
   anything was allocated (runtime_create_derive_replay). */
typedef struct {
    bool deterministic;
    uint64_t seed;
    uint64_t clock_origin_ms;
} RuntimeReplayDerivation;

/* Startup phase stamps for the TILEFINCH_TRACE_JS_STARTUP summary. */
typedef struct {
    uint64_t started_ns;
    uint64_t runtime_ready_ns;
    uint64_t context_ready_ns;
    uint64_t native_ready_ns;
    uint64_t bootstrap_total_us;
    uint64_t bootstrap_compile_us;
} RuntimeStartupClock;

/* Rejects options no realm can be created from; clears `result` once the
   arguments can be trusted with it. */
static bool runtime_create_check_options(
    const PocDocument *document, const Budget *budget,
    const ScriptRuntimeOptions *options, ScriptResult *result)
{
    if (options == NULL
        || (options->document_scope != SCRIPT_DOCUMENT_SCOPE_TOP_LEVEL
            && options->document_scope
                   != SCRIPT_DOCUMENT_SCOPE_CHILD_FRAME)) {
        return false;
    }
    const ViewportContext *viewport = &options->viewport;
    if (document == NULL || budget == NULL || result == NULL
        || viewport->css_width <= 0 || viewport->css_height <= 0
        || viewport->device_width <= 0 || viewport->device_height <= 0)
        return false;
    memset(result, 0, sizeof(*result));
    if (!canvas_2d_limits_valid(options->canvas_2d)) {
        snprintf(result->error, sizeof(result->error),
                 "invalid Canvas 2D limits");
        return false;
    }
#if !defined(TILEFINCH_QUICKJS_DYNAMIC_CODE_POLICY)
    if (options->dynamic_code_disabled) {
        snprintf(result->error, sizeof(result->error), "%s",
                 "QuickJS build cannot enforce CSP dynamic-code policy");
        return false;
    }
#endif
    return true;
}

static bool runtime_create_derive_replay(const char *document_url,
                                         ScriptResult *result,
                                         RuntimeReplayDerivation *replay)
{
    /* Freeze and validate every input to the replay derivation before any
       realm allocation or entropy state is created.  In particular, do not
       let the bounded host buffer silently turn two distinct overlong URLs
       into the same replay identity. */
    const uint64_t replay_seed = deterministic_replay.seed;
    uint64_t replay_clock_origin_ms = 0;
    replay->deterministic = deterministic_replay.enabled;
    replay->seed = replay_seed;
    replay->clock_origin_ms = 0;
    if (replay->deterministic) {
        size_t document_url_length = 0;
        if (!replay_document_url_exact(document_url, &document_url_length)
            || document_url_length
                   >= sizeof(((ScriptRuntime *) 0)->document_url)) {
            snprintf(result->error, sizeof(result->error), "%s",
                     "deterministic replay requires an exact canonical "
                     "HTTP(S) document URL");
            return false;
        }
        const uint64_t maximum_date_ms = UINT64_C(8640000000000000);
        if (fetch_trace_clock_origin_ms(&replay_clock_origin_ms)) {
            if (replay_clock_origin_ms > maximum_date_ms) {
                snprintf(result->error, sizeof(result->error), "%s",
                         "deterministic replay clock origin exceeds the "
                         "ECMAScript Date range");
                return false;
            }
        } else {
            /* Keep a useful contemporary epoch while making every seed safe
               without unsigned addition wrap.  The bounded seed component is
               part of the fallback policy, not an entropy-stream input. */
            replay_clock_origin_ms = UINT64_C(1700000000000)
                + replay_seed % UINT64_C(31557600000);
        }
        replay->clock_origin_ms = replay_clock_origin_ms;
    }
    return true;
}

/* The one unwind for a creation that fails before
   runtime_create_bind_bridge(): frees the QuickJS context, runtime and
   allocator pool that exist, then the host. From the bridge binding on,
   script_runtime_destroy() owns the host instead. */
static ScriptRuntime *runtime_create_abandon(ScriptRuntime *host)
{
    /* No script has run, so the profile holds no atoms to free. */
    budget_free(host->budget, host->profile);
    if (host->context != NULL) JS_FreeContext(host->context);
    if (host->runtime != NULL) JS_FreeRuntime(host->runtime);
    if (host->quickjs_pool != NULL)
        (void) budget_quickjs_pool_destroy(host->quickjs_pool);
    budget_free(host->budget, host);
    return NULL;
}

/* Allocates the host and sets every field creation reads before the
   engine exists: undefined callbacks, the realm's options and clamped
   script quotas, and its document and top-level URLs. */
static ScriptRuntime *runtime_create_host(
    PocDocument *document, Budget *budget, unsigned timeout_ms,
    const char *document_url, const ScriptRuntimeOptions *options,
    ScriptResult *result)
{
    ScriptRuntime *host = budget_calloc(budget, 1, sizeof(*host));
    if (host == NULL) {
        snprintf(result->error, sizeof(result->error),
                 "could not allocate script runtime host");
        return NULL;
    }
    host->budget = budget;
    host->host_network_queue_stats = JS_UNDEFINED;
    host->host_indexed_db_stats = JS_UNDEFINED;
    host->motion_style_flushed = JS_UNDEFINED;
    host->media_update = JS_UNDEFINED;
    host->document_all_cache = JS_UNDEFINED;
    host->window_name = JS_UNDEFINED;
    host->window_status = JS_UNDEFINED;
    for (size_t i = 0; i < sizeof(host->reflect_hooks)
                               / sizeof(host->reflect_hooks[0]); i++)
        host->reflect_hooks[i] = JS_UNDEFINED;
    host->opfs_storage_manager = JS_UNDEFINED;
    host->streams_writable_stream = JS_UNDEFINED;
    host->game_audio_host_suspend = JS_UNDEFINED;
    host->game_audio_host_complete = JS_UNDEFINED;
    host->media_capture_host_event = JS_UNDEFINED;
    host->media_capture_stream_track = JS_UNDEFINED;
    host->media_capture_permission_epoch =
        tilefinch_media_capture_permission_epoch();
#ifdef TILEFINCH_GAME_AUDIO_REFERENCE
    host->game_audio_internal_slots = options->game_audio_internal_slots;
#else
    host->game_audio_internal_slots = true;
#endif
    host->function_to_string = JS_UNDEFINED;
    host->host_global = JS_UNDEFINED;
    host->host_visual_viewport = JS_UNDEFINED;
    host->host_window_dispatch = JS_UNDEFINED;
    host->host_viewport_dispatch = JS_UNDEFINED;
    host->host_event_constructor = JS_UNDEFINED;
    host->host_trusted_event = JS_UNDEFINED;
    host->dom_share = JS_UNDEFINED;
    host->viewport_resize_dispatch = JS_UNDEFINED;
#ifdef JS_RT_XHR_DIAGNOSTICS
    host->private_outcome_classifier = JS_UNDEFINED;
    host->xhr_diagnostics_install = JS_UNDEFINED;
#endif
    for (size_t callback = 0; callback < SCRIPT_HOST_CALLBACK_COUNT;
         callback++) {
        host->host_callbacks[callback] = JS_UNDEFINED;
    }
    host->bridge.current_script = JS_NULL;
    host->page_visibility_desired = true;
    host->document = document;
    if (document != NULL) document->script_realm_bound = true;
    host->document_scope = options->document_scope;
    host->timeout_ms = timeout_ms;
    host->session = options->session;
    host->watchdog.result = &host->result;
    host->bridge.execution_policy = options->execution_policy;
    host->bridge.dynamic_code_allowed = !options->dynamic_code_disabled;
    host->bridge.allow_test_network_primitive_overrides =
        options->allow_test_network_primitive_overrides;
    host->interface_snapshot = !options->interface_snapshot_disabled
        && runtime_interface_snapshot_switch();
#ifdef JS_RT_TEST_INSTRUMENTS
    host->test_probes = !options->omit_test_probes;
#endif
#ifdef JS_RT_BOOTSTRAP_SHIPPING_TWIN
    /* The shipping copy has no probes to publish. */
    host->shipping_bootstrap = options->shipping_bootstrap_copy;
    if (host->shipping_bootstrap) host->test_probes = false;
#endif
    host->bridge.stylesheet = options->stylesheet;
    host->bridge.maximum_scripts = options->maximum_scripts == 0
        ? SCRIPT_DEFAULT_MAXIMUM_SCRIPTS : options->maximum_scripts;
    if (host->bridge.maximum_scripts > SCRIPT_REALM_MAXIMUM_SCRIPTS) {
        host->bridge.maximum_scripts = SCRIPT_REALM_MAXIMUM_SCRIPTS;
    }
    host->bridge.maximum_script_bytes =
        options->maximum_script_bytes == 0
            ? SCRIPT_DYNAMIC_DEFAULT_TOTAL_BYTES
            : options->maximum_script_bytes;
    if (host->bridge.maximum_script_bytes
        > SCRIPT_REALM_MAXIMUM_TOTAL_BYTES) {
        host->bridge.maximum_script_bytes =
            SCRIPT_REALM_MAXIMUM_TOTAL_BYTES;
    }
    host->bridge.maximum_script_file_bytes =
        options->maximum_script_file_bytes == 0
            ? SCRIPT_DYNAMIC_DEFAULT_FILE_BYTES
            : options->maximum_script_file_bytes;
    if (host->bridge.maximum_script_file_bytes
        > SCRIPT_REALM_MAXIMUM_FILE_BYTES) {
        host->bridge.maximum_script_file_bytes =
            SCRIPT_REALM_MAXIMUM_FILE_BYTES;
    }
    if (host->bridge.maximum_script_file_bytes
        > host->bridge.maximum_script_bytes) {
        host->bridge.maximum_script_file_bytes =
            host->bridge.maximum_script_bytes;
    }
    if (host->bridge.execution_policy.slow_compile_threshold_us == 0) {
        host->bridge.execution_policy.slow_compile_threshold_us =
            SCRIPT_DEFAULT_SLOW_DEPENDENCY_US;
    }
    if (host->bridge.execution_policy.slow_callback_threshold_us == 0) {
        host->bridge.execution_policy.slow_callback_threshold_us =
            SCRIPT_DEFAULT_SLOW_DEPENDENCY_US;
    }
    host->result.host_compile_source_limit_bytes =
        host->bridge.execution_policy.maximum_host_compile_source_bytes;
    snprintf(host->document_url, sizeof(host->document_url), "%s",
             document_url == NULL ? "" : document_url);
    const char *top_level_url = options->top_level_url == NULL
        ? document_url : options->top_level_url;
    if (top_level_url == NULL
        || strlen(top_level_url) >= sizeof(host->top_level_url)) {
        snprintf(result->error, sizeof(result->error),
                 "invalid top-level document URL");
        return runtime_create_abandon(host);
    }
    snprintf(host->top_level_url, sizeof(host->top_level_url), "%s",
             top_level_url);
    return host;
}

/* The QuickJS allocator pool, runtime (memory and stack limits, watchdog,
   hooks) and context, and the WebAssembly bindings. On failure the caller
   abandons the host (runtime_create_abandon). */
static bool runtime_create_engine(ScriptRuntime *host, Budget *budget,
                                  size_t js_memory_limit,
                                  ScriptResult *result,
                                  RuntimeStartupClock *clock)
{
    host->quickjs_pool = budget_quickjs_pool_create(budget);

    if (host->quickjs_pool == NULL) {
        snprintf(result->error, sizeof(result->error),
                 "could not create QuickJS allocator pool");
        return false;
    }
    host->runtime = JS_NewRuntime2(budget_quickjs_pool_allocator(),
                                  host->quickjs_pool);
    if (host->runtime == NULL) {
        snprintf(result->error, sizeof(result->error),
                 "could not create QuickJS runtime");
        return false;
    }
    /* First, before anything else interns an atom: the embedded bytecode
       names these atoms by index. Without them it cannot be restored
       (bootstrap source fallback, or a failed realm on the PSP). */
    {
        const unsigned char *atoms = browser_bootstrap_atom_table;
        size_t atoms_length = browser_bootstrap_atom_table_length;
#ifdef JS_RT_BOOTSTRAP_SHIPPING_TWIN
        if (host->shipping_bootstrap)
            atoms = js_rt_bootstrap_shipping_twin_atoms(&atoms_length);
#endif
        (void) JS_PinAtomTable(host->runtime, atoms, atoms_length);
    }
    clock->runtime_ready_ns = js_rt_monotonic_time_ns();
    {
        const char *window_env = getenv("TILEFINCH_JS_BOOT_WINDOW_KB");
        long window_kb = window_env == NULL ? 0 : atol(window_env);
        host->base_memory_limit = js_memory_limit;
        if (window_kb > 0
            && js_memory_limit <= SIZE_MAX - (size_t) window_kb * 1024u) {
            host->boot_window_bytes = (size_t) window_kb * 1024u;
            host->boot_window_active = true;
            js_memory_limit += host->boot_window_bytes;
        }
    }
    JS_SetMemoryLimit(host->runtime, js_memory_limit);
    /* Modern transformed bundles can have finite, standards-shaped call paths
       above 2 MiB in an unoptimized host build.  Use one host bound in Debug
       and Release so replay behaviour does not depend on compiler frame
       packing.  This QuickJS limit is a C-stack guard, not an up-front heap
       reservation; TILEFINCH_JS_STACK_KB remains an escape hatch for constrained
       or diagnostic builds. */
    size_t stack_limit = 4u * 1024u * 1024u;
#if defined(__PSP__)
    /* The PSP has no guard pages: overrunning the physical thread stack
       silently tramples whatever the heap placed below it (observed as a
       corrupt JSString after OOM-exception recursion).  The script EBOOT
       provides a 2560KB stack; a 1536KB guard leaves a full megabyte for
       the engine frames between the guard check and the physical edge. */
    stack_limit = 1536u * 1024u;
#endif
#if defined(__has_feature)
#if __has_feature(address_sanitizer)
    stack_limit = 4u * 1024u * 1024u;
#endif
#elif defined(__SANITIZE_ADDRESS__)
    stack_limit = 4u * 1024u * 1024u;
#endif
    const char *stack_kib_value = tilefinch_lab_getenv("TILEFINCH_JS_STACK_KB");
    if (stack_kib_value != NULL && stack_kib_value[0] != '\0') {
        char *end = NULL;
        unsigned long stack_kib = strtoul(stack_kib_value, &end, 10);
        if (end != stack_kib_value && *end == '\0'
            && stack_kib >= 64 && stack_kib <= 8192) {
            stack_limit = (size_t) stack_kib * 1024u;
        }
    }
    JS_SetMaxStackSize(host->runtime, stack_limit);
    js_rt_runtime_arm_watchdog(host);
    JS_SetInterruptHandler(host->runtime, interrupt_handler, &host->watchdog);
    if (script_profile_enabled()) {
        /* Diagnostic only: a refused allocation leaves profiling off. */
        host->profile = budget_calloc(budget, 1, sizeof(*host->profile));
    }
    JS_SetGCHook(host->runtime, script_runtime_gc_hook, host);
    JS_SetGCPacingHook(host->runtime, js_rt_gc_pacing, host);
    /* The bootstrap's graph is all reachable and makes no cycles, so a
       collection while it runs frees nothing, yet QuickJS's 256 KiB first
       threshold and 1.5x re-arm collect it about five times. Until the
       bootstrap is done (script_runtime_create_internal re-arms then),
       collect only for an object that would not otherwise fit. */
    JS_SetGCThreshold(host->runtime, js_memory_limit);
    JS_SetLazyCompileHook(host->runtime, script_runtime_lazy_compile_hook,
                          host);
    /* The page runtime's thread owns the script split (script_split.h).
       TILEFINCH_SCRIPT_SPLIT=0 leaves it off and =1 keeps the timed kinds
       without the poll sample, to measure its own cost in one binary. */
    {
        const char *split_mode = tilefinch_lab_getenv("TILEFINCH_SCRIPT_SPLIT");
        bool split_off = split_mode != NULL && strcmp(split_mode, "0") == 0;
        script_split_set_sampling(split_mode == NULL
                                  || strcmp(split_mode, "1") != 0);
        if (!split_off) script_split_set_enabled(true);
    }
    host->promise_rejection_state.result = &host->result;
    JS_SetHostPromiseRejectionTracker(host->runtime,
                                      promise_rejection_tracker,
                                      &host->promise_rejection_state);

    host->context = JS_NewContext(host->runtime);
#if !defined(TILEFINCH_NO_TRACE) || defined(TILEFINCH_PSP_VALIDATION_LOG)
    if (host->context != NULL
        && getenv("TILEFINCH_JS_TRAP_ALLOC_SIZE") != NULL) {
        budget_quickjs_pool_set_stack_dump_hook(
            js_rt_dump_interpreter_stack, host);
    }
#endif
    if (host->context == NULL) {
        snprintf(result->error, sizeof(result->error), "could not create QuickJS context");
        return false;
    }
    /* Before any bootstrap code exists in the realm: its closures bind
       the globals they name apart from page closures. */
    if (host->interface_snapshot) JS_PlanInterfaceSnapshot(host->context);
    if (!js_wasm_runtime_init(host->runtime)
        || !js_wasm_guard_buffer_transfer(host->context)) {
        snprintf(result->error, sizeof(result->error),
                 "could not initialize WebAssembly bindings");
        return false;
    }
    clock->context_ready_ns = js_rt_monotonic_time_ns();
    return true;
}

/* Binds the bridge to the document, page Budget, session and options;
   allocates the DOM handle table; fixes the realm's clocks (performance
   origin, replay) and entropy, and makes the bridge the context opaque.
   Called once the engine exists: on failure the caller destroys the host
   with script_runtime_destroy(). */
static bool runtime_create_bind_bridge(
    ScriptRuntime *host, PocDocument *document, Budget *budget,
    unsigned timeout_ms, const ScriptRuntimeOptions *options,
    const RuntimeReplayDerivation *replay, ScriptResult *result,
    uint64_t *time_origin_ms)
{
    const bool deterministic = replay->deterministic;
    const uint64_t replay_seed = replay->seed;
    const uint64_t replay_clock_origin_ms = replay->clock_origin_ms;
    host->bridge.canvas_2d =
        canvas_2d_limits_default_requested(options->canvas_2d)
        ? canvas_2d_default_limits() : options->canvas_2d;
#ifdef TILEFINCH_MULTITOUCH
    host->multitouch = options->multitouch;
#endif
#ifdef TILEFINCH_WINDOW_ACTIONS
    host->offer_new_windows = options->offer_new_windows;
#endif
    host->maximum_detached_image_bytes =
        options->maximum_detached_image_bytes <= SCRIPT_DETACHED_IMAGE_BYTES_MAX
        ? options->maximum_detached_image_bytes : SCRIPT_DETACHED_IMAGE_BYTES_MAX;
    host->bridge.document = document;
    host->bridge.budget = budget;
    host->bridge.result = &host->result;
    host->bridge.relayout_dirty = &host->relayout_dirty;
    host->bridge.session = options->session;
    if (options->session != NULL)
        host->bridge.session_storage_scope = options->session->session_storage_scope;
    host->bridge.expect_navigation_layout = options->expect_navigation_layout;
    host->bridge.fonts = options->fonts;
    script_runtime_set_canvas_author_font_policy(host,
        options->canvas_author_fonts_allowed, options->canvas_author_fonts_opaque);
    host->bridge.document_url = host->document_url;
    host->bridge.top_level_url = host->top_level_url;
    host->bridge.document_base_dirty = true;
    host->bridge.document_url_revision = 1u;
    /* Acquire a borrowed page domain only after the last manual early-failure
       cleanup path. From here onward script_runtime_destroy() owns it.
       Standalone runtimes defer their private domain until network is used. */
    if (options->fetch_scheduler_domain != NULL) {
        host->bridge.fetch_scheduler_domain =
            fetch_scheduler_domain_retain(
                options->fetch_scheduler_domain);
    }
    if (options->fetch_scheduler_domain != NULL
        && host->bridge.fetch_scheduler_domain == NULL) {
        snprintf(result->error, sizeof(result->error),
                 "could not acquire script fetch scheduler domain");
        return false;
    }
    if (!js_rt_bridge_node_table_init(
            &host->bridge,
            host->bridge.execution_policy.dom_handle_slot_capacity,
            options->document_scope == SCRIPT_DOCUMENT_SCOPE_CHILD_FRAME
                ? SCRIPT_DOM_HANDLE_SLOT_INITIAL_CHILD_FRAME
                : SCRIPT_DOM_HANDLE_SLOT_INITIAL_TOP_LEVEL)) {
        snprintf(result->error, sizeof(result->error),
                 "could not allocate the DOM node handle table");
        return false;
    }
    host->result.dom_handle_slot_capacity = host->bridge.node_capacity;
    snprintf(host->bridge.referrer_policy,
             sizeof(host->bridge.referrer_policy), "%s",
             options->referrer_policy == NULL
               ? "" : options->referrer_policy);
    host->window_name_slot = options->window_name;
    host->bridge.fetch_timeout_ms = timeout_ms;
    host->bridge.viewport_width = options->viewport.css_width;
    host->bridge.viewport_height = options->viewport.css_height;
    host->bridge.host = host;
    if (!js_webgl_realm_epoch_advance(&host->bridge)) {
        snprintf(result->error, sizeof(result->error),
                 "could not assign WebGL realm identity");
        return false;
    }
    uint64_t performance_created_ns = js_rt_monotonic_time_ns();
    host->bridge.performance_origin_ns = performance_created_ns;
    uint64_t performance_time_origin_ms = deterministic
        ? replay_clock_origin_ms : wall_time_ms();
    if (!deterministic && options->navigation_started_us != 0
        && options->navigation_started_us <= performance_created_ns / 1000u) {
        uint64_t elapsed_us = performance_created_ns / 1000u
            - options->navigation_started_us;
        /* Reject nonsensical or stale embedding anchors rather than exposing
           a clock whose epoch and monotonic halves no longer correspond. */
        if (elapsed_us <= UINT64_C(3600000000)) {
            host->bridge.performance_origin_ns =
                options->navigation_started_us * UINT64_C(1000);
            uint64_t elapsed_ms = elapsed_us / UINT64_C(1000);
            performance_time_origin_ms = performance_time_origin_ms >= elapsed_ms
                ? performance_time_origin_ms - elapsed_ms : 0;
        }
    }
#ifdef TILEFINCH_TEST_FAULTS
    unsigned performance_origin_backdate_ms =
        tilefinch_test_faults()
            ->runtime_performance_origin_backdate_ms;
    tilefinch_test_faults()->runtime_performance_origin_backdate_ms = 0;
    uint64_t performance_origin_backdate_ns =
        (uint64_t) performance_origin_backdate_ms * UINT64_C(1000000);
    if (!deterministic && performance_origin_backdate_ms != 0
        && host->bridge.performance_origin_ns
               >= performance_origin_backdate_ns
        && performance_time_origin_ms >= performance_origin_backdate_ms) {
        host->bridge.performance_origin_ns -= performance_origin_backdate_ns;
        performance_time_origin_ms -= performance_origin_backdate_ms;
    }
#endif
    host->bridge.deterministic_entropy = deterministic;
    host->bridge.deterministic_clock = deterministic;
    host->bridge.fixed_wall_clock = deterministic && fetch_trace_fixed_wall_clock();
    host->bridge.wall_clock_timers =
        !deterministic && timer_clock == SCRIPT_TIMERS_WALL;
    host->bridge.scripted_frames = !deterministic && timer_clock == SCRIPT_TIMERS_SCRIPTED;
    host->bridge.replay_seed = replay_seed;
    host->bridge.clock_origin_ms = replay_clock_origin_ms;
    host->bridge.entropy_state = host->bridge.deterministic_entropy
        ? script_runtime_deterministic_entropy_state_v1(
              replay_seed, host->document_url,
              options->document_scope)
        : 0;
    JS_SetContextOpaque(host->context, &host->bridge);
#if defined(TILEFINCH_QUICKJS_DYNAMIC_CODE_POLICY)
    JS_SetHostGetCodeForEval(
        host->context, js_runtime_host_get_code_for_eval, NULL);
#endif
    *time_origin_ms = performance_time_origin_ms;
    return true;
}

/* The realm's globals before any bootstrap runs: the native tables, the
   host facts the bootstrap reads (__tilefinch* values), the deterministic
   Math.random, and `document` with its title and currentScript. The
   document object is consumed when it becomes the global. */
static bool runtime_install_globals(ScriptRuntime *host, JSValue global,
                                    JSValue *js_document_slot,
                                    const ScriptRuntimeOptions *options,
                                    uint64_t performance_time_origin_ms)
{
    PocDocument *document = host->document;
    JSValue js_document = *js_document_slot;
    const int css_viewport_width = options->viewport.css_width;
    const int css_viewport_height = options->viewport.css_height;
    const int device_width = options->viewport.device_width;
    const int device_height = options->viewport.device_height;
    bool setup_ok = true;
    if (setup_ok)
        setup_ok = JS_RT_INSTALL_NATIVES(
            host->context, global, runtime_entry_natives);
    if (setup_ok) {
        setup_ok = JS_DefinePropertyValueStr(
            host->context, global,
            "__tilefinchCspAllowsInlineEventHandlers",
            JS_NewBool(
                host->context,
                tilefinch_csp_allows_script_attribute(
                    &document->content_security_policy)),
            0) >= 0;
    }
    if (setup_ok && host->bridge.deterministic_entropy) {
        JSValue math = JS_GetPropertyStr(host->context, global, "Math");
        JSValue random = JS_NewCFunction(host->context,
                                         js_replay_math_random,
                                         "random", 0);
        if (JS_IsException(math) || JS_IsException(random)) {
            setup_ok = false;
            if (!JS_IsException(random))
                JS_FreeValue(host->context, random);
        } else {
            /* JS_SetPropertyStr consumes random on success or failure. */
            setup_ok = JS_SetPropertyStr(host->context, math,
                                         "random", random) >= 0;
        }
        JS_FreeValue(host->context, math);
    }
    if (setup_ok) {
        setup_ok = JS_SetPropertyStr(
            host->context, global, "__tilefinchLocationHref",
            JS_NewString(host->context, host->document_url)) >= 0;
    }
    if (setup_ok) {
        const char *document_referrer = options->document_referrer == NULL
            ? "" : options->document_referrer;
        if (strlen(document_referrer) >= TILEFINCH_URL_SERIALIZED_LIMIT) {
            setup_ok = false;
        } else {
            setup_ok = JS_SetPropertyStr(
                host->context, global, "__tilefinchDocumentReferrer",
                JS_NewString(host->context, document_referrer)) >= 0;
        }
    }
    if (setup_ok) {
        setup_ok = JS_SetPropertyStr(
            host->context, global, "__tilefinchPerformanceTimeOrigin",
            JS_NewFloat64(
                host->context, (double) performance_time_origin_ms)) >= 0;
    }
    if (setup_ok) {
        /* The realm reports its top-level document's identity, the same one
           fetch_prepare_page_request() puts on that document's requests.
           Worker navigators mirror this value. */
        const char *site_user_agent =
            site_identity_user_agent_override(host->top_level_url);
        setup_ok = JS_SetPropertyStr(
            host->context, global, "__tilefinchBrowserUserAgent",
            JS_NewString(host->context, site_user_agent != NULL
                ? site_user_agent : TILEFINCH_BROWSER_USER_AGENT)) >= 0;
    }
    if (setup_ok) {
        setup_ok = JS_SetPropertyStr(
            host->context, global, "__tilefinchBrowserBrand",
            JS_NewString(host->context, TILEFINCH_BROWSER_BRAND)) >= 0
            && JS_SetPropertyStr(
                host->context, global, "__tilefinchBrowserBrandVersion",
                JS_NewString(host->context,
                             TILEFINCH_BROWSER_BRAND_VERSION)) >= 0
            && JS_SetPropertyStr(
                host->context, global, "__tilefinchBrowserFullVersion",
                JS_NewString(host->context,
                             TILEFINCH_BROWSER_FULL_VERSION)) >= 0;
    }
#if TILEFINCH_PLATFORM_IS_LIBRARY
    if (setup_ok) {
        JSValue profile = JS_NewObjectProto(host->context, JS_NULL);
        setup_ok = !JS_IsException(profile)
            && JS_SetPropertyStr(host->context, profile, "platform",
                JS_NewString(host->context, TILEFINCH_PLATFORM_JS_NAME)) >= 0
            && JS_SetPropertyStr(host->context, profile, "uaPlatform",
                JS_NewString(host->context, TILEFINCH_PLATFORM_NAME)) >= 0
            && JS_SetPropertyStr(host->context, profile, "arch",
                JS_NewString(host->context, TILEFINCH_PLATFORM_ARCH)) >= 0
            && JS_SetPropertyStr(host->context, profile, "bits",
                JS_NewString(host->context, TILEFINCH_PLATFORM_BITNESS)) >= 0
            && JS_SetPropertyStr(host->context, profile, "formFactor",
                JS_NewString(host->context, TILEFINCH_PLATFORM_FORM_FACTOR)) >= 0
            && JS_SetPropertyStr(host->context, profile, "model",
                JS_NewString(host->context, TILEFINCH_PLATFORM_MODEL)) >= 0
            && JS_SetPropertyStr(host->context, profile, "ver",
                JS_NewString(host->context, TILEFINCH_PLATFORM_VERSION)) >= 0
            && JS_SetPropertyStr(host->context, profile, "mobile",
                JS_NewBool(host->context, TILEFINCH_PLATFORM_MOBILE_JS)) >= 0
            && JS_SetPropertyStr(host->context, profile, "cores",
                JS_NewInt32(host->context, 4)) >= 0
            && JS_SetPropertyStr(host->context, profile, "mem",
                JS_NewFloat64(host->context, 4.0)) >= 0
            && JS_SetPropertyStr(host->context, profile, "connectionType",
                JS_NewString(host->context, "unknown")) >= 0
            && JS_SetPropertyStr(host->context, profile, "downlinkMax",
                JS_NewFloat64(host->context, INFINITY)) >= 0
            && JS_SetPropertyStr(host->context, profile, "effectiveType",
                JS_NewString(host->context, "4g")) >= 0
            && JS_SetPropertyStr(host->context, profile, "rtt",
                JS_NewInt32(host->context, 50)) >= 0
            && JS_SetPropertyStr(host->context, profile, "downlink",
                JS_NewFloat64(host->context, 10.0)) >= 0;
        if (setup_ok) {
            setup_ok = JS_SetPropertyStr(
                host->context, global, "__tilefinchPlatformProfile", profile) >= 0;
        } else {
            JS_FreeValue(host->context, profile);
        }
    }
    int32_t webgl_width = 0, webgl_height = 0;
    size_t webgl_pixels = 0, webgl_surface_bytes = 0;
    js_webgl_drawing_limits(&host->bridge, &webgl_width, &webgl_height,
                            &webgl_pixels, &webgl_surface_bytes);
    if (setup_ok && webgl_pixels > TILEFINCH_WEBGL_PIXEL_LIMIT) {
        int32_t max_w = webgl_width, max_h = webgl_height;
        size_t max_pixels = webgl_pixels;
        JSValue limits = JS_NewArray(host->context);
        setup_ok = !JS_IsException(limits)
            && JS_SetPropertyUint32(host->context, limits, 0,
                JS_NewInt32(host->context, max_w)) >= 0
            && JS_SetPropertyUint32(host->context, limits, 1,
                JS_NewInt32(host->context, max_h)) >= 0
            && JS_SetPropertyUint32(host->context, limits, 2,
                JS_NewFloat64(host->context, (double) max_pixels)) >= 0;
        if (setup_ok) {
            setup_ok = JS_SetPropertyStr(
                host->context, global, "__tilefinchWebGLDrawingLimits", limits) >= 0;
        } else {
            JS_FreeValue(host->context, limits);
        }
    }
#endif
#if TILEFINCH_LAB_ENVIRONMENT
    /* Lab knob; the bootstrap reads an absent flag as false. */
    if (setup_ok
        && tilefinch_lab_getenv("TILEFINCH_DIAGNOSTIC_MOBILE_SAFARI") != NULL) {
        host->diagnostic_mobile_safari = true;
        setup_ok = JS_SetPropertyStr(
            host->context, global, "__tilefinchDiagnosticMobileSafari",
            JS_TRUE) >= 0;
    }
#endif
    if (setup_ok) {
        setup_ok = js_lazy_webpack_install(host, global);
    }
    if (setup_ok) {
        setup_ok = JS_SetPropertyStr(
            host->context, global, "__tilefinchViewportWidth",
            JS_NewInt32(host->context, css_viewport_width)) >= 0
            && JS_SetPropertyStr(
                host->context, global, "__tilefinchViewportHeight",
                JS_NewInt32(host->context, css_viewport_height)) >= 0
            && JS_SetPropertyStr(
                host->context, global, "__tilefinchDeviceWidth",
                JS_NewInt32(host->context, device_width)) >= 0
            && JS_SetPropertyStr(
                host->context, global, "__tilefinchDeviceHeight",
                JS_NewInt32(host->context, device_height)) >= 0
            && JS_SetPropertyStr(
                host->context, global, "__tilefinchViewportScale",
                JS_NewFloat64(host->context,
                              (double) device_width
                              / (double) css_viewport_width)) >= 0;
    }
#ifdef JS_RT_TEST_INSTRUMENTS
    /* Host and validation realms only: the bootstrap then publishes its
       test-only probes. hardening.js deletes this flag; lazy modules get it
       back from runtime_load_lazy_bootstrap(). */
    if (setup_ok && host->test_probes) {
        setup_ok = JS_SetPropertyStr(
            host->context, global, "__tilefinchTestProbes", JS_TRUE) >= 0;
    }
#endif
    if (setup_ok) {
        setup_ok = JS_SetPropertyStr(
            host->context, global,
            "__tilefinchPointerMarkupInitiallyPresent",
            JS_NewBool(
                host->context,
                host->document != NULL
                    && host->document->pointer_event_attributes_present)) >= 0;
    }
    if (setup_ok) {
        /* Each table installs in row order; the module tables sit at
           their historical places, so the global's own-property order
           is unchanged. */
        setup_ok = JS_RT_INSTALL_NATIVES(
                       host->context, global, runtime_natives_first)
                   && JS_RT_INSTALL_NATIVES(
                       host->context, global, runtime_natives_second)
                   && js_fetch_cors_install(host->context, global)
                   && JS_RT_INSTALL_NATIVES(
                       host->context, global, runtime_natives_third)
                   && runtime_install_named_methods(host->context, global);
    }
    if (setup_ok) {
        setup_ok = JS_SetPropertyStr(host->context, js_document, "title",
            JS_NewString(host->context, document->title == NULL ? "" : document->title)) >= 0;
        if (setup_ok) {
            JSAtom current_script_atom = JS_NewAtom(
                host->context, "currentScript");
            JSValue current_script_getter = JS_NewCFunction(
                host->context, js_document_current_script,
                "get currentScript", 0);
            if (current_script_atom == JS_ATOM_NULL
                || JS_IsException(current_script_getter)) {
                if (!JS_IsException(current_script_getter)) {
                    JS_FreeValue(host->context, current_script_getter);
                }
                setup_ok = false;
            } else if (JS_DefinePropertyGetSet(
                           host->context, js_document,
                           current_script_atom, current_script_getter,
                           JS_UNDEFINED,
                           JS_PROP_CONFIGURABLE | JS_PROP_ENUMERABLE) < 0) {
                /* No setter: author code cannot write the native execution
                   scope. Configurable so the bootstrap can move it to
                   Document.prototype, where WebIDL puts it (hardening.js). */
                setup_ok = false;
            }
            JS_FreeAtom(host->context, current_script_atom);
        }
        if (setup_ok) {
            int property_result = JS_SetPropertyStr(host->context, global, "document",
                                                    js_document);
            js_document = JS_UNDEFINED;
            setup_ok = property_result >= 0;
        }
    }

#if !defined(__PSP__) || defined(TILEFINCH_PSP_VALIDATION_LOG)
    if (setup_ok)
        setup_ok = JS_RT_INSTALL_NATIVES(
            host->context, global, runtime_validation_natives);
#endif
    *js_document_slot = js_document;
    return setup_ok;
}

/* One step of the bootstrap sequence: evaluate a bootstrap module,
   install a lazy module's placeholders, or define the host channel. */
typedef enum {
    RUNTIME_BOOTSTRAP_EVALUATE,
    RUNTIME_BOOTSTRAP_LAZY,
    RUNTIME_BOOTSTRAP_HOST_CHANNEL
} RuntimeBootstrapStepKind;

/* When a step runs: always, only when multitouch is active, only in
   deterministic-replay realms, or only for a potentially trustworthy
   non-opaque origin (OPFS). */
typedef enum {
    RUNTIME_BOOTSTRAP_ALWAYS,
    RUNTIME_BOOTSTRAP_IF_TOUCH,
    RUNTIME_BOOTSTRAP_IF_DETERMINISTIC_CLOCK,
    RUNTIME_BOOTSTRAP_IF_SECURE_ORIGIN
} RuntimeBootstrapStepCondition;

typedef struct {
    uint8_t kind;
    uint8_t condition;
    /* Evaluate with the authored source rather than the bytecode when the
       heap is tight (runtime_evaluate_bootstrap_profiled). */
    bool prefer_source_on_tight_heap;
    uint8_t lazy;
    /* NULL in bytecode-only builds, which keep no authored copy; the
       length then comes from the bytecode. */
    const char *source;
    const size_t *source_length;
    const char *source_url;
    const BrowserBootstrapBytecode *bytecode;
} RuntimeBootstrapStep;

#if defined(TILEFINCH_BOOTSTRAP_BYTECODE_ONLY)
#define RUNTIME_BOOTSTRAP_SOURCE(symbol) NULL, NULL
#else
#define RUNTIME_BOOTSTRAP_SOURCE(symbol) (symbol), &(symbol##_length)
#endif
#define RUNTIME_BOOTSTRAP_MODULE(condition, symbol, url, prefer_source)   \
    { RUNTIME_BOOTSTRAP_EVALUATE, (condition), (prefer_source), 0,       \
      RUNTIME_BOOTSTRAP_SOURCE(symbol), (url), &(symbol##_bytecode) }
#define RUNTIME_BOOTSTRAP_LAZY_MODULE(condition, feature)                 \
    { RUNTIME_BOOTSTRAP_LAZY, (condition), false, (feature),             \
      NULL, NULL, NULL, NULL }

/* The order is the realm's: each module may use what the earlier ones
   published, and the global's own-property order follows it. */
static const RuntimeBootstrapStep runtime_bootstrap_sequence[] = {
    RUNTIME_BOOTSTRAP_MODULE(RUNTIME_BOOTSTRAP_ALWAYS,
        browser_bootstrap_cssom, "<browser-cssom>", false),
    RUNTIME_BOOTSTRAP_MODULE(RUNTIME_BOOTSTRAP_IF_DETERMINISTIC_CLOCK,
        browser_deterministic_clock_bootstrap,
        "<browser-deterministic-clock>", false),
    RUNTIME_BOOTSTRAP_MODULE(RUNTIME_BOOTSTRAP_ALWAYS,
        browser_bootstrap, "<browser-bootstrap>", true),
    /* frames.js only defines its installer; platform.js invokes it with
       private helpers, so it must be evaluated in between. */
    RUNTIME_BOOTSTRAP_MODULE(RUNTIME_BOOTSTRAP_ALWAYS,
        browser_bootstrap_frames, "<browser-frames>", false),
#ifdef TILEFINCH_LOCAL_PAYLOADS
    RUNTIME_BOOTSTRAP_MODULE(RUNTIME_BOOTSTRAP_ALWAYS,
        browser_bootstrap_local, "<browser-local-actions>", false),
#endif
#ifdef TILEFINCH_WINDOW_ACTIONS
    RUNTIME_BOOTSTRAP_MODULE(RUNTIME_BOOTSTRAP_ALWAYS,
        browser_bootstrap_window_actions, "<browser-window-actions>", false),
#endif
    RUNTIME_BOOTSTRAP_MODULE(RUNTIME_BOOTSTRAP_ALWAYS,
        browser_bootstrap_platform, "<browser-platform>", false),
    RUNTIME_BOOTSTRAP_LAZY_MODULE(RUNTIME_BOOTSTRAP_ALWAYS,
                                  LAZY_BOOTSTRAP_GPU),
    RUNTIME_BOOTSTRAP_LAZY_MODULE(RUNTIME_BOOTSTRAP_ALWAYS,
                                  LAZY_BOOTSTRAP_CANVAS),
    RUNTIME_BOOTSTRAP_MODULE(RUNTIME_BOOTSTRAP_ALWAYS,
        browser_bootstrap_custom_elements, "<browser-custom-elements>",
        false),
    RUNTIME_BOOTSTRAP_LAZY_MODULE(RUNTIME_BOOTSTRAP_ALWAYS,
                                  LAZY_BOOTSTRAP_STREAMS),
    RUNTIME_BOOTSTRAP_LAZY_MODULE(RUNTIME_BOOTSTRAP_ALWAYS,
                                  LAZY_BOOTSTRAP_GAME_AUDIO),
    RUNTIME_BOOTSTRAP_LAZY_MODULE(RUNTIME_BOOTSTRAP_ALWAYS,
                                  LAZY_BOOTSTRAP_WORKER),
#ifndef TILEFINCH_DISABLE_WASM
    RUNTIME_BOOTSTRAP_LAZY_MODULE(RUNTIME_BOOTSTRAP_ALWAYS,
                                  LAZY_BOOTSTRAP_WASM),
#endif
    RUNTIME_BOOTSTRAP_LAZY_MODULE(RUNTIME_BOOTSTRAP_ALWAYS,
                                  LAZY_BOOTSTRAP_CAPABILITIES),
    RUNTIME_BOOTSTRAP_LAZY_MODULE(RUNTIME_BOOTSTRAP_ALWAYS,
                                  LAZY_BOOTSTRAP_INTL),
    RUNTIME_BOOTSTRAP_LAZY_MODULE(RUNTIME_BOOTSTRAP_ALWAYS,
                                  LAZY_BOOTSTRAP_TRAVERSAL),
    RUNTIME_BOOTSTRAP_LAZY_MODULE(RUNTIME_BOOTSTRAP_ALWAYS,
                                  LAZY_BOOTSTRAP_SERIALIZE),
#ifndef TILEFINCH_DISABLE_WEBGL
    RUNTIME_BOOTSTRAP_LAZY_MODULE(RUNTIME_BOOTSTRAP_ALWAYS,
                                  LAZY_BOOTSTRAP_WEBGL_INTERFACES),
#endif
    RUNTIME_BOOTSTRAP_LAZY_MODULE(RUNTIME_BOOTSTRAP_IF_SECURE_ORIGIN,
                                  LAZY_BOOTSTRAP_OPFS),
#ifndef TILEFINCH_DISABLE_MEDIA_CAPTURE
    RUNTIME_BOOTSTRAP_LAZY_MODULE(RUNTIME_BOOTSTRAP_IF_SECURE_ORIGIN,
                                  LAZY_BOOTSTRAP_MEDIA_CAPTURE),
#endif
    { RUNTIME_BOOTSTRAP_HOST_CHANNEL, RUNTIME_BOOTSTRAP_ALWAYS, false, 0,
      NULL, NULL, NULL, NULL },
    RUNTIME_BOOTSTRAP_MODULE(RUNTIME_BOOTSTRAP_ALWAYS,
        browser_bootstrap_compat, "<browser-compat>", false),
    RUNTIME_BOOTSTRAP_LAZY_MODULE(RUNTIME_BOOTSTRAP_ALWAYS,
                                  LAZY_BOOTSTRAP_FILE_READER),
    RUNTIME_BOOTSTRAP_LAZY_MODULE(RUNTIME_BOOTSTRAP_ALWAYS,
                                  LAZY_BOOTSTRAP_EVENT_SOURCE),
    RUNTIME_BOOTSTRAP_LAZY_MODULE(RUNTIME_BOOTSTRAP_ALWAYS,
                                  LAZY_BOOTSTRAP_WEBSOCKET),
    RUNTIME_BOOTSTRAP_LAZY_MODULE(RUNTIME_BOOTSTRAP_ALWAYS,
                                  LAZY_BOOTSTRAP_RANGE),
    RUNTIME_BOOTSTRAP_MODULE(RUNTIME_BOOTSTRAP_ALWAYS,
        browser_bootstrap_scheduler, "<browser-scheduler>", false),
#ifdef TILEFINCH_MULTITOUCH
    RUNTIME_BOOTSTRAP_MODULE(RUNTIME_BOOTSTRAP_IF_TOUCH,
        browser_bootstrap_touch, "<browser-touch>", false),
#endif
#ifdef TILEFINCH_DRAG_AND_DROP
    RUNTIME_BOOTSTRAP_MODULE(RUNTIME_BOOTSTRAP_ALWAYS,
        browser_bootstrap_drag, "<browser-drag>", false),
#endif
    RUNTIME_BOOTSTRAP_MODULE(RUNTIME_BOOTSTRAP_IF_DETERMINISTIC_CLOCK,
        browser_deterministic_scheduler_clock_bootstrap,
        "<browser-deterministic-scheduler-clock>", false),
    RUNTIME_BOOTSTRAP_LAZY_MODULE(RUNTIME_BOOTSTRAP_ALWAYS,
                                  LAZY_BOOTSTRAP_MOTION),
    RUNTIME_BOOTSTRAP_LAZY_MODULE(RUNTIME_BOOTSTRAP_ALWAYS,
                                  LAZY_BOOTSTRAP_INDEXED_DB),
    RUNTIME_BOOTSTRAP_MODULE(RUNTIME_BOOTSTRAP_IF_DETERMINISTIC_CLOCK,
        browser_deterministic_replay_surface_bootstrap,
        "<browser-deterministic-replay-surface>", false),
    RUNTIME_BOOTSTRAP_MODULE(RUNTIME_BOOTSTRAP_ALWAYS,
        browser_bootstrap_hardening, "<browser-hardening>", false),
};

#undef RUNTIME_BOOTSTRAP_LAZY_MODULE
#undef RUNTIME_BOOTSTRAP_MODULE
#undef RUNTIME_BOOTSTRAP_SOURCE

static bool runtime_bootstrap_step_applies(
    const ScriptRuntime *host, const RuntimeBootstrapStep *step)
{
    switch ((RuntimeBootstrapStepCondition) step->condition) {
#ifdef TILEFINCH_MULTITOUCH
    case RUNTIME_BOOTSTRAP_IF_TOUCH:
        return host->multitouch;
#endif
    case RUNTIME_BOOTSTRAP_IF_DETERMINISTIC_CLOCK:
        return host->bridge.deterministic_clock;
    case RUNTIME_BOOTSTRAP_IF_SECURE_ORIGIN:
        return !host->bridge.opaque_origin
            && host->bridge.document_url != NULL
            && tilefinch_url_potentially_trustworthy(
                   host->bridge.document_url);
    case RUNTIME_BOOTSTRAP_ALWAYS:
    default:
        return true;
    }
}

/* Runs runtime_bootstrap_sequence in order, stopping at the first step
   that fails. */
static bool runtime_evaluate_bootstrap_sequence(
    ScriptRuntime *host, bool trace_startup, RuntimeStartupClock *clock)
{
    for (size_t i = 0; i < sizeof(runtime_bootstrap_sequence)
                               / sizeof(runtime_bootstrap_sequence[0]);
         i++) {
        const RuntimeBootstrapStep *step = &runtime_bootstrap_sequence[i];
        if (!runtime_bootstrap_step_applies(host, step)) continue;
        bool ok;
        switch ((RuntimeBootstrapStepKind) step->kind) {
        case RUNTIME_BOOTSTRAP_LAZY:
            ok = runtime_install_lazy_bootstrap_feature(
                host, (LazyBootstrapFeature) step->lazy);
            break;
        case RUNTIME_BOOTSTRAP_HOST_CHANNEL:
            ok = runtime_define_host_channel(host, true);
            break;
        case RUNTIME_BOOTSTRAP_EVALUATE:
        default:
            ok = runtime_evaluate_bootstrap_profiled(
                host, step->source,
                step->source_length != NULL ? *step->source_length
                                            : step->bytecode->source_length,
                step->source_url, step->bytecode,
                step->prefer_source_on_tight_heap, trace_startup,
                &clock->bootstrap_total_us, &clock->bootstrap_compile_us);
            break;
        }
        if (!ok) return false;
    }
    return true;
}

/* Promise-returning operations ("Interface\0operation"; "window\0name" is
   the global's own): a call with a wrong receiver (undefined included) or
   too few arguments returns a promise rejected with the TypeError the
   engine check would throw (JS_SetPromiseOperation). Reads own data
   properties only, so no lazy trigger and no page getter runs. */
static const char *const runtime_promise_operations[] = {
    "BaseAudioContext\0close",
    "BaseAudioContext\0decodeAudioData",
    "BaseAudioContext\0resume",
    "BaseAudioContext\0suspend",
    "Blob\0arrayBuffer",
    "Blob\0bytes",
    "Blob\0text",
    "CSSStyleSheet\0replace",
    "Clipboard\0readText",
    "Clipboard\0writeText",
    "CustomElementRegistry\0whenDefined",
    "Document\0exitFullscreen",
    "Element\0requestFullscreen",
    "Element\0scrollBy",
    "Element\0scrollTo",
    "Element\0webkitRequestFullscreen",
    "FileSystemDirectoryHandle\0getDirectoryHandle",
    "FileSystemDirectoryHandle\0getFileHandle",
    "FileSystemDirectoryHandle\0removeEntry",
    "FileSystemDirectoryHandle\0resolve",
    "FileSystemFileHandle\0createSyncAccessHandle",
    "FileSystemFileHandle\0createWritable",
    "FileSystemFileHandle\0getFile",
    "FileSystemHandle\0isSameEntry",
    "FileSystemHandle\0queryPermission",
    "FileSystemHandle\0requestPermission",
    "FileSystemWritableFileStream\0seek",
    "FileSystemWritableFileStream\0truncate",
    "FileSystemWritableFileStream\0write",
    "FontFaceSet\0load",
    "GPU\0requestAdapter",
    "HTMLImageElement\0decode",
    "HTMLMediaElement\0play",
    "IDBFactory\0databases",
    "Keyboard\0getLayoutMap",
    "Keyboard\0lock",
    "MediaDevices\0enumerateDevices",
    "MediaDevices\0getUserMedia",
    "MediaStreamTrack\0applyConstraints",
    "Navigator\0getBattery",
    "NavigatorUAData\0getHighEntropyValues",
    "Permissions\0query",
    "ReadableStream\0cancel",
    "ReadableStream\0pipeTo",
    "ReadableStreamDefaultReader\0cancel",
    "ReadableStreamDefaultReader\0read",
    "Request\0arrayBuffer",
    "Request\0blob",
    "Request\0bytes",
    "Request\0formData",
    "Request\0json",
    "Request\0text",
    "Response\0arrayBuffer",
    "Response\0blob",
    "Response\0bytes",
    "Response\0formData",
    "Response\0json",
    "Response\0text",
    "ScreenOrientation\0lock",
    "StorageManager\0estimate",
    "StorageManager\0getDirectory",
    "StorageManager\0persist",
    "StorageManager\0persisted",
    "SubtleCrypto\0decrypt",
    "SubtleCrypto\0deriveBits",
    "SubtleCrypto\0deriveKey",
    "SubtleCrypto\0digest",
    "SubtleCrypto\0encrypt",
    "SubtleCrypto\0exportKey",
    "SubtleCrypto\0generateKey",
    "SubtleCrypto\0importKey",
    "SubtleCrypto\0sign",
    "SubtleCrypto\0unwrapKey",
    "SubtleCrypto\0verify",
    "SubtleCrypto\0wrapKey",
    "WritableStream\0abort",
    "WritableStream\0close",
    "WritableStreamDefaultWriter\0abort",
    "WritableStreamDefaultWriter\0close",
    "WritableStreamDefaultWriter\0write",
    "window\0createImageBitmap",
    "window\0fetch",
};

/* The prototype own data property `operation` of the global's interface
   `interface` names, or JS_UNDEFINED. No accessor runs: a lazy module's
   trigger stays a trigger. */
static JSValue runtime_promise_operation(JSContext *context,
                                         JSValueConst global,
                                         const char *interface)
{
    const char *operation = interface + strlen(interface) + 1u;
    JSValue result = JS_UNDEFINED;
    JSPropertyDescriptor descriptor;
    if (!strcmp(interface, "window")) {
        JSAtom own = JS_NewAtom(context, operation);
        if (own != JS_ATOM_NULL
            && JS_GetOwnProperty(context, &descriptor, global, own) > 0) {
            result = descriptor.value;
            JS_FreeValue(context, descriptor.getter);
            JS_FreeValue(context, descriptor.setter);
        }
        if (own != JS_ATOM_NULL) JS_FreeAtom(context, own);
        return result;
    }
    JSAtom interface_atom = JS_NewAtom(context, interface);
    JSAtom atom = JS_NewAtom(context, operation);
    JSAtom prototype_atom = JS_NewAtom(context, "prototype");
    if (interface_atom != JS_ATOM_NULL && atom != JS_ATOM_NULL
        && prototype_atom != JS_ATOM_NULL
        && JS_GetOwnProperty(context, &descriptor, global,
                             interface_atom) > 0) {
        JSValue prototype = JS_UNDEFINED;
        JSPropertyDescriptor own;
        if (JS_IsObject(descriptor.value)
            && JS_GetOwnProperty(context, &own, descriptor.value,
                                 prototype_atom) > 0) {
            prototype = own.value;
            JS_FreeValue(context, own.getter);
            JS_FreeValue(context, own.setter);
        }
        JS_FreeValue(context, descriptor.value);
        JS_FreeValue(context, descriptor.getter);
        JS_FreeValue(context, descriptor.setter);
        if (JS_IsObject(prototype)
            && JS_GetOwnProperty(context, &descriptor, prototype, atom) > 0) {
            result = descriptor.value;
            JS_FreeValue(context, descriptor.getter);
            JS_FreeValue(context, descriptor.setter);
        }
        JS_FreeValue(context, prototype);
    }
    if (prototype_atom != JS_ATOM_NULL) JS_FreeAtom(context, prototype_atom);
    if (interface_atom != JS_ATOM_NULL) JS_FreeAtom(context, interface_atom);
    if (atom != JS_ATOM_NULL) JS_FreeAtom(context, atom);
    return result;
}

#if !defined(__PSP__) || defined(TILEFINCH_PSP_VALIDATION_LOG)
/* __tilefinchUnresolvedPromiseOperations(), host and validation realms
   only: the runtime_promise_operations entries that name no function, as
   "Interface.operation" strings, so a test can catch a stale entry (one
   that resolves to nothing is skipped silently). */
static JSValue js_unresolved_promise_operations(JSContext *context,
                                                JSValueConst this_value,
                                                int argc, JSValueConst *argv)
{
    (void) this_value;
    (void) argc;
    (void) argv;
    JSValue global = JS_GetGlobalObject(context);
    JSValue unresolved = JS_NewArray(context);
    uint32_t count = 0;
    for (size_t i = 0; !JS_IsException(unresolved)
                       && i < sizeof(runtime_promise_operations)
                              / sizeof(runtime_promise_operations[0]); i++) {
        const char *interface = runtime_promise_operations[i];
        JSValue operation = runtime_promise_operation(context, global,
                                                      interface);
        bool function = JS_IsFunction(context, operation);
        JS_FreeValue(context, operation);
        if (function) continue;
        char name[96];
        snprintf(name, sizeof(name), "%s.%s", interface,
                 interface + strlen(interface) + 1u);
        if (JS_DefinePropertyValueUint32(context, unresolved, count++,
                                         JS_NewString(context, name),
                                         JS_PROP_C_W_E) < 0) {
            JS_FreeValue(context, unresolved);
            unresolved = JS_EXCEPTION;
        }
    }
    JS_FreeValue(context, global);
    return unresolved;
}
#endif

/* Runs before a marking pass, so that a promise operation written as an
   async function gets the receiver check too. */
static void runtime_mark_promise_operations(JSContext *context,
                                            JSValueConst global)
{
    for (size_t i = 0; i < sizeof(runtime_promise_operations)
                               / sizeof(runtime_promise_operations[0]); i++) {
        JSValue operation = runtime_promise_operation(
            context, global, runtime_promise_operations[i]);
        JS_SetPromiseOperation(context, operation);
        JS_FreeValue(context, operation);
    }
}

/* Web IDL required arguments, in one place: a call of each operation or
   constructor named here with fewer arguments than its `length` throws
   the TypeError browsers throw ("1 argument required, but only 0
   present."), in the engine and before the function runs
   (JS_SetRequiredArguments). Web IDL defines `length` as that count, so
   the bootstrap's parameter lists are the counts; a promise-returning
   operation (runtime_promise_operations) rejects instead. Each row is
   "receivers:members". A receiver is the prototype of the global's
   interface so named; "window" is the global object, a lowercase name the
   global's object so named, and "=Name" the global's Name itself (its
   static operations or a namespace). Each member is the function a call
   on that receiver finds: its own data property, or the nearest one up
   its prototype chain, so "HTMLDivElement" reaches the element wrappers'
   shared native-node members (dom.js nativeLayer) above that prototype.
   A row starting with '*' belongs to a lazy module and is resolved when
   that module's marking window closes. Reads data properties only, so no
   lazy trigger and no page getter runs. */
static const char *const runtime_required_arguments[] = {
    "window:atob btoa cancelAnimationFrame getComputedStyle matchMedia "
        "queueMicrotask requestAnimationFrame requestIdleCallback "
        "setInterval setTimeout structuredClone fetch "
        "BroadcastChannel CloseEvent CustomEvent ErrorEvent Event "
        "FocusEvent HashChangeEvent InputEvent IntersectionObserver "
        "KeyboardEvent MessageEvent "
        "MouseEvent MutationObserver PerformanceObserver PointerEvent "
        "PopStateEvent ProgressEvent Request ResizeObserver StorageEvent "
        "TransitionEvent UIEvent URL",
    "Document:adoptNode createComment createElement createElementNS "
        "createEvent createTextNode elementFromPoint getElementById "
        "getElementsByClassName getElementsByName getElementsByTagName "
        "importNode querySelector querySelectorAll",
    "Element HTMLDivElement:closest getAttribute getAttributeNS "
        "getAttributeNode getElementsByClassName getElementsByTagName "
        "hasAttribute insertAdjacentElement insertAdjacentHTML "
        "insertAdjacentText matches querySelector querySelectorAll "
        "removeAttribute setAttribute setAttributeNS toggleAttribute",
    "Node HTMLDivElement:appendChild compareDocumentPosition contains "
        "insertBefore isEqualNode isSameNode removeChild replaceChild",
    "EventTarget Document HTMLDivElement MediaQueryList visualViewport:"
        "addEventListener dispatchEvent removeEventListener",
    "DOMTokenList:contains replace toggle",
    "XMLHttpRequest:getResponseHeader open setRequestHeader",
    "Crypto:getRandomValues",
    "Storage:getItem key removeItem setItem",
    "history:pushState replaceState",
    "Navigator:sendBeacon",
    "Performance:getEntriesByName getEntriesByType mark measure",
    "=CSS:escape supports",
    "=URL:createObjectURL revokeObjectURL",
    "CustomElementRegistry:define get whenDefined",
    "Clipboard:writeText",
    "NavigatorUAData:getHighEntropyValues",
    "Permissions:query",
    "FormData Headers URLSearchParams:append delete get has set",
    "FormData URLSearchParams:getAll",
    "*window:AnimationEvent EventSource WebSocket Worker createImageBitmap",
    "*Range:selectNode selectNodeContents setEnd setEndAfter setEndBefore "
        "setStart setStartAfter setStartBefore",
    "*FontFaceSet:load",
    "*ReadableStream:pipeTo",
    "*SubtleCrypto:decrypt deriveBits deriveKey digest encrypt exportKey "
        "generateKey importKey sign unwrapKey verify wrapKey",
    "*HTMLCanvasElement:getContext",
    "*CanvasRenderingContext2D:arc arcTo bezierCurveTo clearRect "
        "createLinearGradient createPattern createRadialGradient drawImage "
        "ellipse fillRect fillText getImageData lineTo measureText moveTo "
        "putImageData quadraticCurveTo rect rotate scale strokeRect "
        "strokeText transform translate",
};

/* The object a runtime_required_arguments receiver names, or
   JS_UNDEFINED. */
static JSValue runtime_required_receiver(JSContext *context,
                                         JSValueConst global,
                                         const char *name, size_t length)
{
    bool itself = name[0] == '=';
    if (itself) {
        name++;
        length--;
    }
    if (length == 6 && !memcmp(name, "window", 6))
        return JS_DupValue(context, global);
    JSPropertyDescriptor descriptor;
    JSAtom atom = JS_NewAtomLen(context, name, length);
    JSValue value = JS_UNDEFINED;
    if (atom != JS_ATOM_NULL
        && JS_GetBrowserGlobalProperty(context, &descriptor, atom) > 0) {
        value = descriptor.value;
        JS_FreeValue(context, descriptor.getter);
        JS_FreeValue(context, descriptor.setter);
    }
    if (atom != JS_ATOM_NULL) JS_FreeAtom(context, atom);
    if (!itself && name[0] >= 'A' && name[0] <= 'Z' && JS_IsObject(value)) {
        JSAtom prototype_atom = JS_NewAtom(context, "prototype");
        JSValue prototype = JS_UNDEFINED;
        if (prototype_atom != JS_ATOM_NULL
            && JS_GetOwnProperty(context, &descriptor, value,
                                 prototype_atom) > 0) {
            prototype = descriptor.value;
            JS_FreeValue(context, descriptor.getter);
            JS_FreeValue(context, descriptor.setter);
        }
        if (prototype_atom != JS_ATOM_NULL)
            JS_FreeAtom(context, prototype_atom);
        JS_FreeValue(context, value);
        value = prototype;
    }
    return JS_IsObject(value) ? value : (JS_FreeValue(context, value),
                                         JS_UNDEFINED);
}

/* Applies the runtime_required_arguments rows: the eager ones, or with
   `lazy` those a lazy module's load may have defined. */
static void runtime_require_arguments(JSContext *context, bool lazy)
{
    JSValue global = JS_GetGlobalObject(context);
    for (size_t i = 0; i < sizeof(runtime_required_arguments)
                               / sizeof(runtime_required_arguments[0]); i++) {
        const char *row = runtime_required_arguments[i];
        if ((row[0] == '*') != lazy) continue;
        if (lazy) row++;
        const char *members = strchr(row, ':') + 1;
        for (const char *receiver = row; receiver < members - 1;) {
            size_t receiver_length = strcspn(receiver, " :");
            JSValue start = runtime_required_receiver(context, global,
                                                      receiver,
                                                      receiver_length);
            for (const char *member = members;
                 JS_IsObject(start) && *member;) {
                size_t member_length = strcspn(member, " ");
                JSAtom atom = JS_NewAtomLen(context, member, member_length);
                JSValue object = JS_DupValue(context, start);
                for (unsigned depth = 0; atom != JS_ATOM_NULL
                     && JS_IsObject(object) && depth < 16u; depth++) {
                    JSPropertyDescriptor descriptor;
                    int own = JS_GetOwnProperty(context, &descriptor, object,
                                                atom);
                    if (own > 0) {
                        (void) JS_SetRequiredArguments(context,
                                                       descriptor.value);
                        JS_FreeValue(context, descriptor.value);
                        JS_FreeValue(context, descriptor.getter);
                        JS_FreeValue(context, descriptor.setter);
                    }
                    if (own != 0) break;
                    JSValue next = JS_GetPrototype(context, object);
                    JS_FreeValue(context, object);
                    object = next;
                }
                if (JS_HasException(context))
                    JS_FreeValue(context, JS_GetException(context));
                JS_FreeValue(context, object);
                if (atom != JS_ATOM_NULL) JS_FreeAtom(context, atom);
                member += member_length;
                if (*member == ' ') member++;
            }
            JS_FreeValue(context, start);
            receiver += receiver_length;
            if (*receiver == ' ') receiver++;
        }
    }
    JS_FreeValue(context, global);
}

/* Web IDL receiver checks, in one place. Every constructor among the
   global's own properties is an interface: its prototype's operations and
   attribute accessors throw "Illegal invocation" for a receiver that is not
   a platform object (QuickJS JS_MarkPlatformInterfaces); a promise-returning
   operation rejects with it instead (runtime_promise_operations). Two cases
   stay as the bootstrap wrote them: the [LegacyLenientThis] on* attributes
   of Window and Document (and of the element interfaces, which share their
   accessor functions), and a value iterator's keys/values/entries. Runs once, after the eager bootstrap and before any page
   script; a lazy module's interfaces are marked when it loads
   (runtime_mark_lazy_platform_members). */
static void runtime_mark_platform_interfaces(ScriptRuntime *host)
{
    JSContext *context = host->context;
    JSValue global = JS_GetGlobalObject(context);
    JSValue lenient[3] = { JS_UNDEFINED, JS_UNDEFINED, JS_UNDEFINED };
    static const char *const lenient_names[3] = {
        "Window", "Document", "HTMLDocument"
    };
    for (size_t i = 0; i < 3u; i++) {
        JSValue constructor = JS_GetPropertyStr(context, global,
                                                lenient_names[i]);
        if (JS_IsObject(constructor))
            lenient[i] = JS_GetPropertyStr(context, constructor, "prototype");
        if (JS_IsException(lenient[i]) || JS_IsException(constructor)) {
            JS_FreeValue(context, JS_GetException(context));
            lenient[i] = JS_UNDEFINED;
        }
        JS_FreeValue(context, constructor);
    }
    runtime_mark_promise_operations(context, global);
    (void) JS_MarkPlatformInterfaces(context, global, NULL);
    for (size_t i = 0; i < 3u; i++) {
        JS_MarkPlatformInterface(context, lenient[i], 1);
        JS_FreeValue(context, lenient[i]);
    }
    runtime_require_arguments(context, false);
    /* A lazy module's trigger stands in for a data property until the
       module loads: reading it from any object, a prototype included,
       must not throw. */
    for (size_t i = 0; i < sizeof(lazy_bootstrap_properties)
                               / sizeof(lazy_bootstrap_properties[0]); i++) {
        const LazyBootstrapProperty *property = &lazy_bootstrap_properties[i];
        if (property->target == LAZY_BOOTSTRAP_GLOBAL) continue;
        JSValue target = runtime_lazy_bootstrap_target(context,
                                                       property->target);
        JSAtom atom = JS_NewAtom(context, property->name);
        JSPropertyDescriptor descriptor;
        if (JS_IsObject(target) && atom != JS_ATOM_NULL
            && JS_GetOwnProperty(context, &descriptor, target, atom) > 0) {
            JS_SetPlatformMember(context, descriptor.getter, 0);
            JS_SetPlatformMember(context, descriptor.setter, 0);
            JS_FreeValue(context, descriptor.value);
            JS_FreeValue(context, descriptor.getter);
            JS_FreeValue(context, descriptor.setter);
        }
        if (JS_IsException(target))
            JS_FreeValue(context, JS_GetException(context));
        if (atom != JS_ATOM_NULL) JS_FreeAtom(context, atom);
        JS_FreeValue(context, target);
    }
    JS_FreeValue(context, global);
}

/* A lazy module has just loaded. Page script may have run before it, so
   only what the module itself defined is marked, never a page's classes
   or what a page put on an interface: here what this module's triggers
   name, read as own data properties so that no page getter runs; the rest
   when its window closes (runtime_platform_window_close). */
static void runtime_mark_lazy_platform_members(ScriptRuntime *runtime,
                                               LazyBootstrapFeature feature)
{
    JSContext *context = runtime->context;
    for (size_t i = 0; i < sizeof(lazy_bootstrap_properties)
                               / sizeof(lazy_bootstrap_properties[0]); i++) {
        const LazyBootstrapProperty *property = &lazy_bootstrap_properties[i];
        if (property->feature != feature) continue;
        JSValue target = runtime_lazy_bootstrap_target(context,
                                                       property->target);
        JSAtom atom = JS_NewAtom(context, property->name);
        JSPropertyDescriptor descriptor;
        /* a global as the browser's binding (JS_GetBrowserGlobalProperty):
           a page's binding the module could not replace is the page's */
        if (JS_IsObject(target) && atom != JS_ATOM_NULL
            && (property->target == LAZY_BOOTSTRAP_GLOBAL
                    ? JS_GetBrowserGlobalProperty(context, &descriptor, atom)
                    : JS_GetOwnProperty(context, &descriptor, target, atom))
                   > 0) {
            if (property->target != LAZY_BOOTSTRAP_GLOBAL) {
                JS_SetPlatformMemberOf(context, descriptor.value, target);
                JS_SetPlatformMemberOf(context, descriptor.getter, target);
                JS_SetPlatformMemberOf(context, descriptor.setter, target);
            } else if (JS_IsFunction(context, descriptor.value)) {
                JSPropertyDescriptor prototype;
                JSAtom prototype_atom = JS_NewAtom(context, "prototype");
                if (prototype_atom != JS_ATOM_NULL
                    && JS_GetOwnProperty(context, &prototype,
                                         descriptor.value,
                                         prototype_atom) > 0) {
                    JS_MarkPlatformInterface(context, prototype.value, 0);
                    JS_FreeValue(context, prototype.value);
                    JS_FreeValue(context, prototype.getter);
                    JS_FreeValue(context, prototype.setter);
                }
                if (prototype_atom != JS_ATOM_NULL)
                    JS_FreeAtom(context, prototype_atom);
            }
            JS_FreeValue(context, descriptor.value);
            JS_FreeValue(context, descriptor.getter);
            JS_FreeValue(context, descriptor.setter);
        }
        if (JS_IsException(target))
            JS_FreeValue(context, JS_GetException(context));
        if (atom != JS_ATOM_NULL) JS_FreeAtom(context, atom);
        JS_FreeValue(context, target);
    }
    JSValue global = JS_GetGlobalObject(context);
    runtime_mark_promise_operations(context, global);
    JS_FreeValue(context, global);
}

/* A lazy module's marking window. Opening it snapshots what the
   interfaces hold (JS_SnapshotPlatformInterfaces); closing it marks what
   was added since: interfaces a module defined without a trigger property,
   and members it added to interfaces that already existed (the CSSOM rule,
   form and traversal members load this way). A page's class on the
   global, or a native or method a page put on an interface, was there
   before and stays unmarked however it was compiled (an ES module of
   8 KiB or more keeps no source text; restored bytecode neither). The
   window spans a module's evaluation, modules it loads in turn (they
   share the outermost window, and it is marked if any of them loaded),
   and the step an ensure native's caller passes it. The modules define
   and push through the intrinsics hardening.js captured, so a page's
   patched Object.defineProperty or Array.prototype.push does not run in
   the window. Page code still can, through the other intrinsics a module
   reaches on the global (array iteration, Set and WeakSet methods,
   Object.assign, freeze and the like) and a page accessor it reads.
   What such code defines is marked, so the receiver checks on it become
   stricter; nothing else follows. Returns whether this call opened the
   window; out of memory, it opens without a snapshot, and only the
   triggers' interfaces are marked. */
static bool runtime_platform_window_open(ScriptRuntime *runtime)
{
    if (runtime->platform_window_open) return false;
    JSValue global = JS_GetGlobalObject(runtime->context);
    runtime->platform_window = JS_SnapshotPlatformInterfaces(
        runtime->context, global);
    JS_FreeValue(runtime->context, global);
    runtime->platform_window_open = true;
    runtime->platform_window_loaded = false;
    return true;
}

static void runtime_platform_window_close(ScriptRuntime *runtime,
                                          bool opened, bool mark)
{
    if (!opened) return;
    JSContext *context = runtime->context;
    JSPlatformSnapshot *before = runtime->platform_window;
    runtime->platform_window = NULL;
    runtime->platform_window_open = false;
    /* A module that loaded inside a failed outer load defined its
       interfaces all the same. */
    mark = mark || runtime->platform_window_loaded;
    runtime->platform_window_loaded = false;
    if (mark && before != NULL) {
        JSValue global = JS_GetGlobalObject(context);
        runtime_mark_promise_operations(context, global);
        (void) JS_MarkPlatformInterfaces(context, global, before);
        JS_FreeValue(context, global);
        runtime_require_arguments(context, true);
    }
    JS_FreePlatformSnapshot(context, before);
}

/* Natives published only after the bootstrap: the legacy surface
   (document.all and friends) and CSS.registerProperty, whose lazy function
   entry then stays cold on pages that never register a property. */
static bool runtime_install_late_surface(ScriptRuntime *host,
                                         JSValue global)
{
    bool evaluated = true;
    if (evaluated)
        evaluated = runtime_install_legacy_surface(host, global);
    if (evaluated)
        evaluated = runtime_install_reflected_attributes(host, global);
    if (evaluated)
        evaluated = runtime_install_page_dialogs(host, global);
    if (evaluated) {
        /* Publish after bootstrap reflection so QuickJS's lazy function
           entry remains cold on pages that never register a property. */
        static const JSCFunctionListEntry css_functions[] = {
            { "registerProperty", JS_PROP_C_W_E, JS_DEF_CFUNC, 0,
              .u = { .func = { 1, JS_CFUNC_generic,
                  { .generic = js_css_register_property } } } }
        };
        JSValue css = JS_GetPropertyStr(host->context, global, "CSS");
        if (JS_IsException(css)) evaluated = false;
        else evaluated = JS_SetPropertyFunctionList(host->context, css,
            css_functions, sizeof(css_functions) / sizeof(css_functions[0])) == 0;
        JS_FreeValue(host->context, css);
    }
    return evaluated;
}

/* Captures the bootstrap hooks native code calls (host_callbacks[]) and
   navigator.storage before author code can replace them. */
static bool runtime_capture_trusted_hooks(ScriptRuntime *host,
                                          JSValue global)
{
    bool evaluated = true;
    if (evaluated) {
        JSValue navigator = JS_GetPropertyStr(
            host->context, global, "navigator");
        if (!JS_IsException(navigator)) {
            host->opfs_storage_manager = JS_GetPropertyStr(
                host->context, navigator, "storage");
            if (JS_IsException(host->opfs_storage_manager)) {
                JS_FreeValue(host->context,
                             host->opfs_storage_manager);
                host->opfs_storage_manager = JS_UNDEFINED;
            }
        }
        JS_FreeValue(host->context, navigator);
        host->host_visual_viewport = JS_GetPropertyStr(
            host->context, global, "visualViewport");
        host->host_window_dispatch = JS_GetPropertyStr(
            host->context, global, "__tilefinchDispatchWindowEventCheckpointed");
        host->host_event_constructor = JS_GetPropertyStr(
            host->context, global, "Event");
        host->host_trusted_event = JS_GetPropertyStr(
            host->context, global, "__tilefinchTrustedEvent");
        host->dom_share = JS_GetPropertyStr(
            host->context, global, "__tilefinchDomShared");
        host->host_viewport_dispatch = JS_GetPropertyStr(
            host->context, global, "__tilefinchDispatchEventTargetCheckpointed");
        evaluated = !JS_IsException(host->host_visual_viewport)
            && JS_IsFunction(host->context, host->host_window_dispatch)
            && JS_IsFunction(host->context, host->host_viewport_dispatch)
            && JS_IsFunction(host->context, host->host_event_constructor)
            && JS_IsFunction(host->context, host->host_trusted_event)
            && JS_IsObject(host->dom_share)
            && runtime_capture_host_callbacks(host, global);
        /* The marker sets an event's isTrusted. compat.js leaves it for
           this capture only; a page that could call it could forge
           trusted events. dom.js's share is left for it too: a page that
           could reach it could fill the reserved timer slots or stop the
           browser's own work. Lazy worker.js receives both from its
           loader, and motion.js the share. */
        static const char *const taken[] = {
            "__tilefinchTrustedEvent", "__tilefinchDomShared"
        };
        for (size_t i = 0; evaluated && i < 2; i++) {
            JSAtom atom = JS_NewAtom(host->context, taken[i]);
            evaluated = atom != JS_ATOM_NULL
                && JS_DeleteProperty(host->context, global, atom, 0) > 0;
            if (atom != JS_ATOM_NULL) JS_FreeAtom(host->context, atom);
        }
    }
    return evaluated;
}

/* Takes what the bootstrap handed over through its private host
   channel: the XHR recorder installer (test-probe realms) and the network
   queue statistics. */
static bool runtime_take_host_handoffs(ScriptRuntime *host, JSValue global)
{
    bool evaluated = true;
#ifdef JS_RT_XHR_DIAGNOSTICS
    /* Test-probe realms hand over the XHR recorder installer; it never
       becomes a page-reachable global. */
    if (evaluated) {
        JSValue channel = JS_GetPropertyStr(
            host->context, global, "__tilefinchHostChannel");
        JSValue install = JS_IsObject(channel)
            ? JS_GetPropertyStr(host->context, channel, "xhrDiagnostics")
            : JS_UNDEFINED;
        if (JS_IsFunction(host->context, install)) {
            host->xhr_diagnostics_install = install;
        } else {
            JS_FreeValue(host->context, install);
        }
        JS_FreeValue(host->context, channel);
    }
#else
    (void) global;
#endif
    if (evaluated) {
        evaluated = runtime_take_host_channel(
            host, "networkQueueStats", &host->host_network_queue_stats);
    }
    return evaluated;
}

static bool runtime_remove_transient_globals(ScriptRuntime *host,
                                            JSValue global)
{
    bool evaluated = true;
    /* Remove temporary bootstrap bridges before author code; native code
       has already captured their callable values. Worker installs and
       removes its compiler bridge inside the first-use loader. */
    if (evaluated) {
        JSAtom media_state_atom = JS_NewAtom(
            host->context, "__tilefinchMediaStateFor");
        JSAtom fullscreen_exit_atom = JS_NewAtom(
            host->context, "__tilefinchExitFullscreenFromHost");
        JSAtom visibility_apply_atom = JS_NewAtom(
            host->context, "__tilefinchApplyPageVisibility");
        JSAtom visibility_query_atom = JS_NewAtom(
            host->context, "__tilefinchPageVisible");
        JSAtom user_activation_atom = JS_NewAtom(
            host->context, "__tilefinchUserActivationState");
        JSAtom permissions_atom = JS_NewAtom(
            host->context, "__tilefinchPermissionsChanged");
        if (media_state_atom == JS_ATOM_NULL
            || fullscreen_exit_atom == JS_ATOM_NULL
            || visibility_apply_atom == JS_ATOM_NULL
            || visibility_query_atom == JS_ATOM_NULL
            || user_activation_atom == JS_ATOM_NULL
            || JS_DeleteProperty(
                   host->context, global, media_state_atom, 0) < 0
            || JS_DeleteProperty(
                   host->context, global, fullscreen_exit_atom, 0) < 0
            || JS_DeleteProperty(
                   host->context, global, visibility_apply_atom, 0) <= 0
            || JS_DeleteProperty(
                   host->context, global, visibility_query_atom, 0) <= 0
            || JS_DeleteProperty(
                   host->context, global, user_activation_atom, 0) <= 0
            || permissions_atom == JS_ATOM_NULL
            || JS_DeleteProperty(
                   host->context, global, permissions_atom, 0) <= 0) {
            evaluated = false;
        }
        if (permissions_atom != JS_ATOM_NULL)
            JS_FreeAtom(host->context, permissions_atom);
        JS_FreeAtom(host->context, media_state_atom);
        JS_FreeAtom(host->context, fullscreen_exit_atom);
        JS_FreeAtom(host->context, visibility_apply_atom);
        JS_FreeAtom(host->context, visibility_query_atom);
        JS_FreeAtom(host->context, user_activation_atom);
    }
    /* platform.js captured and deleted the frame message senders; a page
       that could call one would queue bytes no encoder produced. */
    static const char *const senders[] = {
        "__tilefinchPostMessage", "__tilefinchPostKeyMessage"
    };
    for (size_t i = 0; evaluated && i < 2; i++) {
        JSAtom sender = JS_NewAtom(host->context, senders[i]);
        evaluated = sender != JS_ATOM_NULL
            && JS_DeleteProperty(host->context, global, sender, 0) > 0;
        if (sender != JS_ATOM_NULL) JS_FreeAtom(host->context, sender);
    }
    return evaluated;
}

/* A <meta> policy that joined the document after the realm adopted its
   dynamic-code decision: eval and Function turn off from here on if the
   policy now refuses them. A later policy can only restrict, so this never
   turns them back on. */
static void runtime_document_policy_changed(void *opaque)
{
    ScriptRuntime *host = opaque;
    if (host == NULL || host->document == NULL
        || !host->bridge.dynamic_code_allowed
        || tilefinch_csp_allows_dynamic_code(
               &host->document->content_security_policy)) return;
    host->bridge.dynamic_code_allowed = false;
#if defined(TILEFINCH_QUICKJS_DYNAMIC_CODE_POLICY)
    JS_SetDynamicCodeEnabled(host->context, 0);
#endif
}

/* The last steps before author code: the lab's census probe, the
   document's dynamic-code policy, and a fresh deterministic clock. */
static bool runtime_prepare_author_code(
    ScriptRuntime *host, const ScriptRuntimeOptions *options)
{
    bool evaluated = true;
#if !defined(TILEFINCH_QUICKJS_DYNAMIC_CODE_POLICY)
    (void) options;
#endif
#ifndef TILEFINCH_NO_TRACE
    /* Lab-only site-census instrumentation (tools/site-census): run a
       file in the top-level page realm before author code. A failing
       probe is reported and never fails the page. */
    if (evaluated && tilefinch_lab_init_script_path() != NULL
        && host->document_scope == SCRIPT_DOCUMENT_SCOPE_TOP_LEVEL) {
        runtime_evaluate_lab_init_script(host);
    }
#endif
    /* Trusted bootstrap may use dynamic compilation to construct bounded
       browser shims. Author code begins only after the native QuickJS
       gate adopts the document's CSP decision. Wrapping eval in page JS
       would be bypassable through aliases and Function prototypes. */
#if defined(TILEFINCH_QUICKJS_DYNAMIC_CODE_POLICY)
    if (evaluated) {
        JS_SetDynamicCodeEnabled(
            host->context, options->dynamic_code_disabled ? 0 : 1);
    }
#endif
    /* The realm follows <meta> policies parsed or script-inserted after
       this point. */
    if (evaluated && host->document != NULL) {
        host->document->content_security_policy_changed =
            runtime_document_policy_changed;
        host->document->content_security_policy_changed_opaque = host;
    }
    /* Host bootstrap activity is not part of the page-visible contract.
       timeOrigin was captured from zero; author code and future event-loop
       ticks now start from the same independent wall/monotonic origin. */
    if (evaluated && host->bridge.deterministic_clock) {
        host->bridge.clock_host_elapsed_ms = 0;
        host->bridge.clock_wall_elapsed_ms = 0;
        host->bridge.clock_monotonic_elapsed_ms = 0;
        memset(host->bridge.clock_source_counts, 0,
               sizeof(host->bridge.clock_source_counts));
    }
    return evaluated;
}

/* Runs the document's parser-inserted scripts, then DOMContentLoaded and
   the microtasks it queued; deferred runtimes skip the scripts and the
   event (script_runtime_finish_loading() runs them later). */
static bool runtime_start_document(ScriptRuntime *host,
                                   PocDocument *document,
                                   bool run_document_scripts)
{
    bool evaluated = true;
    if (evaluated && run_document_scripts) {
        evaluated = evaluate_scripts(host->context,
            lxb_dom_interface_node(document->html), &host->result);
        if (evaluated) evaluated = js_rt_runtime_script_checkpoint(host, 1);
    }
    if (evaluated && run_document_scripts) {
        /*
         * Bootstrap and parser-script garbage is dead before the loading
         * lifecycle begins.  On deliberately small realms, collect it
         * before allocating the DOMContentLoaded/load event graph rather
         * than turning recoverable pressure into a failed navigation, once
         * enough was allocated since the last collection (js_rt_gc_due).
         */
        if (script_runtime_heap_remaining(host) < 256u * 1024u)
            (void) script_runtime_collect_and_trim_when_due(host);
        static const char dispatch[] = "__tilefinchDispatchDOMContentLoaded()";
        evaluated = runtime_evaluate_checkpointed(
            host, dispatch, sizeof(dispatch) - 1,
            "<dom-content-loaded>");
        host->result.dom_content_loaded_dispatched = evaluated;
    }
    if (evaluated) {
        evaluated = js_rt_runtime_run_jobs(host)
                    && js_rt_runtime_script_checkpoint(host, 1);
    }
    return evaluated;
}

static ScriptRuntime *script_runtime_create_internal(
    PocDocument *document, Budget *budget, size_t js_memory_limit,
    unsigned timeout_ms, const char *document_url,
    const ScriptRuntimeOptions *options,
    ScriptResult *result)
{
    if (!runtime_create_check_options(document, budget, options, result))
        return NULL;
    const bool run_document_scripts = !options->defer_document_scripts;
    const bool trace_startup =
        tilefinch_trace_js_startup();
    RuntimeStartupClock clock = { .started_ns = js_rt_monotonic_time_ns() };
    RuntimeReplayDerivation replay;
    if (!runtime_create_derive_replay(document_url, result, &replay))
        return NULL;
    ScriptRuntime *host = runtime_create_host(
        document, budget, timeout_ms, document_url, options, result);
    if (host == NULL) return NULL;
    if (!runtime_create_engine(host, budget, js_memory_limit, result, &clock))
        return runtime_create_abandon(host);
    uint64_t performance_time_origin_ms = 0;
    if (!runtime_create_bind_bridge(host, document, budget, timeout_ms,
                                    options, &replay, result,
                                    &performance_time_origin_ms)) {
        script_runtime_destroy(host);
        return NULL;
    }

    JSValue global = JS_GetGlobalObject(host->context);
    JSValue js_document = JS_NewObject(host->context);
    bool setup_ok = !JS_IsException(global) && !JS_IsException(js_document);
    if (setup_ok)
        setup_ok = runtime_install_globals(host, global, &js_document,
                                           options,
                                           performance_time_origin_ms);
    clock.native_ready_ns = js_rt_monotonic_time_ns();
    if (setup_ok) setup_ok = js_rt_runtime_script_checkpoint(host, 1);
    bool evaluated = false;
    if (!setup_ok) {
        js_rt_record_exception(host->context, &host->result);
    } else {
        evaluated = runtime_evaluate_bootstrap_sequence(
            host, trace_startup, &clock);
        /* dom.js deletes it; keep it from author code even when its
           evaluation failed first. */
        JSAtom marker = JS_NewAtom(host->context,
                                   "__tilefinchMarkPlatformLayer");
        if (marker != JS_ATOM_NULL) {
            (void) JS_DeleteProperty(host->context, global, marker, 0);
            JS_FreeAtom(host->context, marker);
        }
        if (evaluated)
            evaluated = runtime_install_late_surface(host, global);
        if (evaluated) runtime_mark_platform_interfaces(host);
        if (evaluated)
            evaluated = runtime_capture_trusted_hooks(host, global);
#ifdef JS_RT_TEST_INSTRUMENTS
        if (evaluated && host->test_probes)
            evaluated = JS_DefinePropertyValueStr(
                host->context, global, "__tilefinchTestBrowserPatch",
                JS_NewCFunction(host->context, js_runtime_test_browser_patch,
                                "__tilefinchTestBrowserPatch", 3),
                JS_PROP_CONFIGURABLE) > 0;
#endif
        if (evaluated && host->interface_snapshot)
            runtime_snapshot_interfaces(host->context, true);
#if !defined(TILEFINCH_BOOTSTRAP_BYTECODE_ONLY)
        if (evaluated && tilefinch_trace_eval_source()) {
#ifndef TILEFINCH_NO_TRACE
            JSValue trace_eval_source = JS_NewCFunction(
                host->context, js_runtime_trace_eval_source,
                "__tilefinchTraceEvalSource", 1);
            if (JS_IsException(trace_eval_source)
                || JS_DefinePropertyValueStr(
                       host->context, global,
                       "__tilefinchTraceEvalSource", trace_eval_source,
                       JS_PROP_CONFIGURABLE) < 0) {
                if (JS_IsException(trace_eval_source)) {
                    JS_FreeValue(host->context, trace_eval_source);
                }
                evaluated = false;
            }
#endif
            if (evaluated) evaluated = runtime_evaluate_checkpointed(host,
                browser_eval_source_diagnostic,
                browser_eval_source_diagnostic_length,
                "<eval-source-diagnostic>");
        }
#endif
        if (evaluated)
            evaluated = runtime_take_host_handoffs(host, global);
        if (evaluated)
            evaluated = runtime_remove_transient_globals(host, global);
        if (evaluated)
            evaluated = js_rt_capture_frame_page_names(host, global);
        if (evaluated)
            evaluated = runtime_prepare_author_code(host, options);
#if defined(TILEFINCH_MEMORY_DIAGNOSTICS)
        if (evaluated) js_rt_note_bootstrap_memory(host);
#endif
        /* Page script makes garbage: arm automatic collection from the
           bootstrap's live heap, as after an explicit collection. */
        {
            uint64_t threshold = js_rt_gc_rearm_threshold(
                budget_quickjs_pool_js_malloc_current(host->quickjs_pool));
            size_t limit = script_runtime_current_limit(host);
            JS_SetGCThreshold(host->runtime,
                              limit > 0 && threshold > limit
                                  ? limit : (size_t) threshold);
        }
        if (evaluated)
            evaluated = runtime_start_document(host, document,
                                               run_document_scripts);
    }
    if (evaluated) evaluated = js_rt_runtime_refresh(host);

    if (evaluated) {
        js_rt_runtime_read_lab_summary(host, global);
        JSValue submitted = JS_GetPropertyStr(host->context, global,
                                              "__tilefinchSubmitted");
        host->result.form_submission_requested =
            JS_ToBool(host->context, submitted) > 0;
        JS_FreeValue(host->context, submitted);
        host->result.success = true;
    }

    JS_FreeValue(host->context, js_document);
    JS_FreeValue(host->context, global);
    js_rt_runtime_update_result(host, result);
    if (trace_startup) {
        uint64_t finished_ns = js_rt_monotonic_time_ns();
        uint64_t total_us = finished_ns >= clock.started_ns
            ? (finished_ns - clock.started_ns) / UINT64_C(1000) : 0;
        uint64_t runtime_us = clock.runtime_ready_ns >= clock.started_ns
            ? (clock.runtime_ready_ns - clock.started_ns) / UINT64_C(1000) : 0;
        uint64_t context_us = clock.context_ready_ns >= clock.runtime_ready_ns
            ? (clock.context_ready_ns - clock.runtime_ready_ns) / UINT64_C(1000) : 0;
        uint64_t native_us = clock.native_ready_ns >= clock.context_ready_ns
            ? (clock.native_ready_ns - clock.context_ready_ns) / UINT64_C(1000) : 0;
        uint64_t accounted_us = runtime_us + context_us + native_us;
        accounted_us = accounted_us > UINT64_MAX - clock.bootstrap_total_us
            ? UINT64_MAX : accounted_us + clock.bootstrap_total_us;
        fprintf(stderr,
                "javascript-startup-summary total-us=%llu runtime-us=%llu "
                "context-us=%llu native-install-us=%llu bootstraps-us=%llu "
                "bootstrap-compile-us=%llu bootstrap-execute-us=%llu "
                "post-us=%llu success=%s\n",
                (unsigned long long) total_us,
                (unsigned long long) runtime_us,
                (unsigned long long) context_us,
                (unsigned long long) native_us,
                (unsigned long long) clock.bootstrap_total_us,
                (unsigned long long) clock.bootstrap_compile_us,
                (unsigned long long) (clock.bootstrap_total_us
                    >= clock.bootstrap_compile_us
                    ? clock.bootstrap_total_us - clock.bootstrap_compile_us : 0),
                (unsigned long long) (total_us >= accounted_us
                    ? total_us - accounted_us : 0),
                host->result.success ? "yes" : "no");
    }
    if (!host->result.success) {
        script_runtime_destroy(host);
        return NULL;
    }
    script_census_attach(host->runtime, budget);
    return host;
}

ScriptRuntime *script_runtime_create_with_session(
    PocDocument *document, Budget *budget, size_t js_memory_limit,
    unsigned timeout_ms, const char *document_url,
    BrowserSession *session, ScriptResult *result)
{
    ViewportContext viewport;
    if (!viewport_context_init(&viewport, 480, 272, 480, 272)) return NULL;
    ScriptRuntimeOptions options = {
        .session = session, .viewport = viewport
    };
    return script_runtime_create_configured(
        document, budget, js_memory_limit, timeout_ms, document_url,
        &options, result);
}

ScriptRuntime *script_runtime_create_configured(
    PocDocument *document, Budget *budget, size_t js_memory_limit,
    unsigned timeout_ms, const char *document_url,
    const ScriptRuntimeOptions *options, ScriptResult *result)
{
    return script_runtime_create_internal(
        document, budget, js_memory_limit, timeout_ms, document_url,
        options, result);
}

ScriptRuntime *script_runtime_create_deferred(
    PocDocument *document, Budget *budget, size_t js_memory_limit,
    unsigned timeout_ms, const char *document_url,
    BrowserSession *session, ScriptResult *result)
{
    ViewportContext viewport;
    if (!viewport_context_init(&viewport, 480, 272, 480, 272)) return NULL;
    ScriptRuntimeOptions options = {
        .session = session, .viewport = viewport,
        .defer_document_scripts = true
    };
    return script_runtime_create_configured(
        document, budget, js_memory_limit, timeout_ms, document_url,
        &options, result);
}

ScriptRuntime *script_runtime_create(PocDocument *document, Budget *budget,
                                     size_t js_memory_limit,
                                     unsigned timeout_ms,
                                     const char *document_url,
                                     ScriptResult *result)
{
    return script_runtime_create_with_session(
        document, budget, js_memory_limit, timeout_ms, document_url, NULL,
        result);
}
